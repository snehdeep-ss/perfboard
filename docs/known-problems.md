# Known problems

The short list a new user is most likely to meet, each with what to do. The limits by design (layers, pairs, BGA
parts, placement) are on [the limits page](limits.md).

## Getting it running
- **Claude gives up while the image starts.** The first session downloads the image if you have not pulled it.
  Do: pull the image first, and if it is still slow, give Claude Code a longer start time-out
  ([Install and connect](install.md), steps 1 and 3).
- **A route is cut off before it ends.** A 4-layer board can take minutes (a board with 538 connections took
  about 3 minutes). Do: start Claude Code with the longer tool time-out ([Install and connect](install.md),
  step 3).
  Claude Desktop's own limit is not known yet: a route of 200 connections went through, and a route that takes
  minutes has not been tried.
- **`doctor` says `[FAIL] project folder`.** The folder is not mounted. Do: run it from your project folder, with
  the `-v` part of the line ([The first five minutes](first-five-minutes.md), step 1).
- **`doctor` or a save says the folder can't be written.** It is mounted read-only (`:ro`) or is not yours. Do:
  mount it without `:ro`, as a folder your user may write.
- **Slow on Windows.** Do: keep the project in WSL's own file system, not on `C:`
  ([Install and connect](install.md), "Windows: where the project lives").
- **The container can't read the folder on Fedora or RHEL.** Do: add `--security-opt label=disable`. Don't use
  `:Z`.
- **Not tested yet:** Docker Desktop, the Claude Code line with Docker (Docker is tested inside WSL2 on Windows
  from Claude Desktop, Podman on Linux from Claude Code), Claude Desktop with anything but Docker inside WSL2,
  the copy of a project from `C:` into WSL, and macOS.
  If one of them fails for you, please tell us: <https://github.com/snehdeep-ss/perfboard/issues>.

## Your design and Claude
- **Claude reads what the tools answer**: part and net names, counts, the pictures it asks for. That goes to
  Anthropic as part of your chat, as anything you paste into Claude does. perfboard itself sends nothing
  ([Safety and trust](safety.md)). Do: decide before you open a private design.

## Opening a board
- **`BOARD_TOO_NEW`**: your board was saved by a KiCad newer than perfboard's (a nightly build newer than file
  version 20261031). Do: if your KiCad has `kicad-cli pcb downgrade`, a copy saved with `--target 10.0` opens.
- **A warning at open** (more than 4 layers, pairs, BGA-class parts, no outline): the board opens, but parts of it
  may come back unrouted or unchecked. Do: read the warning; [the limits page](limits.md) says what each means.

## Routing
- **Connections left open, most often power and ground pins of fine-pitch parts on 4-layer boards.** Do: the
  answer names each one and what to do in KiCad (a via to the net's own pour, or a track by hand).
- **USB and other pairs come back as two plain tracks.** Do: route the pairs in KiCad first, then open the board
  again: a route keeps tracks that are already there, as long as no part moved.
- **Length tuning on the board is lost when a route clears the tracks, with no warning.** Do: keep the board's
  tracks (the default when no part moved), or tune again in KiCad.
- **A route that names Freerouting fails in the image** ("Freerouting is not in this build"). Do: leave the router
  out; perfboard's in-house router is the only one in the image.

## Placing parts (experimental)
- **"No legal placement"** on a board packed tighter than the placement's rule (2 of our 11 test boards), or
  because every try put copper too close by KiCad's own checks (4 of the 11). The answer names the parts. Do: keep
  your own placement, and route it as placed.
- **A placement it commits is checked for copper only on the parts it moved** (shorts, clearance, hole
  clearance): not the pours, not the old tracks, not KiCad's other checks. Do: run the full DRC after every
  placement, and undo it if the DRC finds new errors.
- **After a route, a pad's joint to its pour can be weaker than your rule asks** (KiCad's "starved thermal"; 7 pads
  on 4 of the 11 boards we measured). Do: `check_drc` names each one; strengthen the joint by hand in KiCad.

## Saving
- **Your board was saved by KiCad 8 or older.** perfboard saves the result for KiCad 9.0, and the answer says your
  KiCad can't open it. Do: open it in KiCad 9.0 or newer.
