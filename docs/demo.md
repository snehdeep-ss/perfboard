# A 10-minute demo: KiCad's multichannel board

A script anyone can repeat. The board is KiCad's own `multichannel` demo (an audio mixer: 2 copper layers, 114
parts, 200 connections). You route it as its designer placed it, check it, look at it, and save it for your KiCad.
Each number below says where it was measured. Your times will differ; the counts should not.

## 1. Get the board
Make a new, empty folder for the demo and run one command in it. The image carries the demo board, and the
command copies it into a new folder `perfboard-demo/` inside yours:
```bash
mkdir perfboard-try && cd perfboard-try
# Docker
docker run --rm --init --network none -v "$PWD":/boards ghcr.io/snehdeep-ss/perfboard demo
# Podman (rootless)
podman run --rm --init --network none -v "$PWD":/boards ghcr.io/snehdeep-ss/perfboard demo
```
It needs no network and no Claude. It writes only `perfboard-demo/` in your folder, as you (not as root), and it
never writes over anything: if `perfboard-demo` is already there, it says so in one line and changes nothing. It
prints what it wrote and what to say to Claude next, which is the first line of step 3 below:
`Open perfboard-demo/multichannel_mixer.kicad_pcb and tell me what you see.` From a source build, the same command is `adapters/mcp/run.sh demo --board-root FOLDER`.

The board is `multichannel_mixer.kicad_pcb` (board file version 20241229), with its project, its `fp-lib-table`
and its `multichannel_mixer.pretty` library, copied byte for byte from KiCad's source at commit
`137344c04fa529111bb9b098fd561774e28d5a1e` (the KiCad perfboard is built on). KiCad's schematics for the demo are
not copied: this demo is about the board. The same demo from another KiCad version may give other numbers. KiCad's
demo files are under the CC BY-SA 4.0 licence.

## 2. Check, and connect
In the folder you made in step 1 (not `perfboard-demo/`), run `doctor`, add perfboard to Claude Code and start Claude Code with the longer
tool time-out: the three lines are in [Install and connect](install.md), steps 2 and 3. Expect
`RESULT: all 8 checks ok` from `doctor` (about 1 second for its checks, about 2 seconds for the whole container
run).

## 3. Say these to Claude, one at a time

**"Open perfboard-demo/multichannel_mixer.kicad_pcb and tell me what you see."**
Expect: 2 copper layers, 114 parts, no warnings about the board at open (nothing perfboard can't work with), and
"full DRC at open: 24 errors, 10 warnings". (The board as it ships has 24 clearance findings. KiCad 9's and
10's own DRC count 12 as they come: KiCad's DRC as it comes stops at the first finding of each track, and
perfboard lists them all ([limits](limits.md)). After the route below, which clears its tracks, the full DRC
finds no errors.)

**"Route it as it is placed, from an empty board: clear the existing tracks."**
The board ships already routed, so this clears the designer's tracks and lets perfboard's in-house router draw them again,
on the designer's placement. Expect: 200 of 200 connections joined, 42 vias, and `left: 0 connections`. The whole
answer is in [the first five minutes](first-five-minutes.md), step 4. The route took 3.7 s inside the image on our
16-core test machine.

**"Run the full DRC."**
Expect: 0 errors, 8 warnings.

**"Show me a picture of the board."**
Expect: a PNG of the routed board.

**"Save the board for my KiCad."**
Expect: a new folder `perfboard-out/multichannel_mixer-1/`, "Saved for KiCad 9.0 by KiCad's own downgrade (file
20241229)" and "Opens in: multichannel_mixer-1.kicad_pcb: KiCad 9.0 or newer".
The journal's line says `perfboard-engine replay <the board> <this file>` rebuilds it.

The tools' own time for these five steps, in a session on the release build: 11.4 s in all, over 14 tool calls
(the route 6.4 s of it; Claude also asked for the physics estimates on its own). The rest of the 10 minutes is
Claude reading and you reading.

## 4. Open it in your KiCad
Open `perfboard-out/multichannel_mixer-1/multichannel_mixer-1.kicad_pro`. Refill the zones (press B) and run DRC.
In our checks KiCad 9.0.9 and KiCad 10.0.8 both opened this saved board with the same counts as perfboard's: 114
parts, 959 tracks, 42 vias, 6 zones, 9 filled polygons. Their DRC counts by type can differ a little from
perfboard's ([limits](limits.md)).

## 5. Optional: the experimental placement
To see why placing parts is called experimental, open the board again and say **"Place the parts (experimental),
then route the board."** On this board the placement is refused today, and nothing moves: every placement it
found that keeps the parts' courtyards apart put copper too close by KiCad's own checks (in our run on the release
build, 2 such tries, the best with 25 new findings), and the answer names the parts. So there is nothing to route
after it. The designer's own placement routes completely, as above.

## For developers: the scripted session
A source build can run the same kind of session without Claude: `packaging/check-image.sh` runs
`packaging/mcp_check.py` against an image, started the way Claude starts it, on this board: open, place, route
(clearing the tracks), full DRC, picture, save, and a route that names Freerouting (refused: not in the image). It
places before it routes, so its numbers are those of step 5, not of step 3.
```bash
packaging/check-image.sh localhost/perfboard:<short commit>
```
It is written for our own build machine (rootless Podman); see `packaging/README.md`.
