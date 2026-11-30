# What is checked and what is not

perfboard is **experimental** where it places parts and in its schematic tools, and a beta everywhere. This page
says what it checks on a board, what it does not, and what it gave on 11 real boards. The schematic tools have
their own page: [Schematics (experimental)](schematic.md). A wrong board can cost you an order and weeks, so read
it before you trust a result.

**A private design:** perfboard sends nothing, but Claude reads every tool answer (part and net names, counts,
the board pictures it asks for), and that goes to Anthropic as part of your chat, as anything you paste into
Claude does. More: [Safety and trust](safety.md).

## KiCad's own DRC has the last word
- `check_drc` runs KiCad's full design rule check (DRC), with your board's own rules (its project and its custom
  rules file). It is KiCad's own code, not a copy of it.
- That code is from a KiCad newer than the one you have (KiCad 10.99, a nightly build newer than 10.0, commit `137344c0`). Its counts by type can
  differ from KiCad 9's and 10's. One example (a 4-layer board routed and saved by perfboard, then opened in
  each): silk over copper 16 in perfboard, 11 in KiCad 9.0.9, 16 in KiCad 10.0.8. So the last word is the DRC
  **in your own KiCad**.
- **perfboard lists every finding for each track.** KiCad's DRC stops at the first finding of each track unless
  "Report all errors for each track" is ticked (`kicad-cli pcb drc --all-track-errors`). So your KiCad may show
  fewer clearance findings, and fewer of a few other types (shorts, crossing tracks, hole clearance, copper to the
  board edge, solder mask bridges). Measured on KiCad's demo board multichannel as it ships:
  perfboard 24 clearance errors; KiCad at perfboard's own version 24 with the box ticked (the same 24 pairs of
  items) and 12 without it; KiCad 9.0.9 and 10.0.8 as they come, 12. KiCad 9 and 10 with the box ticked were not
  measured. To compare finding for finding, tick the box in your KiCad's DRC window.
- **After each move**, perfboard runs a quick check of the moved parts. It answers for 16 of KiCad's 45 kinds of
  finding (shorts, clearance, hole clearance, courtyards, unconnected items, silk, board edge, and more). For the
  other 29 it says "a full DRC checks it", and every answer of the quick check says what it did not look at,
  copper pours included. The quick check never replaces the full one: its answers, and the route's, tell Claude to
  run the full DRC before it finishes.
- **Copper pours** are not refilled after a move until you ask (`refill_zones`). Every answer says when the pours
  are stale (out of date).

## What is left, after a route
- The route answer's "left" is KiCad's own count of open connections after the route, with the pours refilled.
  It is the only number in the answer that reads as "left".
- Each open connection is named, by net and its two ends: up to 20 in the answer, power and ground first; then
  `show_unrouted` lists them, the longest first, as many as fit in one answer (about 55); `show_net` lists one
  net's open connections.
- Completion is not promised. Some boards come back with connections left: see the table below.

## Checks KiCad doesn't do
Claude can call `check_physics` for three first estimates of what KiCad's DRC doesn't check:
- **Power loops:** how far each switching regulator's input capacitor sits from the chip's pins, and its switch node,
  pad centre to pad centre. Regulators are found by pin names, so one named otherwise is not found.
- **Return paths:** a signal track over a gap in the ground or power plane under it, and a layer change with no
  return via near. Which signals are fast is a guess from their names.
- **Tracks too thin:** only for nets whose current you (or a datasheet) give. A net with no current is not checked.

Each is an estimate from the board's shapes by a simple rule, not a measurement or a simulation, and every answer
says what its check can't know. A finding is a place to look; no finding does not mean the board is right.

## What perfboard is not made for: the warnings at open
A board that asks for more still opens, but Claude gets a warning first, in these words (the gist), and is told to
pass it on before any change:
- **6 or more copper layers:** "N copper layers: perfboard is made and measured for 2- and 4-layer boards; on more
  layers its router may leave connections or run long".
- **Pair or length rules** (your rules file, or a net class with its own pair width or gap): "perfboard routes each
  of these nets alone, at the pair width KiCad's rules give it, but not side by side at the pair's gap, and it
  does not match lengths". KiCad's DRC checks a rules file's pair and length rules; it does not check a net class's
  pair width and gap, so look at those pairs yourself in KiCad. To keep your own pair routing: route the pairs in
  KiCad first, then open the board again; `route_board` keeps tracks that are already there as long as no part
  moved.