- **"KiCad 9.0 can't hold this board as it is"**: the copy for your KiCad would lose something (a custom DRC rule
  your KiCad can't read is kept as a comment; a barcode becomes plain polygons), so perfboard saves the newest format
  only, which needs a KiCad nightly. Do: read the losses it names; if they are fine, say so, and Claude saves the
  copy for your KiCad with them.
- **3D models and a drawing sheet named by a path in your project folder** are not pointed back from the saved
  copy, so the copy's 3D view shows no models and its sheet border may be missing. No check reads them: the board
  itself is complete.
- **A journal saved by an older perfboard after a route that cleared the board's tracks may not replay.** On a
  board with stray vias, such a record can say the board "ended up different" when replayed by this version. A
  journal saved by this version replays. The saved board itself was complete either way.

## Schematics (experimental)
All of this part's limits: [Schematics (experimental)](schematic.md).
- **A saved schematic shows many ERC warnings in KiCad.** The copy carries no symbol library yet, and KiCad warns
  about each symbol whose library it can't find. Do: read the errors first; the warnings about libraries should go
  away when you point the project at your own symbol libraries (not tested).
- **The save answer says the copy "needs a KiCad nightly".** KiCad's downgrade named a loss, so perfboard kept the
  newest format. Do: read the losses it names; if they are fine, say so, and Claude saves the copy for your KiCad. If
  the answer says no copy is possible, saying yes will not help: that copy needs a KiCad nightly.
- **Not tested: opening a saved schematic in KiCad's schematic editor.** Only the command-line tools of KiCad
  10.0.8 and 9.0.9 read our copies. If the editor complains, please tell us.
- **The work on a new schematic is gone when its session ends unsaved** (the schematic program stopped, or another
  design was opened with its changes dropped). Do: say "save the schematic" when a step is done.
- **A change is refused with `SHEET_FULL`.** A new part or a longer name found no free room, since old parts never
  move. Do: follow the hint (a shorter name, another sheet, or leave the change out).
- **ERC errors that come from perfboard, not from your design:** the `PWR_FLAG` it draws on `GND` counts as a
  power output, and a rail fed through a jumper or a fuse keeps "power pin not driven". Do: read each such error
  against the circuit.

## Looks and checks
- **Text in a font the image does not have is drawn in DejaVu**, so pictures, and the DRC near that text (silk and
  text clearances, silk over copper), can differ from your KiCad. It has no Chinese, Japanese or Korean letters.
  Do: trust your own KiCad's DRC for silk.
- **DRC counts differ between perfboard and your KiCad**, even on an untouched board: perfboard's DRC is KiCad's
  code from a newer KiCad, and it lists every finding for each track, where KiCad's default stops at a track's
  first (on the demo board: 24 clearance errors in perfboard, 12 in KiCad 9 and 10). Do: tick "Report all errors for
  each track" in KiCad's DRC window to compare; the DRC in your own KiCad has the last word.
- **Your KiCad 9 or 10 can list "Footprint '...' does not match copy in library '...'" warnings that perfboard
  does not.** They come from parts on the bottom side whose library pads are turned (180° or 270°). KiCad 9 and 10
  compare a pad's angle exactly after flipping the part. perfboard's newer KiCad counts half a turn of a round,
  oval or rectangular pad as no change, because the pad looks the same. On the demo board that is 81 warnings, one
  for each part on the bottom side, on the board as it ships and on the board perfboard saves (KiCad 10 shows 91
  and 89 warnings there, perfboard 10 and 8). A real change in a library footprint (a pad's size, a hole, a missing
  footprint) is found by both. Do: read these warnings as KiCad 9 and 10's rule, not as a change to your parts.
- **`show_unrouted` lists about 55 open connections at most** in one answer. Do: ask for one net at a time
  (`show_net`).
- **Undo memory is capped at 600 MB a board.** Each route and each pour refill is kept so it can be undone. On a
  4-layer demo board from KiCad about 180 refills fit (measured); on a very large board far fewer, about 15 by our
  count (worked out, not run). Then the next change is refused and nothing is changed; undo still works for a few
  steps. Do: save (`save_board`), then open the saved copy (`open_board`): it starts with empty undo memory. You
  lose the undo history; the board file you opened is unchanged.
