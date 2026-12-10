# Road Maker 1.8.0 roadmap

Started 2026-12-08, after 1.7.0 (released 2026-12-07) and 1.7.1 (fixes #14, #17, #19; street lights wired in Road Mode).
Released 2026-12-10 (version, changelog and page in commit "Release 1.8.0"). Feature requests from GitHub issues.

## Side slopes: more kinds (issue #16)
computerjunkie7410 (2026-12-07): a raised road where the ground is too far below gets no bank (red lines: more than
8 m), so it hangs in the air. Today: cut the road there and leave that stretch without banks. Three new kinds, picked
in the Side Slopes tool (scroll, or a build mode):
- **Steep slope (built 2026-12-08, to test):** the Side Slopes tool has build modes now: **Normal slope (34°)**
  (1 : 1.5, down to 8 m; the default) and **Steep slope (53°)** (1 : 0.75, down to 16 m: as far out, 12 m, as a
  normal bank at its 8 m limit). Saved per road side (`ARMBuildableRoad::mSlopeSteep`, bit per side) and per
  intersection curb (`mSlopeSteepRuns`, bit per curb); banks from before are normal. The tool measures and previews the
  build mode's kind; aimed at a bank of that kind the click removes it (red), at one of the other kind it changes it
  (cyan, hints `SlopeToSteepHint` / `SlopeToNormalHint`). Too deep: the mode's limit (hint `SlopeTooDeepHint` now with
  {0} m; disqualifier text without the number). Measuring (`MeasureBankAt`), banks, caps, feet and floor use each
  side's / curb's run. Build mode assets `BM_SlopeNormal` / `BM_SlopeSteep` (keys `BuildMode.SlopeNormal(.Desc)`,
  `BuildMode.SlopeSteep(.Desc)`); `RoadSlopes.Desc` updated. PO entries added / updated (msgstr cleared where the
  meaning changed).
  - Tested 2026-12-08: works (a first test failed on a foundation floor with the road's top 9 m up; the limit counts from
    the road's top edge; the trace now goes 50 cm past the limit so ground exactly at it counts).
- **Straight wall (built 2026-12-08, to test):** third build mode **Straight wall (90°)**: a wall from the edge
  straight down to the ground, no fixed limit (traced up to 100 m, `SlopeMaxDropStraight`); where nothing solid is
  below within that, refused (red lines), never floating (chosen by the user). The kinds are now `RMSlopeKind`
  (Normal / Steep / Straight) and `FRMSlopeKinds` (steep and straight masks; `RMSlopeKinds.h`), saved as
  `mSlopeStraight` (roads, bit per side) and `mSlopeStraightRuns` (intersections). Run 0: the feet right under the
  edge, normals level out; the bank tangent is now Up x Out (Normal x Out was zero on a wall); intersections leave out
  the floor strip under a straight curb (it would lie in the wall). Neighbours within 100 m below are measured again
  when a piece changes. Texts: `BuildMode.SlopeStraight(.Desc)`, `SlopeToStraightHint`, `RoadSlopes.Desc`.
- **Banks through rocks; a faster tool** (2026-12-08, user test: odd geometry at a rock, low frame rate on long roads
  with the sloped modes; built, to test):
  - Banks and walls now go through rocks and cliff meshes to the terrain (the landscape) under them; a rock counts as
    ground only where there is no terrain within reach (a road over a rocky plateau). `RMSideSlopes::IsLandscape`.
  - The tool's cage was drawn again every frame (log: median 10 ms, worst ~98 ms per frame on a long road; sloped
    banks have more triangles than walls). Now drawn again only when the banks change or the camera moves 3 m, and
    only lines within 300 m of the camera.
- **Single arch bridge (built 2026-12-08, to test):** fourth build mode, roads only, always both sides (asked: one
  fixed flat arch that grows with the road, always built, nothing hidden). `RMSlopeKind::Arch`, `mSlopeArch`: the
  sides are not measured; each sample's drop is the arch's (`ArchDropAt`): one segmental arch from end to end, rise
  a fifth of the road's length (`ArchRiseRatio` 0.2), crown 50 cm under the road's underside (`ArchCrownBelow`),
  springing at both ends the rise deeper. Built as straight walls down to the arch line; the existing floor between
  the two sides' feet is the arch's underside; the end caps close the ends down to the springing. A cut road: each
  piece gets its own arch. Intersections refuse it (hint `SlopeArchRoadsOnly`). Hints `SlopeAddArchHint`,
  `SlopeToArchHint`; build mode `BuildMode.SlopeArch(.Desc)`; `RoadSlopes.Desc` updated.
  - Tested 2026-12-08: works. Then: another mode used on one side of an arch road left half an arch on the other side;
    now the other side goes back to a normal bank (measured; left off if too deep there).
