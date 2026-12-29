# Road Maker 1.9.0 roadmap

Started 2026-12-24, after 1.8.3 (released 2026-12-23).

**On hold since 2026-12-29** (user): everything below is written and confirmed in the game; waiting for ficsit.app to fix its
upload problem ("must specify at least one part"; 1.8.3 is on GitHub only). Then: 1.8.3 on ficsit.app, version number,
changelog, new texts for muaxl.

## Boom Barrier: new post, "Blade" (asked 2026-12-24, built 2026-12-24, **done**, confirmed in the game 2026-12-29)
The old post was too simple. Three designs were previewed (Cabinet, Blade, Projector); the user chose the Blade and dropped
the others. It replaces the old model: barriers already built change too. The hologram arm, placement, modes, window and
Automated Machines hooks are unchanged. Previews: `docs/concepts/boom-barrier/`.
- Two painted shells (primary colour) leaning towards the road round a dark core; a steel foot with cut corners.
- Status lights in the mode's colour (green / orange / red): two lines up the front, over the top and down the back, the
  ring round each lens, the line round the arm's slot.
- Asked by the user: a camera lens inside the light ring on both road sides, and a louvred vent instead of grey bars. The
  lens **glows in the paint's secondary colour**, at full brightness (a dark secondary gives its pale tint, black gives
  white: a glow in dark grey would not show).
- Code: `RMBarrierModel` (plain geometry, made once and shared; three detail levels, see below). Still three materials: steel, `M_RM_BarrierBody` (vent grille removed), `M_RM_BarrierLight` (now the whole
  trim: dark parts, vent, status lights, lens, told apart by UV0.x; the lens' glow sits 5.5 cm behind the glass and moves
  with the view).
- New build-menu icon. Text changed: `BoomBarrier.Desc` (the PO keeps the old translation, which lacks the lens colour:
  tell muaxl).
- Second version (asked 2026-12-24, after the first build): the grey ribs up the back removed; a low-poly version added.
  Detail levels: full (about 3,900 triangles) to 40 m; simpler (about 1,300: flat strips for the slats, no bolts) to
  100 m; low poly (about 200: plain prisms, two materials instead of three, no shadow) to 250 m; then not drawn.
- After the first test (2026-12-24, to build and test): the steel bridge on top stopped short of the shells' rounded edges
  (now runs 3.4 cm further into both); the dark core had no sides, seen past the shells at the bottom (closed in all three
  detail levels); the foot's underside closed too (seen where it hangs over an edge). Scanned from 72 directions for other
  open faces: none.
- Checked outside the game: the geometry compiles against a small stand-in for the engine types and is what the previews
  show; the lens shader's axes checked against exact geometry. The first version built without errors (update-log 2026-12-24).
- To test: old and new barriers show the new post; painting changes shells and lens; the three modes' lights; the switches at
  40 m and 100 m; the placement hologram; a barrier in a blueprint; the icon.

## Vehicles lie along the road's slope (issue #40, written 2026-12-28, **confirmed in single player** 2026-12-29; a server not tested)
andrewfenn (1.8.2, dedicated server): on a steep road a vehicle isn't built and its hologram stays. Single player builds
it, but the hologram isn't aligned with the road (user, 2026-12-28). Guess, not proven: the vehicle would start partly
inside the road and the server refuses it. `RMVehicleTilt`: on our roads, intersections, fills and markings the hologram
is turned about the aimed point to the surface, heading kept; not when placed on a vehicle path. `RM.VehicleTilt 0` = off.
- To test: every vehicle on a steep road uphill, downhill and sideways; the wheel still turns it; on a level road, a
  vehicle path and vanilla ramps as before; then on a server.

## Stairs (asked 2026-12-24 as "stair path", **done**, confirmed in the game 2026-12-29)
Decided by the user: one tool, material concrete (two modes, a third asked after the test). **Stairs** (`RoadStairs`, Road Maker > Edit road, free):
- **Connect two ends** (default): click a free road end (outlined in orange; the picked one in white with an arrow), then the end of another road
  as wide as the first and of the same kind (road / walking path); only ends that fit are shown. The road tool's curve,
  climbing evenly, up to 45 degrees, 1 km. Click the picked end again to drop it. Preview: the real steps as a hologram.
- **Convert a road**: aim at a sloped road or walking path (cyan lines: its steps), click: stairs along the same course. On
  stairs (red lines): back into the road, with the look and lines it had. Refused on a level road, and while train tracks or
  lane markings are on it (the steps would cut through them). Vehicle paths on it stay as they are.
- Steps of 50 cm (asked after the first test: as the stair foundations), stretched so whole steps fit; half treads at both
  ends, level with the roads; stairs are always the plain concrete of the road's sides, whatever look the road has.
- Code: `ARMBuildableRoad::mStairs` (saved, replicated): a road piece drawn with steps (`RMStairs`, plain geometry), so cut,
  split, join, fences, side slopes, dismantling and blueprints treat it as a road. `ARMRoadStairsHologram` (on Adjust Joint's
  end circles). Steps drawn to 200 m, a ramp beyond.
- After the first test (2026-12-29, **confirmed in the game**): **walked on a flat surface** like the game's stairs (the head bobbed on
  the real steps): the road's own surface, solid but not drawn (mesh sections 0 and 1; the steps are 3 and 4, not solid).
  **Gaps beside the steps with side slopes**: the banks started on the road's even slope, above the lower steps; they now
  start on the line through the steps' inner corners. **Edges rounded in the lighting** (4 cm, normals only, as on the cement
  blocks).
- Second round (asked 2026-12-29, **confirmed in the game**):
  - Connect two ends: **no circles any more**, the ends are outlined as in the intersection tool.
  - **Convert also takes gap fills** (and back). The fill's surface is cut along its height lines, so the steps follow its shape.
  - **Between two curves** (new mode): click two edges at different heights (road / walking path sides, intersection curbs, or a
    road's end when aiming within 3 m of it): the steps change evenly from the first curve into the second. Whole curves; snap
    key held: only the part of the longer one opposite the shorter one. Up to 45 degrees, at least 25 cm high. It is a gap
    fill with steps (`ARMBuildableFill::mStairs`, `mLoft`), with the paint of the first curve's piece.
  - Code: `RMStairs::BuildOnSurface` (any surface into steps), `LoftSurface`; walked on the even surface, as on roads.
- **Steps run on round the corner** (asked 2026-12-29, **confirmed in the game**, also on the road below): stairs between two curves (or a gap fill) beside a road
  that is stairs too had their own step heights, so the risers did not meet at the shared edge. They now take over the
  road's step heights (`MatchSteps`, `mTreads`), with whole steps added above and below; updated when the road is converted
  or turned back. Between two stairs roads at overlapping heights only the one with more steps along the edge can match. Existing
  ones: turn the road back and convert it again.
- Not on stairs: lane lines, lane markings, the road materials of the customizer; drawn on the map without lines.
- Checked outside the game: the geometry (up, down, curved, shallow, a hump, 45 degrees, level, against banks) has whole steps, exact ends
  and no open faces. Not checked: the engine build, walking, the hologram.
- To test: a gap fill into stairs and back; two curves (side to side, curb to side, end to side, with the snap key); then the other modes on roads and walking paths; walking up and down (also while sprinting); a curve; cutting stairs; side
  slopes and fences on them; saving and loading; back to a road; dedicated server.
- For muaxl: 27 new texts (keys `Stairs*`, `RoadStairs.*`, `BuildMode.Stairs*`).
