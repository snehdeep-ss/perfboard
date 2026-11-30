# The first five minutes

What you do, and what you will see. The `doctor` output, the route answers and the save answer below were
captured from our own runs; commits, times and paths on your machine will differ. Two lines in step 3 (the warning
and the refusal) are the tool's own text, filled in for an example. Set-up first: [Install and connect](install.md).

## 1. `doctor`
Run `doctor` from your project folder (the line is in [Install and connect](install.md), step 2). What it printed
on our test machine:
This is 0.1.0's output. Since 0.2.0 the version line says 0.2.0, and one more line at the end says whether the
schematic part is in the image.
```
perfboard doctor: does perfboard work here? It needs no network and sends nothing.
It writes a copy of a small demo board in the temp folder, and tests perfboard-out/ in /boards with one small file; both are removed before it ends.
[ok]   engine starts: perfboard-engine started and answered on its private socket (0.3 s)
[ok]   demo board opens: ecc83-pp.kicad_pcb, 2 copper layers (0.0 s)
[ok]   versions: perfboard 0.1.0 (engine <commit>), built on KiCad nightly 10.99.0 (commit 137344c0); it reads board files up to version 20261031 (newer ones are refused with both versions) (0.0 s)
[ok]   demo board routes: perfboard's in-house router joined all 20 connections of the demo, with 0 vias (0.6 s)
[ok]   board files it writes: it writes board files of version 20261031 (the newest, KiCad nightly 10.99.0), 20241229 (for KiCad 9.0), 20260206 (for KiCad 10.0); nothing saved in your folder (0.1 s)
[ok]   project folder: /boards is readable and holds 2 board files (0.0 s)
[ok]   perfboard-out/: perfboard-out/ in /boards can be written; what doctor wrote there is removed (0.0 s)
[ok]   engine stops: the engine stopped, and its private folder is removed (0.2 s)
RESULT: all 8 checks ok (1.1 s)
```
If you forget the `-v` part, it says so, with the fix:
```
[FAIL] project folder: no project folder: /boards is not there. Fix: mount your project folder: -v "$PWD":/boards (see packaging/README.md).
```
And if the folder is read-only (`:ro`, or not yours):
```
[FAIL] perfboard-out/: perfboard-out/ in /boards can't be written (Read-only file system): the folder is read-only or not yours, so save_board would fail. Fix: mount the folder without :ro, as a folder your user may write.
```

## 2. Connect Claude
Add perfboard to Claude Code from the same folder, and start Claude Code with a longer tool time-out: both lines
are in [Install and connect](install.md), step 3, with the Claude Desktop settings.

## 3. Open your board
Say: "Open my board." With no name, Claude first gets the list of `.kicad_pcb` files in your folder. Then it opens
one. The answer says the board's copper layers and parts, any warnings, and the counts of KiCad's full DRC at open.
On KiCad's multichannel demo it says "2 copper layers, 114 parts", no warnings, and "full DRC at open: 24 errors,
10 warnings".

A board outside what perfboard is made for still opens, but with a warning first, which Claude is told to pass on
to you before it changes anything. For example, on a board with 6 copper layers:
```
6 copper layers: perfboard is made and measured for 2- and 4-layer boards; on more layers its router may leave connections or run long
```
All the warnings: [What is checked and what is not](limits.md).