- **Arch bridge on pillars (built 2026-12-08, to test):** fifth build mode, roads only, both sides. Pillars spread
  evenly between the ends, about every 20 m (`BridgeSpan`; none at the ends), 2 m thick along the road, as wide as the
  road; each traced straight down on both edges to the terrain (rocks ignored: `bTerrainOnly`, within 100 m). A pillar
  that doesn't reach it is left out and the arch spans on to the next support; none reaching: a single arch. Arches as
  the single arch (rise a fifth of each span, crown 50 cm under the road) between pillar faces. `MeasureBridge` makes
  both sides' samples (about every metre, a sharp step at each pillar face); `mSlopeBridge`, `RMSlopeKind::Bridge`.
  The underside of single arches and bridges is now built from every point (not only the road's cross-sections), as
  flat quads with their own normals, so pillar faces face their arches. Hints `SlopeAddBridgeHint`,
  `SlopeToBridgeHint`, `SlopeArchRoadsOnly` (now "Bridges: roads only"); build mode `BuildMode.SlopeBridge(.Desc)`.
  - Tested 2026-12-08: works, gaps are spanned by longer arches. Then: pillars twice as far apart (about 40 m) and
    twice as thick (4 m).
  - 2026-12-08 (cut bridges looked wrong: each piece's arches came down at the joint with nothing under them; and the
    spacing should follow the road): a half pillar at each end joined to another bridge piece (traced to the terrain
    like the others; the two halves make one pillar). Spans and thickness from real-world rules of thumb: the
    cheapest viaduct span is about the piers' height, so span = the road's average height over the terrain (probed
    about every 10 m), 20 to 60 m (`BridgeSpanMin/Max`); a pillar's thickness along the road = span / 10 or its own
    height / 15 (slenderness), 2 to 8 m (`BridgePillarMin/Max`). Width across stays the road's. To judge in game.
  - 2026-12-08, seen in game (16 m high): spans twice as long (span = 2 x height, `BridgeSpanPerHeight`, 40 to 120 m)
    and pillars twice as thick (4 to 16 m; span / 10 or height / 15).
  - 2026-12-08: "looks good", but no half pillars at the joints (also on taller roads). Cause: the half pillar's trace
    at the joint met the other bridge piece's arch underside (another road's bank counts as ground) and stopped there.
    Pillar traces (terrain only) now pass through every road and intersection. A road getting or losing a bridge also
    has the bridge pieces next to it measured again (`NudgeSlopeNeighbours`), so a joint gets both halves whichever
    piece got its bridge first. Spans were already spread evenly between the half pillars.

## Fix: Road Lines changes not shown to clients (issue #21, built, to test)
Identifier (2026-12-08): on a dedicated server, Customizer > Road Lines changes showed for clients only after
rejoining. Built roads are net dormant: the changed markings were saved but not sent. `SetMarkings` (roads),
`SetSideLines` (intersections), `SetLook` (road / fence looks), and the marking's `SetShape` / `SetDrape` now call
`ForceNetUpdate()` (which wakes a dormant actor for the change), as the side slope changes already did.

## Issues #22 and #23 (andrewfenn, 2026-12-09, 1.7.1, Linux dedicated server, Windows client)
- **#22** "lanes and sidelines can't be applied" (markings work): the same as #21. The customizer sends the change to
  the server (`ServerApplyRoadLines`), the server changes the road / intersection, but built pieces are net dormant and
  the change wasn't sent until rejoining; markings work because each is a new actor. Fixed for 1.8.0 by #21's
  `ForceNetUpdate()`. Ask him whether the lines show after rejoining (that confirms it).
