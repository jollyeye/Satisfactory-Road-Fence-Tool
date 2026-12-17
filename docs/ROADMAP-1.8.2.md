# Road Maker 1.8.2 roadmap

Started 2026-12-16, after 1.8.1 (released 2026-12-16). Fixes and refinements.

## Change: wider roads default to one lane per foundation (follow-up to issue #29, built 2026-12-16, to test in game)
New Road (3 wide) pieces now start with three lanes and new Road (4 wide) pieces with four lanes, matching their
build-menu icons. Road (1 wide) and (2 wide) keep their one- and two-lane defaults. Side lines remain on.

`ARMBuildableRoad::GetDefaultMarkings()` now sets a normal road's default lanes from its width in foundations
(clamped to 1..4). Walking paths keep the special case: one lane and no side lines. Only a new piece's initial
markings change: saved roads keep their saved markings, and middle-click sampling or continuing from an existing
road still copies that road's lines.

To test: build each of Road (1 wide), (2 wide), (3 wide) and (4 wide) on its own and beside or continuing an existing
road. The new roads should show 1, 2, 3 and 4 lanes respectively (3 wide: two dashed dividers; 4 wide: three dashed
dividers), with side lines on. Wider roads already painted or copied with other lane options keep them; middle-click
a differently painted road, build, and that style is copied; walking paths are unchanged.

## Fix: no "Press E" on a Sign Wall on a dedicated server (issue #30, built 2026-12-17, to test)
Identifier (1.8.0, dedicated server): no interact prompt on either sign wall. Single player works. Likely cause (read in
the code): the wall makes its hidden sign 0.5 s after `BeginPlay`, when it is already net dormant, so `mSign` never
reached clients until they rejoined; without it `IsUseable` is false. Fix: `EnsureSign` calls `ForceNetUpdate()`, as
for issue #21.
To test on a dedicated server: build both sign walls and, without rejoining, check the prompt, the editor, the design
on the front for both players, and the same after cutting a sign wall.
