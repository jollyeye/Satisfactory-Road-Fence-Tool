# Road Maker

A Satisfactory mod (C++, SML) that adds real roads: curved roads 1 to 4 foundations wide in asphalt,
concrete blocks or cyberpunk, lane lines, lane markings and lane text, intersections joining up to six roads,
tools to cut, split, reshape and round off roads, side slopes and arch bridges, road fences and fence walls, curved
beams, tunnel arches, a sign gantry, a boom barrier, and snapping for the game's paths, tracks, poles, signs and
foundations.

**Download / install:** [ficsit.app](https://ficsit.app/mod/RoadMaker) (use the Satisfactory Mod
Manager). Current version: **1.8.3**, for Satisfactory 1.2 (build 520140 or newer) with SML 3.12.1.

![A tractor on a glowing cyberpunk road beside an asphalt road with lane text and a lane arrow, guard rails, chain-link fences, street lights, an orange curved beam along an arch bridge, a chevron wall, direction signs and a tunnel arch](docs/screenshots/intro-1.8.jpg)

## Features

![Road Maker in the build menu](docs/screenshots/build-menu-1.4.png)

Everything is in one build menu tab, **Road Maker**: Roads, Fence Walls, Curved Beams, Edit road and Edit fence.

**Roads (Road Maker › Roads)**
- Road 1, 2, 3 and 4 wide: two clicks, curves drawn as quadratic Bezier curves; build modes Default,
  Straight, Smooth and Zoop. Snap to road ends, intersection ends and foundation edges.
- Road limits toggle (Left Alt, rebindable): up to 1 km long, no turn or slope limits, for big sweeping curves.
- Hold the snap key and aim at a built road (or an intersection curb) to build a road beside it in one click.
- Road Intersection: pick up to 6 free road ends, they are joined with curved curbs.
- Walking Path (2 m and 4 m): on its own or along a road's side, to widen it.
- Gap Fill: a slab filling the area between roads, walking paths and intersections.
- New roads start with as many lanes as they are foundations wide.
- Free to build; unlocks with the Road Maker milestone (Tier 1).

**Customizer**
- Road Lines tab: side lines on / off; 1 to 4 lanes, dashed or continuous (primary colour = middle
  lines, secondary = side lines).
- Road Lines › Markings: **Lane Arrow** (6 arrows), **Lane Number** (0 to 9) and **Lane Vehicle** (the
  game's Tractor, Truck, Explorer, Factory Cart and Cyberwagon icons). Aim at a lane, the mouse wheel
  picks the variant, click paints, middle click picks a painted one again. Sized to the lane, lying on the road surface, in the
  road's line colours (glowing on cyberpunk roads); they move along when a road is reshaped.
- Road Lines › Markings › **Lane Text**: text in any language painted down a lane (R opens its text box).
- Material tab › Roads: Asphalt, Concrete Blocks, Cyberpunk, switched in place (Gap Fills too).

**Tools (Road Maker › Edit road, Edit fence)**

![The road tools in the build menu, in an earlier version](docs/screenshots/road-tools.png)

- Cut Road (optionally cutting its fences too), Split Road (lengthwise, in 8 m steps), Join Road (two
  roads end to end into one), Merge Road (two roads side by side into one wider road), Adjust
  Joint (move where roads meet; straight roads stay straight), Smooth Joint (round a corner with a flush
  curve; also three or more roads, or a road and an intersection), Cut Fence, Join Fence.
- Stairs: concrete stairs between two road ends or between any two curves, or a sloped road, walking path or gap fill turned into stairs.
- Side Slopes: raised roads and intersections get a normal (34°) or steep (53°) bank or a straight wall down to the
  terrain; raised roads also a single arch or an arch bridge on pillars.

![Smooth Joint and Side Slopes, before and after](docs/screenshots/smooth-joint-side-slopes.jpg)

**Fences, walls and signs**
- Guard Rail (H-beam material, paintable), Cement Blocks, Metal Grid Fence (woven chain-link): follow a
  road edge or intersection curb.
- Fence walls (Road Maker › Fence Walls): FICSIT, Concrete, Steel and Steel Mesh, 4 m tall, and Concrete,
  FICSIT, Steel and Sign Wall 1 m, stackable, painted and switched like the game's walls.
- Sign Wall, 4 m and 1 m: a sign design along the whole wall, edited with E in the game's sign editor.
- Sign Gantry: the game's H-beams across one road or a whole carriageway (pick both sides), 8 to 24 m high;
  signs snap to it every 2 m.
- Tunnel Arch: a rounded concrete-block arch over roads, from road edges or fence wall tops, arc up to a semicircle.
- Signs, wall attachments (wall mounts, wall holes, ladders...), beams and pillars snap to fence walls, the gantry
  and the tunnel arch.
- Sign backgrounds: Chevrons Left and Chevrons Right in the game's sign editor.
- Boom Barrier: a post and a hologram arm across the road (on road edges or foundations); Automatic, Always open
  and Always closed (self-driving vehicles stop before the arm); Automated Machines hooks.

**Curved Beams (Road Maker › Curved Beams)**
- Curved versions of eight of the game's beams (Painted, H-Beam, Cross, Metal, Round Concrete, Braided Cable, Braided
  Cable Cluster, Shelf): two clicks from surface to surface, or Follow the Curve along roads, fence walls, intersection
  curbs and tunnels.