- **#23** client crashes with Smooth Joint and the intersection tools: `UFGMaterialEffectComponent::InitializeMaterials`
  null read, the same crash as the curved beam's hidden collision mesh (2026-12-09). Those tools dismantle pieces, and
  the game's dismantle effect, multicast to clients, reads every mesh's materials; some mesh of ours had an empty
  material slot on the client. Fix (built, to test): `ARMBuildableProcedural` fills every empty material slot of its
  meshes before the game's build or dismantle effect starts (`GetBuildEffectTemplate` / `GetDismantleEffectTemplate`
  overrides, `FillEmptyMaterialSlots`, logged "empty material slot(s) filled"), so no effect meets an empty slot,
  whichever mesh it was.

## Road Mode: placements meet without a kink in height (asked 2026-12-08, tested OK)
Two Road Mode placements in a row met with a kink (seen on a fence along a slope). The Blueprint Road kept and
snapped the ends' direction across the ground, but each placement's heights were one constant grade from its start
to its end, so two placements with different grades met at an angle. Now a placement started on a Blueprint Road end
leaves with that road's grade there, and one ended on a Blueprint Road end arrives with its grade (one smooth height
curve, `ApplySmoothVerticalProfile`; a free end keeps the straight-line grade, so free placements are unchanged).
`FindEnd(..., OutSlope)`; the start grade is sent to the server with the placement, the end grade rides in
`EndSnapDir.Z`.

## Road Mode: start and end snap to road ends (asked 2026-12-08, built, to test)
Besides Blueprint Road ends, a Road Mode placement's start and end now snap to the middle of a free road end or
intersection mouth (within its half width plus 4 m, 4 m in height; Blueprint Roads first): the blueprint's floor on
the road's top, carrying on out of it (start) or arriving into it (end) in its direction and with its grade.
`RMRoadMode::FindSnapEnd`. A road end never counts as a Blueprint Road's start (no automatic flip of the layout; the
wheel still flips it by hand while the end is snapped).
- 2026-12-08: snapping works. Found: nudging the start with H (locked hologram) and clicking left the placement
  invisible and impossible to finish (the game stops moving a locked hologram with the aim, so the end never
  followed). The start is now taken and the hologram unlocked at the first click (`Begin`), so the end follows again.
- 2026-12-08: the start nudge works; the end's nudge was ignored. Now, locked with H after the first click, the
  nudge moves the end instead of the blueprint (hook after `SetHologramNudgeLocation`: the hologram's move from its
  lock location is added to the end where it was when locked; the blueprint stays at its start).

## Join Road without a length limit (asked 2026-12-08, tested OK)
Two roads end to end were refused when the joined road would be longer than one section (100 m). Now up to 1 km (the
longest road), the curve still has to fit (`CheckJoin`: `JoinCourse(..., max(mMaxLength, 1 km))`).

## Smooth Joint between a road and an intersection (issue #18, built 2026-12-08, tested OK)
computerjunkie7410 (2026-12-07): round off where a road meets an intersection mouth at an angle. Asked: rebuild the
intersection and the road, the setback chosen until it works. Smooth Joint now also marks road ends joined to an
intersection mouth (Adjust's end list with `mIncludeMouths`: `FEnd::Mouth` / `MouthIndex`). Click one, aim nearer or
further: the road is cut back by the setback (1 m steps, first 8 m, up to 30 m and what the road allows) and the
intersection is previewed with that mouth moved to the road's cut (facing along the road, the road's width and grade;
the other mouths as they are), the old intersection hidden meanwhile (here only), an orange bar at the cut. If the
intersection can't be built with that setback it is red (try another). The click cuts the road (as the Cut tool; the
piece at the old joint goes with what rides on it) and rebuilds the same intersection actor with the new ends
(`SetEnds`; its look, paint, side lines, banks and what is built on it stay; its vehicle paths are checked again).
Hints: `SmoothMouthHint` (new), `SmoothPickHint` (text changed).

