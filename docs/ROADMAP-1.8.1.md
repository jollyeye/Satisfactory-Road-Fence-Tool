# Road Maker 1.8.1 roadmap

Started 2026-12-12, after 1.8.0 (released 2026-12-10). Fixes.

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