- **BGA-class parts** (a grid of pads under the body, on 4 or more nets): "perfboard's in-house router makes no
  fan-out (the short tracks and vias that lead inner pads out between the others), so connections to their inner
  pads may be left unrouted".
- **No board outline:** "perfboard can't tell where the board's edge is ...; draw a closed outline in KiCad and
  open the board again".
- **A rules file KiCad could not read:** "KiCad's DRC here runs without the board's custom rules; fix it in KiCad
  (Board Setup, Custom Rules)".
- **Two pours whose fill order perfboard had to choose** (old files): "that order is perfboard's, not the
  designer's: set a priority in KiCad (zone properties)".
- **Parts, tracks or vias whose ID is not their own** (two items with one ID, or the all-zero ID): the board opens,
  but every change is refused on it (moving, placing, routing, refilling), because perfboard finds items by their
  ID; the views, `check_drc` and `picture` still work. The fix: "open the board in KiCad's PCB editor and save it
  there (KiCad gives repeated IDs new ones when it opens a board, as its Tools > Repair Board does), then open it
  here again".
- **Refused, not warned:** a board file saved by a KiCad newer than perfboard's (newer than file version 20261031),
  and a board where two parts share one ID (perfboard keeps parts by their ID, so it can't open that board; the
  same fix in KiCad works).

**Not warned, though perfboard does not handle them:** blind, buried and micro vias (the router makes through vias
only); a USB pair left at KiCad's default pair values (it is routed as two plain tracks, with no warning); length
tuning patterns already on the board, which are lost without a word when a route clears the tracks.

The router does not choose a layer by how fast a net is, so it does not keep fast signals on the layer next to a
plane: it obeys a layer rule only when your board's own KiCad rules already hold one. The return-path check
(above) names the tracks that cross a gap in their plane on nets it guesses are fast, and counts the others
(Claude can ask for their list).

## Pairs are routed as plain tracks
Fast pairs (USB, Ethernet, CAN, current sense) are routed one net at a time, at the pair width KiCad's rules give,
but not side by side at the pair's gap, and with no length matching. Impedance is not checked. 6 of the 11 boards
we measured have such pairs: their net classes set a pair width and gap, and perfboard warns at open (the table
below does not show pairs).