## Curved beams, and lining up with belts and pipes (issue #15)
**Curved Painted Beam (built 2026-12-08, to test).** Asked: the game's model and material, Painted Beam first; two build
modes, the first a two-click placement (click the base, scroll turns it; the same for the end); the curve like a
quadratic Bezier; twisted if the ends are turned differently, but one twist only (windings not counted).
- First test (2026-12-08): checkerboard material; the twist works; the ends were not flat on their surfaces (floor to
  floor should be nearly a half circle). Log: the game beam is `SM_BeamPainted_01` (1 x 1 x 4 m box, 44 vertices, along
  its Z) with `MI_Beams_01`, which doesn't allow spline meshes ("missing bUsedWithSplineMeshes": default material).
- Now: no spline meshes. The game beam's cross-section (its side faces with their UVs, and its end caps) is swept along
  the curve as our own procedural mesh with the game's material `MI_Beams_01` (any material works on procedural meshes,
  like the guard rail's game H-beam material); paint as on our other pieces. The mesh's vertices are copied into the
  class by the asset script in the editor (`mBaked*`: the game keeps no copy at run time; skipped if the editor's mesh
  is a placeholder); else read at run time if the mesh allows it; else a plain box the size of the mesh. How the mesh
  lies in the game beam (axis along, up) comes from the game beam's instance data. Log line "Curved beam: ...".
- Second test (2026-12-08): a square box with the wrong texture layout: the editor's copy of the game mesh is a
  placeholder (256 cm cube), so nothing was copied, and the game keeps no CPU copy, so the plain box was used. Now the
  game mesh's first section is read back from the graphics card once (vertex, tangent, UV and index buffers; LOD in
  memory; not on a dedicated server, where only collision matters) and the whole mesh is written to the log, so it can
  be copied into the mod if reading back fails anywhere. Length limit raised to 300 m.
- Third test (2026-12-08): read back works (the beam has the game's shape and texture), but bands of other texture
  every ~3.6 m: one 4 m piece of the game mesh uses only V 0.09 to 0.99 of its texture (a band, not a repeating
  texture), and V ran on past it. Now the beam is split into whole pieces of about 4 m (squeezed to fit) and the
  texture starts over at each (a doubled ring at each joint), as the game repeats its mesh. The mesh read back is also
  kept in the mod (`PaintedBeamVerts`), used if reading back fails and on dedicated servers.
- Snap points (asked 2026-12-08, built, to test): `RMBeamSnap::Find` for both ends. Beam ends (curved: the end face's
  centre, continuing it with its up; the game's beams: the end face's centre, their up); the game's foundations: a 1 m
  grid on every face (cell centres from the edges; origin half way up, X depth, Y width); the game's walls: whole metres
  from the middle of the wall on every face (origin at the foot, X through, Y along); the game's beams' sides: every
  metre along on the middle of the face; road ends and intersection mouths: across the end face every 1 m from the
  centre, half way down the slab; fence walls: like wall attachments (free along, 1 m heights); the tunnel's arch and
  the gantry: their wall attachment points; other game buildings: a 1 m grid in their own axes. Ramps' sloped faces:
  as aimed. Foundations, walls and beams are lightweight (no actor): found through the instance manager
  (`ResolveHit`) and `AFGLightweightBuildableSubsystem::ResolveLightweightInstance`. On a grid the end's up is the grid
  axis nearest the view (base) or the carried up (end); scroll turns from there. Hint " (on a snap point)".
- 2026-12-08 test of the snap points: the foundation grid was on cell centres, asked for the grid's corners (whole
  metres from the foundation's corner): changed. On the game's walls the beam vanished: the game's own hit check
  refuses some surfaces (walls) and hides the hologram; `IsValidHitResult` now takes any surface. Nudge added: H locks
  the base (or the end), the nudge keys move it along the surface by its own turn (forward along its up, sideways to its
  right), up / down move it out of or into the surface; scroll still turns it while locked. Clicking the base unlocks
  so the end follows the aim again (H again to nudge the end).
- 2026-12-08: snaps to walls now. Asked next, built: the game's beams start on a curved beam's end faces (either end;
  the beam hook tries `FindCurvedBeamEnd` before the wall faces: straight on from the end, its up kept, scroll turns);
  the curved beam snaps to the game's beam support (one point, the middle of its top: its Z out of the face it stands
  on); the game's beam connectors (single and double) go on a curved beam's centre line where the aim is nearest
  (frames every 25 cm), turned with the curve; how a connector sits relative to a beam is learnt from the game's own
  placement on a game beam (`GConnectorOnBeam`, logged "Beam connector ... on a game beam"), until then X along the
  beam; scroll turns it about the beam.
