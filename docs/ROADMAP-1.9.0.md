# Road Maker 1.9.0 roadmap

Started 2026-12-24, after 1.8.3 (released 2026-12-23).

## Boom Barrier: new post, "Blade" (asked 2026-12-24, written, to build and test)
The old post was too simple. Three designs were previewed (Cabinet, Blade, Projector); the user chose the Blade and dropped
the others. It replaces the old model: barriers already built change too. The hologram arm, placement, modes, window and
Automated Machines hooks are unchanged. Previews: `docs/concepts/boom-barrier/`.
- Two painted shells (primary colour) leaning towards the road round a dark core; a steel foot with cut corners.
- Status lights in the mode's colour (green / orange / red): two lines up the front, over the top and down the back, the
  ring round each lens, the line round the arm's slot.
- Asked by the user: a camera lens inside the light ring on both road sides, and a louvred vent instead of grey bars. The
  lens **glows in the paint's secondary colour**, at full brightness (a dark secondary gives its pale tint, black gives
  white: a glow in dark grey would not show).
- Code: `RMBarrierModel` (plain geometry; about 3,800 triangles, 1,150 beyond 40 m, nothing past 250 m; made once and
  shared). Still three materials: steel, `M_RM_BarrierBody` (vent grille removed), `M_RM_BarrierLight` (now the whole
  trim: dark parts, vent, status lights, lens, told apart by UV0.x; the lens' glow sits 5.5 cm behind the glass and moves
  with the view).
- New build-menu icon. Text changed: `BoomBarrier.Desc` (the PO keeps the old translation, which lacks the lens colour:
  tell muaxl).
- Checked outside the game: the geometry compiles against a small stand-in for the engine types and is what the previews
  show; the lens shader's axes checked against exact geometry. Not checked: the engine build and the materials.
- To test: old and new barriers show the new post; painting changes shells and lens; the three modes' lights; the switch at
  40 m; the placement hologram; a barrier in a blueprint; the icon.
