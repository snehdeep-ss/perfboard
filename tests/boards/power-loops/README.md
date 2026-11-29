# power-loops (M5-T14)

The known-answer board for the power loops (M5 exit check 19; `src/perfboard/analysis/PowerLoops.hpp`). A 2-layer
board, 60 × 25 mm (from (10, 10) to (70, 35)), parts only: no tracks, no vias, no pours. **Written by a script**,
`make-board.py` in this folder (`python3 tests/boards/power-loops/make-board.py` writes the board again, the same
bytes), in KiCad 9's format. The laptop runs no KiCad, so `kicad-cli` did not write it; KiCad reads it as it is.
The unit test `tests/unit/analysis/PowerLoopsTest.cpp` builds the same parts in the model by hand, and
`scripts/power-loops.sh` checks `hello`'s numbers on this file against the sums below.

## The parts (all on the front, places in mm, KiCad's axes: x right, y down)

| Part | Place, angle | Pads (number: place in the part's own frame, net, pin name) |
|---|---|---|
| U1 (a buck) | (20, 20), 0° | 1: (-1, 0) VIN `V_{IN}` (KiCad's markup); 2: (0, 0) PGND `GND`; 3: (1, 0) SW `SW`; 4: (0, 1) VOUT `FB` |
| L1 | (25, 16), 0° | 1: (-1, 0) SW; 2: (1, 0) VOUT |
| C1 10uF | (19.5, 17), 0° | 1: (-0.5, 0) VIN; 2: (0.5, 0) PGND |
| C2 22uF | (22.5, 24), **180°** | 1: (-0.5, 0) VIN; 2: (0.5, 0) PGND |
| U2 (a 4-switch buck-boost, as BQ25672) | (40, 20), 0° | 1: (-1, -1) PMID `PMID`; 2: (0, -1) SW1 `SW1`; 3: (1, 0) PGND `GND`; 4: (0, 1) SW2 `SW2`; 5: (-1, 1) SYS `SYS` |
| L2 | (44, 20), 0° | 1: (0, -1) SW1; 2: (0, 1) SW2 |
| C3 10uF | (39.5, 16), 0° | 1: (-0.5, 0) PMID; 2: (0.5, 0) PGND |
| C4 10uF | (37.5, 25), 0° | 1: (-0.5, 0) SYS; 2: (0.5, 0) PGND |
| U3 (an MCU) | (60, 20), 0° | 1: (-1, 0) +3V3 `VDD`; 2: (1, 0) GND `VSS`; 3: (0, 1) IO `IO` |
| C5 100nF | (60, 16), 0° | 1: (-0.5, 0) +3V3; 2: (0.5, 0) GND |
| U4 (a load switch: the control) | (60, 30), 0° | 1: (-1, 0) BUS `SW`; 2: (1, 0) GND `GND`; 3: (0, 1) +3V3 `VIN` |
| R1 | (64, 30), 0° | 1: (-0.5, 0) BUS; 2: (0.5, 0) IO |
| U5 (a boost) | (20, 30), 0° | 1: (-1, 0) BIN `VIN`; 2: (0, 0) PGND `GND`; 3: (1, 0) BSW `SW`; 4: (0, 1) BOUT `FB` |
| L3 | (24, 30), 0° | 1: (-1, 0) BSW; 2: (1, 0) **BIN** (U5's own input) |
| C6 10uF | (19.5, 27), 0° | 1: (-0.5, 0) BIN; 2: (0.5, 0) PGND |
| U6 (an inverting converter) | (40, 30), 0° | 1: (-1, 0) IIN `VIN`; 2: (0, 0) PGND `GND`; 3: (1, 0) ISW `SW`; 4: (0, 1) INEG `FB` |
| L4 | (44, 30), 0° | 1: (-1, 0) ISW; 2: (1, 0) **PGND** (U6's own ground) |
| C7 10uF | (39.5, 27), 0° | 1: (-0.5, 0) IIN; 2: (0.5, 0) PGND |
| U7 (a controller) | (50, 30), 0° | 1: (-1, -1) CIN `VIN`; 2: (0, -1) CHO `HO`; 3: (1, -1) CSW `SW`; 4: (1, 0) CLO `LO`; 5: (-1, 0) PGND `GND` |
| L5 | (54, 30), 0° | 1: (0, -1) CSW; 2: (0, 1) COUT |
| C8 10uF | (49.5, 27), 0° | 1: (-0.5, 0) CIN; 2: (0.5, 0) PGND |

A part turned 180° has each pad at minus its place: C2's pad 1 is at (23, 24), pad 2 at (22, 24).

## The known answers, worked by hand

A loop's length is (capacitor + to the IC pin) + (the IC ground pin to capacitor −), each a straight line between
pad centres, each rounded to the nm. Its area is half the length × the capacitor's pad gap (1 mm on every capacitor
here).

**U1's hot loop.** SW (pad 3) meets L1's pad 1: a switch node. Input: `V_{IN}` (read as VIN), pad 1 at (19, 20).
Ground: `GND`, pad 2 at (20, 20). Two capacitors are between VIN and PGND:
- C1: + at (19, 17), − at (20, 17): 3 + 3 = **6.000000 mm**. Area 6 / 2 × 1 = **3.000 mm²**.
- C2 (turned round): + at (23, 24), − at (22, 24): √(4² + 4²) + √(2² + 4²) = 5.656854 + 4.472136 = 10.128990 mm.
  Turned back to 0° (+ at (22, 24), − at (23, 24)) it would be √(3² + 4²) + √(3² + 4²) = 10.000000 mm: turned
  round, it is 0.128990 mm longer by itself.
- The shortest is C1: the loop is **6.000000 mm**.
- Switch node: U1.3 at (21, 20) to L1.1 at (24, 16): √(3² + 4²) = **5.000000 mm**.

**U2's two hot loops.** SW1 and SW2 both meet L2: two switch nodes, so SYS counts as an input (the boost side).
In U2's own frame, SW1 (0, −1) is 1 from PMID (−1, −1) and √5 from SYS (−1, 1): its input is PMID. SW2 (0, 1) is 1
from SYS and √5 from PMID: its input is SYS. The ground pin is `GND`, pad 3, at (41, 20) on the board.
- Buck side, C3: + (39, 16) to PMID (39, 19): 3; GND (41, 20) to − (40, 16): √(1² + 4²) = √17 = 4.123106. Loop
  **7.123106 mm**, area 7.123106 / 2 × 1 = **3.561553 mm²**.
- Boost side, C4: + (37, 25) to SYS (39, 21): √(2² + 4²) = √20 = 4.472136; GND (41, 20) to − (38, 25):
  √(3² + 5²) = √34 = 5.830952. Loop **10.303088 mm**, area **5.151544 mm²**.
- Switch nodes: U2.2 (40, 19) to L2.1 (44, 19): **4.000000 mm**; U2.4 (40, 21) to L2.2 (44, 21): **4.000000 mm**.

**U3's decoupling loop** (FindDecoupling's pair: C5 to U3's VDD, ground VSS). + (59.5, 16) to VDD (59, 20):
√(0.5² + 4²) = √16.25 = 4.031129; VSS (61, 20) to − (60.5, 16): the same, 4.031129. Loop **8.062258 mm**.

**U4** has a pin named SW, but no inductor on its net (BUS): no hot loop. (Its VIN pin shares +3V3 and GND with
U3, so FindDecoupling weighs it too; C5 sits nearer U3's VDD.)

**U5, U6 and U7: no loop may be reported** (M5-T14's review). Each has a pin named SW with an inductor on its net,
and an input capacitor next to its VIN and GND pins, but that capacitor's loop is not its hot loop:
- U5 is a **boost**: L3's other end is on BIN, U5's own input. Its hot loop runs switch, rectifier, output capacitor,
  ground. C6's loop would be 3 + 3 = 6 mm: **not reported**.
- U6 is an **inverting** converter: L4's other end is on PGND, U6's own ground. C7's loop would be 3 + 3 = 6 mm:
  **not reported**.
- U7 is a **controller**: it has gate-drive pins (HO, LO), so its switches are outside it. C8's loop would be
  VIN (49, 29) to (49, 27): 2, plus GND (49, 30) to (50, 27): √10 = 3.162278, so 5.162278 mm: **not reported**.
- Each is named, with its kind and "not measured", and its switch node is still measured: U5.3 (21, 30) to
  L3.1 (23, 30) **2.000000 mm**; U6.3 (41, 30) to L4.1 (43, 30) **2.000000 mm**; U7.3 (51, 29) to L5.1 (54, 29)
  **3.000000 mm**.
- Without the rule, the hot-loop total would be 23.426194 + 6 + 6 + 5.162278 = 40.588472 mm.

**Totals:** hot loops 6.000000 + 7.123106 + 10.303088 = **23.426194 mm**; switch nodes 5 + 4 + 4 + 2 + 2 + 3 =
**20.000000 mm**; decoupling **8.062258 mm**.

**The property test** moves each of C1 to C5 5 mm straight away from its pins (from the middle of its two IC pins
to the middle of its two pads): 5 moves, none may shorten its loop. C1, for example, moves from y = 17 to y = 12:
8 + 8 = 16 mm.

**Not in the board round trip** (`scripts/roundtrip-check.sh`): this file is made byte for byte by
`make-board.py`, not by KiCad's writer, so a copy KiCad writes back differs on nearly every line, which says
nothing about the round trip. The script's default set should leave it out (M5-T14's review, the lead's call).

The library names (`perfboard_test:...`) are in no library table, so the library checks say "not checked". With no
tracks, a full DRC lists every connection as unconnected: expected.

Made for perfboard; under the repository's licence.
