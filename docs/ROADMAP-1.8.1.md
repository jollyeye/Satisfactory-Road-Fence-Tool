# Road Maker 1.8.1 roadmap

Started 2026-12-12, after 1.8.0 (released 2026-12-10). Fixes.

**Released 2026-12-16.** The notes below keep the build and test history from before the release.

## Fix: new 1-wide roads default to one lane (issue #29, built 2026-12-16, to test in game)
New Road (1 wide) pieces were built with a dashed middle line (two lanes), although the build-menu icon shows one
lane with no middle line. `ARMBuildableRoad::GetDefaultMarkings()` now gives new normal roads one lane when they are
1 wide and the usual two lanes when wider; walking paths keep one lane and no side lines. `ARMRoadHologram::BeginPlay`
uses this for a new piece's initial markings instead of the generic `FRMMarkings` default. Only new pieces use the
default: saved roads keep their saved markings, and middle-click sampling or continuing from an existing road still
copies that road's lines. Side lines remain on for new 1-wide roads. To test: build each of Road (1 wide), (2 wide),
(3 wide) and (4 wide), on its own and beside or continuing an existing road; the 1-wide road has side lines and no
dashed middle line; wider roads are unchanged; an existing road painted with other lane options keeps them; middle
click a differently painted road, build, and that style is copied; walking paths are unchanged.

## Change: one build menu tab (issue #34, built 2026-12-16, to build and test)
The pieces that were in the Vehicles tab ("Roads" section, at its bottom) are now in our own tab, renamed from "Road
Tools" to "Road Maker": Roads first, then Edit road, Edit fence. Fence walls, sign walls and curved beams moved in too
(own sections "Fence Walls" and "Curved Beams"), so everything Road Maker is in the one tab. To test: section order, every piece present, hotbar slots from before still work.

## Fix: roads missing after joining a server (issue #32, built 2026-12-16, to build and test)
After logging back in, roads showed on the map and in the distance only once the player had been near, and rose with
the build animation as they appeared. Likely cause: the game sends buildings to a client by distance, and a client took
any piece arriving more than 20 s after the world started as just built.
- Every `ARMBuildableProcedural` class is registered as relevant to all connections
  (`UFGReplicationGraph::RegisterCustomClassRepPolicy`, in `StartupModule`).
- The server sends when a piece was built (`mBuiltServerTime`); clients animate only pieces built in the last 10 s.
- To test (dedicated server, a long road network): rejoin and open the map at once; look far down a road; no rising
  animation on old roads; a newly built road still animates for both players; join time and hitching; no disconnect
  ("reliable buffer overflow") with a big save.

## Fix: client crash with Smooth Joint and the intersection tools (issue #27, built 2026-12-12, to test)
andrewfenn (2026-12-11, 1.8.0 on a dedicated server and the client): the client still crashes "sometimes" with Smooth
Joint, also with intersections: the same `UFGMaterialEffectComponent::InitializeMaterials` null read as #23, so the
1.8.0 fix (empty material slots filled) was not the whole story.

Cause: those tools cut a road (`ARMBuildableSpline::CutAt` spawns two new pieces) and dismantle one of the new pieces
at once. On the server `Dismantle_Implementation` ends the build animation and sets `mDismantling`, but that runs only
on the server: a client only gets the dismantle effect (`NetMulticast_Dismantle`). There the just-spawned piece was
still in its build animation (reveal or rise) or waiting in the mesh queue, so while the effect held its meshes the
reveal mesh was destroyed at the animation's end, or the meshes were built / rebuilt (sections cleared, chunk
components destroyed), and the effect read a mesh or material that was gone. A null read at address 0: a virtual call
on a destroyed (garbage collected) component. Timing dependent, hence "sometimes".

Fix:
- `ARMBuildableProcedural::FreezeForDismantle()`: ends the reveal, stops the rise (scale back to 1), drops a queued
  mesh build and sets `mDismantling`. Called by `Dismantle_Implementation` (server) and by
  `GetDismantleEffectTemplate_Implementation` (every machine, before the effect takes the meshes), then the empty
  material slots are filled as in 1.8.0.
- Every `RebuildMesh()` override returns at once while `mDismantling` (replicated changes such as `OnRep_Ends` /
  `OnRep_SplinePoints` / `OnRep_Markings` no longer touch meshes the effect holds); `StartRiseAnimation` too.
- To test: multiplayer (a client on a dedicated server or a listen host): Smooth Joint between roads, a road and an
  intersection, and the intersection tools cutting roads, many times and quickly after building the road.