- 2026-12-08: all tested OK (connector orientation right with X along the beam: the learning dropped). Asked: the
  connector slides smoothly (not 25 cm steps), snaps at the ends; the curved beam snaps to a connector's face middle.
  Done: the aim's nearest point on the centre line (between samples); within 1 m of an end it sits flush with it (its
  middle 50 cm in) and never hangs over. Connectors (single, double): one snap point per face, its middle (origin =
  the connector's middle), the beam straight out of the face aimed at.
- 2026-12-08: the beam's end on a connector goes to the connector's middle (inside it, as the game's beams), not its
  face. On a beam support: the support's base middle (its origin, on the surface it stands on), so without the support
  the beam sits on that surface. Beam supports snap to a curved beam's ends the same way round: base on the end's
  centre, Z into the beam, X the beam's up (`PlaceSupportOnCurvedBeamEnd`).
- 2026-12-08: all snapping tested OK. **Second build mode, Follow the Curve** (built, to test): aimed at a curve, the
  beam follows it, one click. `RMBeamFollow::Find` gives a course (world points 1 m apart with ups and rights; at most
  300 m, centred on the aim): roads: on the top every 1 m across from the centre line out to the edges (resting on it);
  aimed at a side under a single arch or arch bridge: along that side's arch line (its drop below the edge), hanging
  under it, a bridge's span aimed at only (the line jumps > 1 m per metre at pillar faces); fence walls: the centre
  line, every 1 m in height; intersections: the nearest curb (`GetWorldCurbs`), resting on the slab. The beam keeps the
  course as a path (`mPathPoints` / `mPathUps`, actor space, saved and replicated; frames by Catmull-Rom,
  `SamplePathFrames`); empty path = the Bezier. Nudge (H): sideways and up / down along the course. Build mode
  `BM_BeamFollow` (keys `BuildMode.BeamFollow(.Desc)`);
  switching mode starts over. Hints `CurvedBeamFollowHint`, `CurvedBeamFollowAimHint`; disqualifier
  `BeamNothingToFollow`.
- 2026-12-08: works. Changed: on roads, arches and curbs the beam's centre lies on the curve (not resting on it /
  hanging under it); the "Two clicks" build mode dropped (it duplicated the game's Default mode, which is the two
  clicks).
- 2026-12-08: the nudge moved the hologram but the click built the beam without it: the game unlocks the hologram
  when the click builds, and the lock change cleared the nudge first. The nudge is now kept (a new aim starts it over).
  On arches the beam sometimes stopped short of the pillars: a smooth curve through 1 m points rounded off the corner
  where the arch meets the pillar. Now the arch line is the arch's own formula (`ArchDropBetween`), between its
  springings; a bridge's spans are found in the samples (a pillar is a flat stretch as deep as the springing: an arch
  ends where its steep line turns flat, the next begins where the flat turns steeply up).
- 2026-12-08: Follow the Curve had no rotation: scroll now rolls the beam about its centre line (every up turned the
  same about the course there). Hint and build mode text say so.
- Mesh optimisation (asked 2026-12-09, built, to test): the beam had a cross-section every 25 cm, bent or not, no far
  mesh, and the whole mesh as collision (100 m: ~400 cross-sections, 10 000+ vertices). Now: cross-sections only where
  it bends (3 degrees) or twists (5 degrees), at least every 4 m, plus each 4 m piece's joint (`KeepNeededFrames`, in
  `BuildMesh`, so the hologram too); beyond 60 m a plain box (frames every 10 degrees / 16 m), each face the colour of
  the beam's side facing that way (`BuildFarMesh`); collision: plain boxes on a hidden mesh (`mCollisionMesh`,
  `BuildCollision`), the detailed mesh has none.
- 2026-12-09: crash building a beam (`UFGMaterialEffectComponent::InitializeMaterials`, null): the game's build effect
  reads every mesh's materials and the new hidden collision mesh had none; it gets the beam's material now. Long roads:
  the beam stopped at 300 m; now up to 1 km (the longest road), the course's points 1 m apart, further on long
  courses (at most 501 points: 2 m apart for 1 km, so what is sent to the server stays small).