## Power and ground pins on fine-pitch parts
On 4-layer boards with inner planes, power and ground pins of fine-pitch parts are often left open: the router
draws your net class's track width, and where that width does not fit out between the pins, the pin stays open. On
one board (kit-dev-coldfire, 538 connections) our first measured run left 37 connections, all of this kind; in the
table below it leaves 0 on the engineer's placement, and the "Left, by kind" column shows the power or ground
connections still left on the other boards. The route answer names each open pin, with what to do: "if this net has its own pour on another layer, add a via from the pin to
that pour in KiCad (never to another net's pour); if not, draw the track by hand; a fine-pitch pin may need a
thinner track than its net class asks for". The answer cannot yet tell on which layer a net's pour is: you look
it up in KiCad.

## Placement (experimental)
`place_parts` searches for new places for your parts. It is **experimental**, and Claude is told to use it only
when you ask; the main use is to route and check the board you placed.
- **It checks courtyards, then copper.** It keeps parts' courtyards apart, and it refuses a placement when every
  legal try puts copper too close by KiCad's own checks (shorts, clearance, hole clearance), naming the parts. In
  our first measured run, before that check, our placement made shorts on 2 of the 11 boards: castor-pollux-mainboard
  (a resistor's pad on a copper logo) and sol-mainboard (one part's pads on another's); in the table below, both
  are refused for copper instead. Its check is not a full DRC: always run the full DRC after it.
- **It may refuse.** Its rule is roughly "no two parts' courtyards may meet". On a board packed tighter than that
  (some designers put parts inside other parts' courtyards on purpose) it answers that it found no legal placement,
  or leaves parts further apart than a designer would. It refused 6 of the 11 boards we measured: 4 because every
  legal try put copper too close (multichannel, sol-mainboard, esp32-poe, castor-pollux-mainboard), and 2 as packed
  tighter than its rule (moteus-r5, and the one board not listed below).
- On a board that is already routed, placing parts throws the routing away; Claude is told to ask you first.

## What is not checked at all
- Footprints against the part's datasheet drawing.
- The board against its schematic: the board tools read only the board, so KiCad's check that a board matches its
  schematic is not run. The schematic tools do not make or change a board ([Schematics](schematic.md)).
- Impedance, pairs and lengths (above).
- Creepage and high voltage.
- Heat and EMC. Power loops and return paths only as the first estimates under "Checks KiCad doesn't do" above.
- Parts from KiCad's own footprint libraries, by the library checks: perfboard reads only your project's own
  library table (`fp-lib-table`), so parts from KiCad's libraries read "not checked". Parts from your project's
  own libraries are checked against them, by the rules of perfboard's newer KiCad. These rules see fewer
  differences than KiCad 9 and 10 do ([known problems](known-problems.md)).

## Measured on 11 boards

We measured 11 boards. 10 are listed here: the eleventh has left our test set since, so its numbers are not
shown. Where this page says "of the 11 boards", it counts that board too.

Measured with the release build of 2026-11-23, on the boards of our test set then: 4 of KiCad's own demo boards and 7
open boards from public repositories (pinned by commit, each with its licence), 2 and 4 copper layers.

Each board is tested in three ways: as its engineer shipped it, with the engineer's placement (its old tracks cleared, then routed by perfboard's in-house router), and with perfboard's own placement (then routed the same way). Every placed row is made twice, each time in a fresh engine, and the two must agree.

| Board | Layers | Parts | Conn. | As shipped: routed, vias | Placement | Routed | Left, by kind | Vias | Copper findings (new by items vs shipped) | Track list | Save for the user's KiCad |
|---|---|---|---|---|---|---|---|---|---|---|---|
| multichannel | 2 | 114 | 200 | 100.0 %, 29 | engineer's | 100.0 % | 0 | 42 | none (new by items: none) | `7e7dd611` (x2, equal) | KiCad 9.0: would write |
| multichannel | 2 | 114 | — | — | ours | refused: placement not legal | | | | | |
| one-air-max | 4 | 210 | 492 | 100.0 %, 410 | engineer's | 100.0 % | 0 | 228 | clearance 10 (new by items: none) | `23f280de` (x2, equal) | KiCad 9.0: would write |
| one-air-max | 4 | 210 | 492 | 100.0 %, 410 | ours (seed 1) | 99.8 % | 1: signal 1 | 257 | clearance 10 (new by items: none) | `9468fee2` (x2, equal) | KiCad 9.0: would write |
| kit-dev-coldfire | 4 | 160 | 538 | 100.0 %, 253 | engineer's | 100.0 % | 0 | 284 | none (new by items: none) | `36492681` (x2, equal) | KiCad 9.0: would write |
| kit-dev-coldfire | 4 | 160 | 538 | 100.0 %, 253 | ours (seed 1) | 99.3 % | 4: power/ground, plane 2, signal 2 | 326 | none (new by items: none) | `38cb5436` (x2, equal) | KiCad 9.0: would write |
| tigard | 4 | 92 | 311 | 100.0 %, 148 | engineer's | 100.0 % | 0 | 134 | clearance 2, copper_edge_clearance 2, drill_out_of_range 16, starved_thermal 1 (new by items: none) | `59ba2c4b` (x2, equal) | KiCad 9.0: would write |
| tigard | 4 | 92 | 311 | 100.0 %, 148 | ours (seed 1) | 95.2 % | 15: power/ground, plane 3, signal 12 | 145 | clearance 2, copper_edge_clearance 2, drill_out_of_range 16, starved_thermal 1 (new by items: starved_thermal 1) | `6d3ae2a3` (x2, equal) | KiCad 9.0: would write |
| sol-mainboard | 2 | 59 | 162 | 100.0 %, 122 | engineer's | 100.0 % | 0 | 73 | none (new by items: none) | `cffba9f6` (x2, equal) | KiCad 9.0: would write |
| sol-mainboard | 2 | 59 | — | — | ours | refused: placement not legal | | | | | |
| esp32-c3-devkit-lipo | 2 | 61 | 148 | 100.0 %, 88 | engineer's | 98.0 % | 3: power/ground, pour 2, other net with a zone 1 | 67 | hole_clearance 6, starved_thermal 3 (new by items: starved_thermal 1) | `2981d716` (x2, equal) | KiCad 9.0: would write |
| esp32-c3-devkit-lipo | 2 | 61 | 148 | 100.0 %, 88 | ours (seed 1) | 98.7 % | 2: power/ground, pour 2 | 73 | hole_clearance 6, starved_thermal 3 (new by items: starved_thermal 1) | `264fa428` (x2, equal) | KiCad 9.0: would write |
| esp32-poe | 4 | 143 | 364 | 99.7 %, 233 | engineer's | 91.8 % | 30: power/ground, plane 3, other net with a zone 10, signal 17 | 158 | clearance 3, shorting_items 1, starved_thermal 3 (new by items: starved_thermal 3) | `532e2df0` (x2, equal) | KiCad 9.0: would write |
| esp32-poe | 4 | 143 | — | — | ours | refused: placement not legal | | | | | |
| pico-ice | 4 | 101 | 326 | 100.0 %, 189 | engineer's | 98.8 % | 4: power/ground, plane 1, signal 3 | 180 | starved_thermal 2 (new by items: starved_thermal 1) | `7abdf0fb` (x2, equal) | KiCad 9.0: would write |
| pico-ice | 4 | 101 | 326 | 100.0 %, 189 | ours (seed 1) | 88.3 % | 38: power/ground, plane 3, power/ground, no zone 3, signal 32 | 135 | none (new by items: none) | `c7fb6197` (x2, equal) | KiCad 9.0: would write |
| moteus-r5 | 4 | 142 | 497 | 100.0 %, 692 | engineer's | 96.8 % | 16: power/ground, plane 2, other net with a zone 4, signal 10 | 135 | shorting_items 1 (new by items: none) | `b330a5b2` (x2, equal) | KiCad 9.0: would write |
| moteus-r5 | 4 | 142 | — | — | ours | refused: placement not legal | | | | | |
| castor-pollux-mainboard | 4 | 235 | 443 | 99.5 %, 358 | engineer's | 100.0 % | 0 | 164 | none (new by items: none) | `e1f670aa` (x2, equal) | KiCad 9.0: would write |
| castor-pollux-mainboard | 4 | 235 | — | — | ours | refused: placement not legal | | | | | |

**Placement**: the engineer's (the placement of the board's own designer, its tracks cleared) or ours (what `place_parts` does by default: seed 1, 8 seeds, 60 s, no gap between parts). **Route**: what `route_board` does by default: perfboard's in-house router, from an empty board, 600 s. **Routed**, **Vias** and **Left, by kind** are shown and never judged: KiCad's count after the pours are refilled, by the kind of net (power or ground, other nets, signals, by the net's name and what it connects to, and whether the board file has a pour or plane on it). **Copper findings** are the copper types of KiCad's DRC (errors, and dangling and co-located items at any severity) and which of them are new against the board as shipped, compared by the items they name (the type, the items and the layer). **Save** is what `save_board` would do for the KiCad version of the user's file: "would write" a file that KiCad version opens, or "would REFUSE" and why; the test itself writes no file. **HUNG**: the run passed its time limit (the route's 600 s; for ours also the placement search's 60 s; the run on the board as shipped 60 s; plus 60 s in each case) and its engine was stopped.

| Board | Placement | No hang | Same result twice | Left is KiCad's count, and named (kicad-cli, saved board) | Left is KiCad's count, and named (engine's own DRC, not the saved board) | Router drew nothing wrong | Placement adds nothing wrong | Not worse than our first measured run | Refused for copper | Refused: packed tighter | Physics checks |
|---|---|---|---|---|---|---|---|---|---|---|---|
| multichannel | engineer's | pass | pass | pass | pass | pass | n/a: the engineer's placement is not moved | pass: 0 left; our first measured run of these boards left 0 | n/a: the engineer's placement is not moved | n/a: the engineer's placement is not moved | pass: same bytes twice; listed: return path 0 (likely fast; 19 more counted), power loops 5, too thin 0; as shipped: return path 0 (likely fast; 19 more counted), power loops 5, too thin 0 |
| multichannel | ours | pass | pass: both refused the same way | n/a: the placement was refused: nothing was routed | n/a: the placement was refused: nothing was routed | n/a: the placement was refused: nothing was routed | pass: refused: the board is as the engineer's | pass: refused now: not legal: copper. all 2 legal tries put copper too close by... | yes: all 2 legal tries put copper too close; the best has 25 new findings | no: refused for copper | pass: same bytes twice; listed: return path 0 (likely fast; 19 more counted), power loops 5, too thin 0; the board as given (placement refused) |
| one-air-max | engineer's | pass | pass | pass | pass | pass | n/a: the engineer's placement is not moved | pass: 0 left; our first measured run of these boards left 0 | n/a: the engineer's placement is not moved | n/a: the engineer's placement is not moved | pass: same bytes twice; listed: return path 9 (likely fast; 152 more counted), power loops 18, too thin 0; as shipped: return path 5 (likely fast; 126 more counted), power loops 18, too thin 0 |
| one-air-max | ours | pass | pass | pass | pass | pass | pass: set apart: 684 with old tracks the route clears, 391 with pours the refill redraws | pass: 1 left; our first measured run of these boards left 1 | no: the first legal try had no copper finding | no | pass: same bytes twice; listed: return path 12 (likely fast; 137 more counted), power loops 18, too thin 0 |
| kit-dev-coldfire | engineer's | pass | pass | pass | pass | pass | n/a: the engineer's placement is not moved | pass: 0 left; our first measured run of these boards left 37 | n/a: the engineer's placement is not moved | n/a: the engineer's placement is not moved | pass: same bytes twice; listed: return path 45 (likely fast; 262 more counted), power loops 32, too thin 0; as shipped: return path 19 (likely fast; 141 more counted), power loops 32, too thin 0 |
| kit-dev-coldfire | ours | pass | pass | pass | pass | pass | pass: set apart: 905 with old tracks the route clears, 81 with pours the refill redraws | pass: 4 left; our first measured run of these boards left 50 | no: a later legal try had none, after passing over one with 3 copper finding(s) | no | pass: same bytes twice; listed: return path 59 (likely fast; 261 more counted), power loops 32, too thin 0 |
| tigard | engineer's | pass | pass | pass | pass | pass | n/a: the engineer's placement is not moved | pass: 0 left; our first measured run of these boards left 0 | n/a: the engineer's placement is not moved | n/a: the engineer's placement is not moved | pass: same bytes twice; listed: return path 6 (likely fast; 43 more counted), power loops 19, too thin 0; as shipped: return path 3 (likely fast; 39 more counted), power loops 19, too thin 0 |
| tigard | ours | pass | pass | pass | pass | MISS: 1 new: starved_thermal 1 | pass: set apart: 849 with old tracks the route clears, 296 with pours the refill redraws | pass: 15 left; our first measured run of these boards left 15 | no: the first legal try had no copper finding | no | pass: same bytes twice; listed: return path 11 (likely fast; 32 more counted), power loops 19, too thin 0 |
| sol-mainboard | engineer's | pass | pass | pass | pass | pass | n/a: the engineer's placement is not moved | pass: 0 left; our first measured run of these boards gave no count here | n/a: the engineer's placement is not moved | n/a: the engineer's placement is not moved | pass: same bytes twice; listed: return path 10 (likely fast; 21 more counted), power loops 12, too thin 0; as shipped: return path 9 (likely fast; 13 more counted), power loops 12, too thin 0 |
| sol-mainboard | ours | pass | pass: both refused the same way | n/a: the placement was refused: nothing was routed | n/a: the placement was refused: nothing was routed | n/a: the placement was refused: nothing was routed | pass: refused: the board is as the engineer's | pass: refused now: not legal: copper. all 8 legal tries put copper too close by... | yes: all 8 legal tries put copper too close; the best has 5 new findings | no: refused for copper | pass: same bytes twice; listed: return path 9 (likely fast; 13 more counted), power loops 12, too thin 0; the board as given (placement refused) |
| esp32-c3-devkit-lipo | engineer's | pass | pass | pass | pass | MISS: 1 new: starved_thermal 1 | n/a: the engineer's placement is not moved | pass: 3 left; our first measured run of these boards left 3 | n/a: the engineer's placement is not moved | n/a: the engineer's placement is not moved | pass: same bytes twice; listed: return path 3 (likely fast; 10 more counted), power loops 2, too thin 0; as shipped: return path 1, power loops 2, too thin 0 |
| esp32-c3-devkit-lipo | ours | pass | pass | pass | pass | MISS: 1 new: starved_thermal 1 | pass: set apart: 247 with old tracks the route clears, 77 with pours the refill redraws | MISS: 2 left; our first measured run of these boards left 0 (+2); the placement search passed over a seed for 1 copper finding(s) | no: a later legal try had none, after passing over one with 1 copper finding(s) | no | pass: same bytes twice; listed: return path 3 (likely fast; 12 more counted), power loops 2, too thin 0 |
| esp32-poe | engineer's | pass | pass | pass | pass | MISS: 3 new: starved_thermal 3 | n/a: the engineer's placement is not moved | pass: 30 left; our first measured run of these boards left 30 | n/a: the engineer's placement is not moved | n/a: the engineer's placement is not moved | pass: same bytes twice; listed: return path 31 (likely fast; 89 more counted), power loops 8, too thin 0; as shipped: return path 23 (likely fast; 80 more counted), power loops 8, too thin 0 |
| esp32-poe | ours | pass | pass: both refused the same way | n/a: the placement was refused: nothing was routed | n/a: the placement was refused: nothing was routed | n/a: the placement was refused: nothing was routed | pass: refused: the board is as the engineer's | pass: refused now: not legal: copper. all 5 legal tries put copper too close by... | yes: all 5 legal tries put copper too close; the best has 10 new findings | no: refused for copper | pass: same bytes twice; listed: return path 23 (likely fast; 80 more counted), power loops 8, too thin 0; the board as given (placement refused) |
| pico-ice | engineer's | pass | pass | pass | pass | MISS: 1 new: starved_thermal 1 | n/a: the engineer's placement is not moved | pass: 4 left; our first measured run of these boards left 4 | n/a: the engineer's placement is not moved | n/a: the engineer's placement is not moved | pass: same bytes twice; listed: return path 23 (likely fast; 187 more counted), power loops 30, too thin 0; as shipped: return path 9 (likely fast; 94 more counted), power loops 30, too thin 0 |
| pico-ice | ours | pass | pass | pass | pass | pass | pass: set apart: 1253 with old tracks the route clears, 178 with pours the refill redraws | pass: 38 left; our first measured run of these boards left 38 | no: the first legal try had no copper finding | no | pass: same bytes twice; listed: return path 26 (likely fast; 115 more counted), power loops 30, too thin 0 |
| moteus-r5 | engineer's | pass | pass | pass | pass | pass | n/a: the engineer's placement is not moved | pass: 16 left; our first measured run of these boards left 16 | n/a: the engineer's placement is not moved | n/a: the engineer's placement is not moved | pass: same bytes twice; listed: return path 11 (likely fast; 162 more counted), power loops 21, too thin 0; as shipped: return path 5 (likely fast; 67 more counted), power loops 21, too thin 0 |
| moteus-r5 | ours | pass | pass: both refused the same way | n/a: the placement was refused: nothing was routed | n/a: the placement was refused: nothing was routed | n/a: the placement was refused: nothing was routed | pass: refused: the board is as the engineer's | pass: refused now: no seed of 8 placed every part legally; the best leaves 16... | no: refused for another reason | yes: 70 of the 129 parts it moves already broke a rule as given; the best try leaves 16 breaking one | pass: same bytes twice; listed: return path 5 (likely fast; 67 more counted), power loops 21, too thin 0; the board as given (placement refused) |
| castor-pollux-mainboard | engineer's | pass | pass | pass | pass | pass | n/a: the engineer's placement is not moved | pass: 0 left; our first measured run of these boards left 0 | n/a: the engineer's placement is not moved | n/a: the engineer's placement is not moved | pass: same bytes twice; listed: return path 2 (likely fast; 104 more counted), power loops 19, too thin 0; as shipped: return path 0 (likely fast; 27 more counted), power loops 19, too thin 0 |
| castor-pollux-mainboard | ours | pass | pass: both refused the same way | n/a: the placement was refused: nothing was routed | n/a: the placement was refused: nothing was routed | n/a: the placement was refused: nothing was routed | pass: refused: the board is as the engineer's | pass: refused now: not legal: copper. all 8 legal tries put copper too close by... | yes: all 8 legal tries put copper too close; the best has 5 new findings | no: refused for copper | pass: same bytes twice; listed: return path 0 (likely fast; 27 more counted), power loops 19, too thin 0; the board as given (placement refused) |

Each line can fail. **No hang**: no run is stopped, and none ends after its time budget plus 60 s (see HUNG above). **Same result twice**: both runs give the same placement and the same list of tracks; the placement is compared by a hash of the part positions (rounded to 1 µm and 0.1 degree), and the track list by its own hash. **Left is KiCad's count, and named (kicad-cli, saved board)**: the route answer says how many connections are left, and that number equals the number of unconnected items in kicad-cli's own JSON DRC report of the saved board; the connections the answer names, and the whole list it is built from, are in that report by net and both ends, the pads' numbers included; the answer shows no other number that reads as what is left (N left, left N, N unrouted, unrouted N, N open, open N, N not joined, not joined N, N not routed, not routed N, N remaining, remain N, also with the words `more` or `connections` between), and only two wordings are allowed, each in its exact form: the revision line's `unrouted N` with N the answer's own count, and the in-house router's `its plan did not draw N (KiCad's count above is what is left)`. It is not judged when kicad-cli was not run. **Left is KiCad's count, and named (engine's own DRC)**: the same against the engine's own full DRC of the routed board, not the saved board; the DRC names a pad's part, not the pad, so two open connections of one net between the same two parts can not be told apart there. **Router drew nothing wrong**: no new copper finding of the types above that names a track, a via or a pour (the report does not say which: a finding of a pour alone, such as a starved thermal, counts), against the board as given (the engineer's row) or as placed (ours). **Placement adds nothing wrong** (ours): no new shorting, clearance or hole clearance finding after the placement, against the board as given, with two kinds of finding set apart and counted in the cell. One is a finding that names an old track or via of the board, none of them locked: the route clears the old tracks, so it is gone after a route. The other is a finding that names a copper pour whose fill was made for the old placement: the refill redraws it. The engine reports each item's kind and lock, read from KiCad's board, and the test uses them. A finding with a locked track or via among its items, a finding between two parts that moved, and a finding on a pour whose fill is fresh are not set apart: they count. A refused placement passes only if the board is as the engineer's (nothing moved). **Not worse than our first measured run**: no row leaves more connections than the same row of our first measured run of these boards; a row whose placement is refused now says so. If the run on a board as shipped did not finish, the two placement lines read not judged yet and the others are judged as usual. A finding's key is its type, its items and its layer; a track the router drew has an ID the board as given has not, so what names it is new; two findings between the same two parts at different pads have one key (counted per key, so one more is seen). **not judged yet**: the run's file has no such facts. **n/a**: nothing was routed or placed, so there is nothing to judge. **Refused for copper**: the placement was refused because every legal try put copper too close by KiCad's own checks, with how many tries and how many findings the best one had; for a placement that was made, what the copper check did. **Refused: packed tighter**: no try placed every part legally, and parts the job moves already broke a rule on the board as given, so a longer search or other seeds are not likely to help; the counts are the placement answer's. **Physics checks**: power loops, return path and too thin (the whole board; no currents given) on each run's board after the route, or on the board as given when the placement is refused: pass when no run gets an error or fails, the two runs (two engine processes) give the same bytes, and every report that lists findings has a source or a heuristic in its lists. The last test can not fail today: every report of a kind carries the same fixed lists, so it shows only that the lists are attached; whether each finding has its own source is shown by the engine's own tests, not here. The cell gives what the check listed: return path lists only the likely fast findings, and the cell adds how many more it counted. The engineer's row also shows the same checks on the board as shipped, as its engineer left it; that board is analysed once, so its answer is not compared between two processes.

**Not fixed yet:**
- The open power and ground pins (above).
- **Weak joints to a pour after a route.** After routing, a pad's joint to its copper pour can be weaker than the
  board's own rule asks (KiCad's "starved thermal"): 7 pads on 4 of the 11 boards in the table above. KiCad's DRC
  and `check_drc` name each one; today the cure is by hand in KiCad.

## Before you order boards
Open the result in your own KiCad. Refill the zones. Run DRC. Look at every pair, every power pin, and anything
the answers named. Review it as you would a colleague's work. The licence's "no warranty" stands.
