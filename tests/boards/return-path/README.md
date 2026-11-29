# return-path (M5-T16)

The known-answer board for the return-path check (M5 exit check 22; `src/perfboard/analysis/ReturnPath.hpp`, the
rule in `docs/design/physics-estimates.md`). A 4-layer board, 100 × 60 mm (from (10, 10) to (110, 70)), with its own
stackup. The unit test `tests/unit/analysis/ReturnPathTest.cpp` builds the same board in the model by hand (all but R1 and
R2, which carry no copper); `hello`'s
`return_path` block reads this file through KiCad.

## How the file is made
The check reads the pours' fills, so they must be KiCad's own. Two steps:
1. `make-board.py` (in this folder) writes the board with its pours **not filled**, in KiCad 9's format:
   `python3 tests/boards/return-path/make-board.py build/t16/return-path-unfilled.kicad_pcb`.
2. The engine fills every pour with KiCad's own filler and saves the board with KiCad's own writer:
   `build/Release/bin/perfboard-engine run build/t16/return-path-unfilled.kicad_pcb tests/boards/return-path/refill.jsonl --save-copy build/t16/return-path.kicad_pcb`,
   then the saved `.kicad_pcb` is copied here as `return-path.kicad_pcb` (its `.kicad_pro` beside it).

So the file in git holds KiCad's fills, in KiCad's form (fractured: each cut-out joined to the outline by a slit),
written by KiCad's own writer, not by the script. KiCad saved it in its newest form (`version 20261031`, generator
10.99), newer than any release, so `scripts/roundtrip-check.sh`'s default set (`corpus_boards()`: files a release
reads) leaves it out by its version; were it ever saved for a release, its text is KiCad's writer's anyway (unlike
`power-loops`, B643). Made on the build machine with the engine of the commit named in M5-T16's notes.

**The check:** `scripts/return-path.sh` (M5 exit check 22's known answers) runs `hello` on this board twice and
compares its `return_path` block with the table below; it needs a built engine (`scripts/build.sh`).

## The stackup and the band
F.Cu, prepreg 0.2 mm, In1.Cu, core 1.06 mm, In2.Cu, prepreg 0.2 mm, B.Cu; copper 0.035 mm each. A track on F.Cu
has In1.Cu as its reference, one on B.Cu In2.Cu. The height, by KiCad's rule (`LayerDistance`: an outer layer's
copper whole, an inner one's half): h = 0.035 + 0.2 + 0.0175 = **0.2525 mm** for both. The band (90 % of the
return current, ±6.3138 h) is **1.594 mm**.

## The planes (all zones: clearance 0.5 mm, smallest width 0.25 mm, islands kept)
- **In1.Cu, GND** over the whole board, with two cut-outs (holes in the zone's outline, so the fill follows them
  exactly): a **slot** x 29.75 to 30.25, y 24 to 36 (0.5 × 12 mm), and a **square** x 49.5 to 50.5, y 29.5 to 30.5
  (1 × 1 mm).
- **In2.Cu, split:** GND over x 10 to 60, +3V3 over x 60 to 110 (priority 1, filled first). KiCad keeps the zone
  clearance between them, so GND's fill ends 0.5 mm short of x 60.
- Every signal via cuts a clearance hole in both inner planes (its radius 0.3 mm plus 0.5 mm); the GND via joins
  both GND planes.

## The cases and what each must give

| Case | Copper | Expected |
|---|---|---|
| **1. slot (planted)** | SIG1 on F.Cu from (25, 30) to (35, 30), across the slot's middle | one `void`: length **0.500 mm** (the slot width, ± 1 µm), from (29.75, 30) to (30.25, 30); the way round 6 mm each way (to the slot's ends); In2's GND named under it as a far plane, 1.3475 mm from F.Cu (0.035 + 0.2 + 0.035 + 1.06 + 0.0175; named, not judged) |
| **2. split (planted)** | SIG3 on B.Cu from (55, 50) to (65, 50), across In2's split | one `split`, GND to +3V3: length the gap between the two fills (0.5 mm), no way round in the plane |
| **3. layer change (planted)** | SIG5: F.Cu from (20, 55) into a via at (25, 55), B.Cu out to (30, 55) | one layer change F.Cu → B.Cu: In1.Cu (GND) to In2.Cu (GND), no GND via within 5.08 mm; the nearest is the GND via at (45, 57), √(20² + 2²) = **20.100 mm** |
| 4. small cut-out (control) | SIG2 on F.Cu from (45, 30) to (55, 30), across the square | nothing: 1 mm along the track, the way round 0.5 mm, inside the band |
| 5. solid plane (control) | SIG4 on F.Cu from (70, 20) to (90, 20) | nothing |
| 6. return via (control) | SIG6: F.Cu into a via at (45, 55), B.Cu out; the GND via at (45, 57), 2 mm away | nothing |
| 7. capacitor (control) | SIG7: F.Cu into a via at (75, 55), B.Cu out over In2's +3V3; C1 (100 nF, GND to +3V3) at (75, 58), its GND pad 3.04 mm from the via | nothing: the return crosses from GND to +3V3 through C1 |
| 8. the via's own hole (control) | each track's last 0.8 mm into its via runs over the via's clearance hole in the plane | nothing: the way round is under the hole's radius |
| 9. pads only | R1 at (95, 65) and R2 at (100, 65), 0402, their pads on IO1 and IO2, no copper (the integration tests compare nets of pads alone with KiCad's ratsnest, so every corpus board has some) | nothing: no tracks |

So exactly **2 gaps** (the split first: no way round; then the slot) and **1 layer change**.

The library name (`perfboard_test:C_0402`) is in no library table, so the library checks say "not checked". With
nothing joining the tracks to pads, a full DRC finds dangling tracks and vias: expected, the board exists for its
copper.

Made for perfboard; under the repository's licence.
