# Road Maker 1.9.0 roadmap

Started 2026-12-24, after 1.8.3 (released 2026-12-23).

## Boom Barrier: new post, "Blade" (asked 2026-12-24, built 2026-12-24, second version to build and test)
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

## Vehicles lie along the road's slope (issue #40, written 2026-12-28, to build and test)
andrewfenn (1.8.2, dedicated server): on a steep road a vehicle isn't built and its hologram stays. Single player builds
it, but the hologram isn't aligned with the road (user, 2026-12-28). Guess, not proven: the vehicle would start partly
inside the road and the server refuses it. `RMVehicleTilt`: on our roads, intersections, fills and markings the hologram
is turned about the aimed point to the surface, heading kept; not when placed on a vehicle path. `RM.VehicleTilt 0` = off.
- To test: every vehicle on a steep road uphill, downhill and sideways; the wheel still turns it; on a level road, a
  vehicle path and vanilla ramps as before; then on a server.

## Stair path (asked 2026-12-24, not started)
Noted as "stair path" only; the design is still to be decided with the user before building.