**Map:** roads and intersections drawn on the game's map, with **Show Roads on Map** in its side menu. For map modders: the roads are drawn directly above the map picture (`mMap` in Widget_Map's `Overlay_0`), so anything you add to that overlay draws on top of them.

**Road Mode for blueprints:** a build mode on any blueprint: two clicks lay it along a curve, the
pieces along its arrow bending with it and the rest repeating; belts, pipes, rails and paths joined
from tile to tile; costs what it gives back when dismantled.

![A road blueprint laid along a curve with Road Mode](docs/screenshots/blueprint-road-mode.jpg)

**Snapping for game buildings**
- One-click vehicle paths and railway tracks along a lane, and all connections through an
  intersection at once (snap key).
- Power poles and street lights snap to the fence lines, and street lights don't shine through raised roads; paths and tracks snap to road ends per lane;
  foundations, frames and ramps snap to road ends.

**Build animations:** roads and fences are revealed along their length, with the game's build sounds.

**Performance:** only a few numbers are saved per piece (meshes are rebuilt on load); distant pieces
switch to simpler meshes; long roads and fences are drawn in sections of up to 100 m.

The full player description and the changelogs are in [`Tools/Release/ficsit-page.md`](Tools/Release/ficsit-page.md).

## Building from source

1. Set up the Satisfactory modding environment (docs.ficsit.app): the custom Unreal Engine, Visual
   Studio and the SML Starter Project.
2. Clone this repo into the starter project as `Mods/RoadMaker`.
3. Edit the paths at the top of [`Tools/update-and-package.bat`](Tools/update-and-package.bat) and run it. It:
   1. pulls the latest code;
   2. builds the editor;
   3. creates or updates every Blueprint asset with [`Tools/create_assets.py`](Tools/create_assets.py)
      (buildables, holograms, descriptors, recipes, the milestone, build menu and customizer entries,
      icons from `Tools/Icons`);
   4. builds the materials with [`Tools/make_materials.py`](Tools/make_materials.py);
   5. packages the mod into the game folder.

   It ends with ALL DONE, or FAILED with the details in `update-log.txt`.
4. Release zips: Alpakit Release, see [`Tools/Release/HOW-TO-RELEASE.md`](Tools/Release/HOW-TO-RELEASE.md).

No Blueprint is edited by hand: the Python scripts are the source of truth for the assets.

## Repository layout

| Path | What |
|---|---|
| `Source/RoadMaker/.../Buildables` | Road, fence, intersection, gantry, curved beam and lane marking buildables (procedural meshes rebuilt from saved inputs) |
| `Source/RoadMaker/.../Holograms` | Placement for each buildable and the road tools |
| `Source/RoadMaker/.../Snapping` | Hooks that make the game's own holograms snap to roads, fence walls and the gantry |
| `Source/RoadMaker/.../Customization` | Road Lines tab, markings painting, road and fence wall materials in the customizer |
| `Source/RoadMaker/.../Templates` | Road Mode for blueprints |
| `Source/RoadMaker/.../Map` | Roads on the game's map |
| `Source/RoadMaker/.../Net` | Multiplayer: what players ask the server to do |
| `Source/RoadMaker/.../Lights` | Lamps stopping at roads |
| `Source/RoadMaker/Private/RMGeometry.cpp` | Curves, road / fence / intersection mesh building |
| `Tools/` | Asset and material scripts, build script, icons (`Tools/IconSource` renders them) |
| `Tools/Release/` | Mod page text, changelog, release steps, logo |
| `docs/` | Roadmap, developer notes, screenshots |

## Roadmap

Latest: [1.8.3](docs/ROADMAP-1.8.3.md). Earlier: [1.8.2](docs/ROADMAP-1.8.2.md), [1.8.1](docs/ROADMAP-1.8.1.md),
[1.8.0](docs/ROADMAP-1.8.0.md), [1.7.0](docs/ROADMAP-1.7.0.md), [1.6.1](docs/ROADMAP-1.6.1.md),
[1.6.0](docs/ROADMAP-1.6.0.md), [1.5.1](docs/ROADMAP-1.5.1.md), [1.5.0](docs/ROADMAP-1.5.0.md), [1.4.0](docs/ROADMAP-1.4.0.md),
[1.3.0](docs/ROADMAP-1.3.0.md), [1.2.0](docs/ROADMAP-1.2.0.md).

## License and credits

Made by [jollyeye](https://github.com/jollyeye). Chinese (Simplified) translation by muaxl.
Multiplayer and dedicated servers (Windows and Linux) are supported but lightly tested; please report issues on GitHub.
