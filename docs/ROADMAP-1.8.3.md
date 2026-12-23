# Road Maker 1.8.3 roadmap

Started 2026-12-23, after 1.8.2. Fixes.

## Fix attempt: Smooth Joint / Adjust Joint do nothing in multiplayer (issue #39, written 2026-12-23, to build and test)
andrewfenn (1.8.2, dedicated server): neither tool applies. Cause not proven. Suspect: both placement checks asked for
`mStep`, which is not sent with the click, so if the server runs the check it always finds "nothing picked" and refuses.
The checks now go by the picked roads, which are sent. Against it: his 1.8.0 crash (#27) suggests the server accepted
Smooth Joint then.
- New server log lines (`LogRoadMaker`): "click received" with the roads that arrived, and a warning when nothing is built.
  No "click received": the click never arrived. "click received" and no warning: refused by the game, or built and not
  shown on the client.
- To test: single player, both tools (two roads, three or more roads, a road at an intersection) work as before;
  then on a server.

## Fix: road materials on Gap Fill in multiplayer (issue #35, written 2026-12-23, to build and test on a server)
andrewfenn (1.8.2, server): still does nothing. 1.8.2 fixed the material descriptors, but a client's click goes through
`URMRemoteCallObject::ServerSetRoadLook`, whose list of allowed pieces lacked `ARMBuildableFill`. Added.

## Fix: street lights shine through roads (issue #38, built 2026-12-23, tested by the user: the road blocks the light)
Reproduced by the user on medium: light on the road and on the ground under it, also after turning the light off and on. A
vanilla foundation blocks it once the light is turned off and on, also with `r.DistanceFieldShadowing 0`: not shadows.
Likely cause: the game's light pool measures a spotlight's reach to the nearest foundation / non factory building
(`FFGPoolType::bAdjustHeight`); our roads do not seem to count.
- `Lights/RMLampReach`: four times a second each pooled spotlight that has one of our roads, walking paths, intersections
  or fills in its way gets a shorter radius, in the proportion the game used for what is below. Restored when the road
  goes. `RM.LampReach 0` turns it off. The first 10 are logged ("Lamp reach: ...", the numbers to tune it with).
- To test: ground under a high and a low road dark; the road still lit well, up to its edges; removing the road lights
  the ground again; lights on foundations unchanged; fps with many lamps.
