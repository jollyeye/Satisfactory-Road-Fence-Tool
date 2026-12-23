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

## Street lights shine through roads (issue #38, looked at 2026-12-23, not changed)
Our road meshes cast shadows. Likely the game's street light casts none (not confirmed). Test: the same light on a
raised vanilla foundation at night.