- **Curved H-Beam** (asked 2026-12-09, built, to test): a second tool `CurvedBeam_Steel` ("Curved H-Beam"), the same
  C++ class and hologram (both build modes, all the snapping), its game beam found by the asset script (the H-beam's
  buildable name isn't known for sure: candidates logged, "game beam buildables: ..."; its descriptor found by its
  buildable; cost from its recipe, its icon, its build menu place). Its mesh is read back from the graphics card (no
  copy kept in the mod yet: take it from the log after the first run, like the Painted Beam's).
- 2026-12-09: Curved H-Beam works (the game's H-Beam is `Build_Beam_H`, mesh `SM_Beam_04` with `MI_Beam_04`, 120
  vertices: now kept in the mod too, `HBeamVerts`). **Curved Cross Beam** added the same way (`CurvedBeam_Cross`, the
  game's `Build_Beam_Cross`; its mesh read back, to keep from the log after the first run). The game's other beam
  buildables: Build_Beam, Build_Beam_Cable, Build_Beam_Cable_Cluster, Build_Beam_Concrete, Build_Beam_Prototype_01
  (and the connectors, shelf, support).
- 2026-12-09: Curved Cross Beam works (`Build_Beam_Cross`, mesh `SM_Beam_01` with `MI_Beam_01`: kept in the mod,
  `CrossBeamVerts`). **Curved Metal Beam** added (`CurvedBeam_Metal`, the game's `Build_Beam`; its mesh to keep from
  the log after the first run).
- 2026-12-09: Metal Beam works (`Build_Beam`, mesh `SM_Beam_02`: kept in the mod, `MetalBeamVerts`). Far box seen
  at 60 m: now beyond 180 m. Added **Curved Round Concrete Beam** (`Build_Beam_Concrete`), **Curved Braided Cable**
  (`Build_Beam_Cable`), **Curved Braided Cable Cluster** (`Build_Beam_Cable_Cluster`) (meshes to keep from the log after
  the first run; a mesh with rings in the middle of its length can't be swept: then a box, logged). Follow the Curve
  also follows tunnels: through the attachment point nearest the aim (every eighth of the arch, inside or outside), the
  beam's centre on the face, its up out of it (`ARMBuildableTunnel::GetFollowCourse`).
- 2026-12-09: all tested OK. Added **Curved Shelf Beam** (`Build_Beam_Shelf`). Follow the Curve at a tunnel's end
  (aimed at its cut face): the arch there, foot to foot, the beam's centre on the middle of the shell on the end face,
  its up out of it (`GetEndArchCourse`). Wall attachments and signs on curved beams, like on the game's beams: one
  snap point on each side every 1 m (the middle of each metre along the curve, the middle of the face), the piece's
  up the beam's up on its sides and along the beam on its top and underside, scroll in 45 degree steps
  (`FindCurvedBeamSide` in `FindWallFace`, `FWallFace::ScrollStep`); the game's beams start on those points too.
- 2026-12-09: the Shelf Beam came out a plain box with a wrong texture: its mesh (`SM_Beam_05`, 1 m pieces, 100
  vertices) has sunken panels, so its shape changes along a piece (points at 3.5 / 4.5 / 95.5 / 96.5 cm) and can't be
  swept. Such meshes are now bent piece by piece: every point of each piece moved to the frame at its distance along the
  curve (pieces squeezed to fit), across by the frame's axes (`FRMGameBeamMesh::TileVerts`); the far box and collision
  take their size and colour from those points.
- 2026-12-10: Shelf Beam: the end faces between its 1 m pieces (inside the beam) are left out, the beam's own two
  ends keep theirs (`TileTriCap`). Pillars on a curved beam follow it: on its side snap points, out of the face, their
  X along the beam there (they turn and climb with the curve; before: level along its flattened direction, or the
  game's own placement on its top).
- Curve: a cubic Bezier now (a quadratic can't leave both ends square to their surfaces): handles along the two end
  directions, sized like a circular arc's ((4/3) tan(turn/4) x radius: a third of the distance when straight, two
  thirds for a half turn), so floor to floor is nearly a half circle and both end faces lie flat. Saved: end, two
  control points, end up.
- Twist: up carried along without turning; the end's up differs from it by the twist, the shortest way round (at most
  180 degrees either way), spread evenly along the length.
- Hologram `ARMCurvedBeamHologram`: step 0 the base on the aimed surface (up: world up on walls, the view direction on
  floors and ceilings; scroll turns it), step 1 the end (default up: the carried one, no twist; scroll turns it). Hint
  shows length and twist. 1 to 64 m (`BeamTooLong`). Cost per 4 m with the game beam's recipe.
- Build menu: beside the game's beams (category and section copied from Desc_Beam_Painted), the game beam's icon;
  unlocked with the Road Maker milestone. New dependency: the game's AbstractInstance plugin (Build.cs and .uplugin).

Earlier notes:
2laky (2026-12-05, closed): Road Maker's curves don't run like the game's belts and pipes, so they are hard to line up;
curved versions of game pieces, beams above all, would help. Already there: Road Mode for blueprints bends belts and
pipes along a road's curve (answered on the issue). To add:
- **Curved beam:** a beam that follows a road's curve (like the fences: along a road edge, or freely between two
  points), in the game's beam look and paint (the Sign Gantry already uses the game's beam material). Square and
  H-beam profiles.
- Possibly: snap points along a road's edges for the game's belts and pipes, so a belt drawn from one to the next
  follows the road.

## Fences snap to other fence ends (asked 2026-12-08, built 2026-12-10, to test)
A fence's start or end within 1 m of another fence's end (any kind) goes on that end's base point
(`ARMFenceHologram::SnapToFenceEnd`, fences found by an overlap of 3 m round the aim): the start carries straight on out
of it with its slope (or back along it, whichever is nearer the view; the wheel turns it, then level), the end arrives
into it along its direction. Not while the snap key is held (its own modes: replace, stack, road edges).
- 2026-12-10 test: the start's direction was about 20 degrees off, and the snap only worked near the base. Now the
  end and its direction come from the other fence's frames (its curve there, not its spline point's tangent), the
  start carries straight on (the wheel no longer turns it while snapped), and the aim snaps within 1 m of the end's
  whole upright edge, base to top.
