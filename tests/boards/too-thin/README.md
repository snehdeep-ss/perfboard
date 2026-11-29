# too-thin (M5-T17)

The known-answer board for the too-thin check (M5 exit check 23; `src/perfboard/analysis/TooThin.hpp`, the rule
in `docs/design/physics-estimates.md`). A 4-layer board, 60 × 40 mm (from (10, 10) to (70, 50)), with its own
stackup. The unit test `tests/unit/analysis/TooThinTest.cpp` builds the same board in the model by hand; `hello`'s
`too_thin` block reads this file through KiCad.

## How the file is made
`python3 tests/boards/too-thin/make-board.py` writes `too-thin.kicad_pcb` here, in KiCad 9's format. It has no
pours, so nothing needs KiCad's filler: the file is the script's text (as `power-loops`), so
`scripts/roundtrip-check.sh`'s default set should leave it out, as it should `power-loops` (B643).

The currents are in `currents.json` (the form `hello --currents` reads: `{"nets": [{"net", "current_ma",
"temperature_rise_c"}]}`, each number with its source): PWR, EDGE_LO, EDGE_HI, INNER, IO1, NOSUCH and NECK, each
**2 000 mA** and a **20 °C** rise, source kind `user` ("the planted case", this README's case).

**The check:** `scripts/too-thin.sh` (M5 exit check 23) runs `hello --no-drc --currents currents.json` on this
board twice and compares its `too_thin` block with the table below; it needs a built engine (`scripts/build.sh`).

## The stackup, and the width 2 A needs
F.Cu, prepreg 0.2 mm, In1.Cu, core 1.06 mm, In2.Cu, prepreg 0.2 mm, B.Cu; copper **0.035 mm** (1 oz) on each.
F.Cu and B.Cu are the outer layers.

Brooks and Adam's outer fit (2015, §3, Eq. 3-2, p. 11; the calculator `calc::CalculateTrackWidth`, the MCP tool
`calc_track_width`): ΔT = 215.3 × I² × W^-1.15 × Th^-1.0, I in A, W and Th in mil (1 mil = 25 400 nm). So
W = (215.3 × I² / Th / ΔT)^(1/1.15). With I = 2 A, Th = 35 000 nm = 1.3779528 mil, ΔT = 20 °C:
215.3 × 4 / 1.3779528 = 624.98514; / 20 = 31.249257; ^(1/1.15) = 19.946220 mil = 506 633.99 nm, rounded up to
the next nm: **0.506634 mm** (506 634 nm), "about 0.5 mm". A track's rise at 2 A is 624.98514 × W^-1.15: at 0.25 mm
(9.8425197 mil) **45.06 °C**; at 1 mm 9.15 °C; at 0.506 mm 20.03 °C; at 0.507 mm 19.98 °C. These are figures of the
fit for a long track, not temperatures the copper reaches.

## The cases and what each must give

| Case | Copper | Expected |
|---|---|---|
| **1. too thin (planted)** | PWR (2 A): F.Cu, 0.25 mm from (15, 15) to (25, 15), then 1 mm from (25, 15) to (35, 15) | `too thin`: needed **0.506634 mm** (the calculator's, to the nm); the narrowest 0.25 mm; the one thin track listed is the 0.25 mm one (10 mm of the 20 mm); the 1 mm track is not listed; rise at 0.25 mm 45.06 °C |
| 2. just under (control) | EDGE_LO (2 A): F.Cu 0.506 mm, (15, 20) to (25, 20) | `too thin`, by 634 nm |
| 3. just over (control) | EDGE_HI (2 A): B.Cu 0.507 mm, (15, 25) to (25, 25) | `wide enough`, by 366 nm (the other outer layer) |
| 4. inner layer | INNER (2 A): In1.Cu 0.25 mm, (15, 30) to (25, 30) | `not checked`: the calculator's inner fit is 2 oz only (`UNSUPPORTED_CASE`, B225) |
| 5. no current | NOCUR: F.Cu 0.2 mm, (15, 35) to (25, 35), no current given | `not checked`, named in `nets_with_no_current` |
| 6. given, no copper | IO1 given 2 A (pads only); NOSUCH given (no such net) | IO1 named in `given_with_no_tracks`, NOSUCH in `given_not_on_board` |
| 7. switch node | U1 (VIN, GND, SW pins at x 49, 50, 51) at (50, 20), L1 (SW, VOUT) at (60, 20); SW on F.Cu 0.5 mm from (51, 20) to (54, 20) and (54, 20) to (54, 24), a via at (54, 24) | `switch_nodes`: U1's SW, routed **7.000 mm** (3 + 4), 2 tracks, 1 via, the narrowest 0.5 mm; the straight line from U1's SW pad (51, 20) to L1's (59, 20) **8.000 mm**. SW has no current: also named in `nets_with_no_current` |
| **9. covered by its own copper (planted)** | NECK (2 A): F.Cu 0.2 mm, (39.5, 40) to (40.5, 40), wholly inside J1's one 3 × 3 mm pad on NECK at (40, 40) (x 38.5 to 41.5, y 38.5 to 41.5) | `covered by its own copper: not judged`: all 11 samples of its centre line (both ends and every 0.1 mm) lie in the pad; 1 thin track of 1 mm shown, no rise; not counted as too thin |
| 8. pads only | R1 at (55, 45) and R2 at (60, 45), 0402, their pads on IO1 and IO2 (the integration tests compare nets of pads alone with KiCad's ratsnest, so every corpus board has some) | nothing: no tracks |

So exactly **2 too thin** (PWR first: 0.25 / 0.506634 is the worse share of the needed width; then EDGE_LO),
**1 covered by its own copper** (NECK), **1 wide enough**, **1 not checked**, 2 nets with tracks and no current (NOCUR, SW), 1 given with no tracks, 1 not
on the board. Not on this board, only in the unit tests (the board has no pours, so it needs no KiCad filler, and a
pour would move the other answers' pour notes): a pour of the net on the layer (said, heuristic), a thin track
covered by its pad and its own fill, one that leaves its fill for part of its length, one beside a pour, stale fills,
arcs, 2 oz inner copper, copper outside 0.5 to 3 oz (B233), an assumed stackup, a source with no title, a track of no
length.

The library name (`perfboard_test:...`) is in no library table, so the library checks say "not checked". The tracks
join no pads but U1's and J1's, so a full DRC finds dangling tracks and unconnected items: expected, the board exists for its
copper.

Made for perfboard; under the repository's licence.