A board saved by a KiCad newer than perfboard's is refused, and nothing changes:
```
BOARD_TOO_NEW: not opened: <board> is board file version 20991231, saved by a KiCad newer than perfboard's; perfboard reads board files up to version 20261031. Nothing was changed
```
Boards saved by KiCad 5 to 10 open. (perfboard's own KiCad is 10.99: a nightly build, newer than 10.0.)

## 4. Route it as you placed it
Say: "Route my board as it is placed." Claude calls `route_board`. If your board already has tracks and no part
has moved, they are kept, and the router adds what is missing. Say "clear the existing tracks first" for a route
from an empty board.

The answer always says what is **left**: KiCad's own count of open connections after the route. Up to 20 of them
are named in the answer; `show_unrouted` lists more (about 55 fit in one answer), and `show_net` lists one net's.
On KiCad's multichannel demo, routed from an empty board (time on our 16-core test machine):
```
routed with perfboard's in-house router in 3.7 s: 200 of 200 connections joined (100.0 %); tracks 2412.558 mm, vias 42
revision 1: routed; unrouted 0, ratsnest 0 mm, tracks 2412.558 mm, vias 42
left: 0 connections (KiCad's count after the route, its pours refilled): every connection is joined
what is wrong: run check_drc with no parts (KiCad's full DRC of the whole board); before you order, run DRC in KiCad too
existing tracks: clear (asked)
tracks and vias: 1001 added, 605 of the board's own replaced
the router's own count: first pass 200, passes 0; its plan did not draw 0 (KiCad's count above is what is left); its own check threw away 0 paths
```

On a harder board, it names what is left, power and ground first, with what to do. The start of a real answer on
a 4-layer board with 538 connections (its route took about 3 minutes):
```
left: 37 connections (KiCad's count after the route, its pours refilled), power and ground first, then the longest:
power and ground (37): if this net has its own pour on another layer, add a via from the pin to that pour in KiCad (never to another net's pour); if not, draw the track by hand; a fine-pitch pin may need a thinner track than its net class asks for
- GND: P303.40 to U301.105 (21.468 mm)
- +3.3V: U102.68 to U102.81 (6.649 mm)
...
17 more not named here: +3.3V 9, GND 8
show_unrouted lists them, the longest first, as many as fit in one answer; show_net NET lists one net's open connections
```
Read it as a to-do list for you in KiCad.

## 5. Check it
Say: "Refill the pours and run the full DRC." `refill_zones` refills every copper pour for the board as it is
now; `check_drc` then runs KiCad's full DRC with your board's own rules and gives the counts by type, then the
first findings of each type, errors first, then warnings, each with its place, its layer and the parts and nets
it names. This is what is **wrong**.
On the multichannel demo routed from an empty board, a full DRC right after the route gave 0 errors and 8
warnings, on the release build.

## 6. Look at it
Say: "Show me a picture of the board." `picture` gives a PNG of the layers you ask for, and can mark the DRC
findings.

## 7. Save it for your KiCad
Say: "Save the board." `save_board` writes a new folder `perfboard-out/<board>-<n>/` at the top of the folder you
gave perfboard (next to your board's own folder, not inside it). It
never writes over a file, and your own board file is never changed. The board is saved for the KiCad release of
the file you gave (9.0 or 10.0; a file from KiCad 8 or older is saved for 9.0).

The answer below is from a session on the release build, on KiCad's multichannel demo as `perfboard demo` copies it
(the folder `perfboard-demo/`), after the route of step 4 cleared its tracks and drew them again:
```
saved revision 1 of perfboard-demo/multichannel_mixer.kicad_pcb into perfboard-out/multichannel_mixer-1/, a new
  folder at the top of the folder you gave perfboard, next to perfboard-demo/ (not inside it); nothing written over:
  - multichannel_mixer-1.kicad_pcb: the board as it is now
  - multichannel_mixer-1.kicad_pro: its project (net classes, rule settings): the rules this session checked
    against, from the project beside the board, perfboard-demo/multichannel_mixer.kicad_pro
  - multichannel_mixer-1.journal.jsonl: every change of this session; `perfboard-engine replay <the board> <this
    file>` rebuilds it
  - fp-lib-table: the project's footprint libraries, still read from perfboard-demo/
  Saved for KiCad 9.0 by KiCad's own downgrade (file 20241229), the release of the board the user gave (the
    user's board file is version 20241229). Nothing was approximated or left out.
  Opens in: multichannel_mixer-1.kicad_pcb: KiCad 9.0 or newer.
  3D models and a drawing sheet named by a path in the project's folder are not pointed back. The user's own
    files were not changed. Before ordering boards: open it in KiCad, refill the zones (B), run DRC. The folder
    holds no schematic, so KiCad's DRC there cannot compare the board with one. Next: tell the user the folder
    and which KiCad opens it.
```
The journal's line says `perfboard-engine replay <the board> <this file>` rebuilds it, also after a route that
cleared the board's tracks.

## 8. Open it in your KiCad
Open the saved `.kicad_pro` (or `.kicad_pcb`) in your KiCad. Refill the zones (press B), run DRC, and review the
board as you would a colleague's work. KiCad's DRC in your own KiCad has the last word: perfboard's DRC is
KiCad's code, but from a newer KiCad than yours, and it lists every finding for each track (KiCad does too only
with "Report all errors for each track" ticked), so some counts can differ ([limits](limits.md)).