- 2026-12-10: the start flipped direction with the camera (it picked straight on or back by the view): now always
  straight on out of the other fence.

## Wall attachments on straight slopes and bridges (asked 2026-12-08, built 2026-12-10, to test)
Asked: no snap points, just following the curvature. The near-vertical faces under a road or an intersection (more
than the slab's thickness below its top: the straight walls, the single arch's and the bridge's walls and pillars) are
wall faces now (`FindRoadWallFace` in `FindWallFace`): the piece goes where it is aimed, flat on the face (its own
normal there, so it follows the wall's curve) and upright. Wall attachments, signs, lights, pillars and the game's
beams use it like the fence walls. The road's slab side, tops, undersides and sloped banks are left as they were.
- 2026-12-10: tested OK; large vents (and fans) didn't line up under a bridge arch like the pillars: they now also go on
  the underside of roads, arches and bridges, flat where aimed, their top along the road (`FindRoadWallFace` ceiling
  case, only for fans and vents).
- 2026-12-10: the same under roads, arches and bridges for signs (facing down, top along the road), the single wall
  outlet (now square to the underside there instead of straight down, so it follows an arch), and the hypertube and
  pipeline wall supports (`IsCeilingCapable`).

## Curved beams in Blueprint Road Mode (asked 2026-12-09, built 2026-12-10, tested OK)
Seen: a curved beam in a Road Mode blueprint was repeated per tile as a rigid block (it isn't one of the pieces Road
Mode bends). Now its course is bent with the road like the tunnel's feet: its frames (every 50 cm, with their ups) are
taken into road space (`FRigid::BeamPts` / `BeamUps`); each tile's copy gets every point moved to its own place along
the curve (across and up by the curve's frame there) and its up turned with it, built as a path (`BendBeam`,
`SetPath`, cost by its bent length). A beam running along the arrow (no piece of it turning more than ~25 degrees
away) over the blueprint's whole length: one beam over the whole curve, stretched like the roads (`PlanFullBeam`, at
most 501 points; the copies are dropped, paid by its length). Preview: its mesh bent point by point (`FBent`), as
for tunnels. Log (Verbose): "Road Mode: curved beam ...".
