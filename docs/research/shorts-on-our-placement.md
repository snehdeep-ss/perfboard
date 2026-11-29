# Why our placement plus Loom gives shorts (B603, B608; 2026-11-18)

**Question:** the board bar (L1-T8) found new copper findings on "ours" rows (`place_parts`' default job, seed 1,
then a Loom route), with shorts on sol-mainboard and castor-pollux-mainboard, while the same engine routes the
engineer's placements clean. What shorts with what, and who put it there?

**Short answer.** Our placement. Every new short and clearance finding is between two parts' pads, or between a pad
and copper the placement does not see; none names a track or a via, so Loom is not in any of them. The placement's
legality is a rule about boxes: courtyards (or a box made from a part's pads and body when it has no courtyard) may
not meet, and a courtyard may not lie over another part's hole. KiCad's DRC also checks the copper itself. A
placement our score calls legal can therefore put copper on copper in five ways (below). One fault, five shapes.

## How it was found
On the build machine, with the engine of B601's fix (`77b9b88`, the same as main `dc3dacc`): for each board,
`perfboard-engine run` with the bar's two jobs (`optimize_placement` seed 1, 8 seeds, 60 s, no gap; then Loom,
`clear_existing`, 600 s) and `--save-copy`, then `perfboard-engine hello <copy> --drc-items` for every finding with
its items. Each run under `timeout -s KILL`, its own `HOME`. The counts equal the bar's.

## Each finding, and who put it there

| Board (ours) | Findings | The items | Shape |
|---|---|---|---|
| sol-mainboard | `shorting_items` 4, `clearance` 1 | U5's pads (`flash:SOIC-8`) on U3's pads (QSPI_D0, QSPI_D3, VDDIO against QSPI_D1, QSPI_CS) and on R7's pad (twice, one a 0.036 mm clearance) | A |
| castor-pollux-mainboard | `shorting_items` 2 | R31's pad (`/Castor/PULSE_OUT`, B.Cu) on two copper shapes of a logo footprint `G***` (B.Cu) | C |
| castor-pollux-mainboard | `clearance` 3 | R34 and R12 (0402, back) 0.18 mm from the through-hole pads of the pots RV6 and RV12 (front); clearance 0.20 | B |
| multichannel | `clearance` 25 (shipped 24, but other ones) | back-side 1206 parts (R, C) 0.25 to 0.28 mm from the pots' through-hole pads (RV1 to RV15) and from IC2; board minimum 0.30. All 25 are pad to pad; the shipped board's 24 are its tracks against pads | B |
| kit-dev-coldfire | `clearance` 3 | R210 and RCAN201's pads on the board's copper text "JTAG_EN" (F.Cu), actual 0 | D |
| esp32-c3-devkit-lipo | `hole_clearance` 7 (shipped 6) | the new one: BUT1 1.83 mm from the mounting hole MH3, whose own clearance is 1.85 mm; the other 6 are the fixed fiducials against the fixed holes, as shipped | E |
| esp32-poe | `hole_clearance` 10 (shipped 0) | C27, R22, R17, RST1, BAT_SENS_E1 near the hole MH1, R7 near MH2 (holes with their own clearance 1.55 mm) | E |
| esp32-poe | `shorting_items` 1, `clearance` 3 | all inside the footprint Class4_EN1 (a jumper: its own pads of two nets); the same on the engineer's placement | the footprint |
| esp32-poe | `starved_thermal` 9 (shipped 1) | the shield pads of LAN_CON1 on four layers and GND pads of R41, U9, D5 with one spoke where two are asked | not traced (B616) |

**The five shapes:**
- **A. Pads out of the courtyard.** sol's `flash:SOIC-8` has a courtyard of 5.7 x 5.1 mm that covers only the body;
  its pads reach 1.85 mm past it on both long sides. Our model takes the courtyard as the part's box (a pad's
  copper is read only for a part with no courtyard, `model/BoardBuilder.hpp`), so other parts may sit on those pads.
  KiCad's courtyard check passes too: the courtyards do not meet.
- **B. Copper clearance wider than the courtyards' margins.** A legal placement may put two courtyards 1 nm apart;
  the pads then keep only the two parts' margins between them (about 0.25 mm here), less than the board's or the
  net class's clearance (0.30 on multichannel, 0.20 on castor). Most hits are an SMD part on the back against a
  through-hole pad of a front part: the score counts the other part's pad as a hole box, but not the clearance
  round it.
- **C. A footprint's copper that is not a pad.** castor's logos are footprints of copper shapes with no pads and no
  courtyard. The placement fixes them ("no pads") and gives each only a small box at its origin, so a part can sit
  on the logo's copper.
- **D. The board's own copper graphics.** A text or shape on a copper layer is not in the model at all.
- **E. A pad's own clearance.** Mounting holes carry their own clearance (1.55 and 1.85 mm here); the placement
  keeps only the hole's box apart.

## One fault or several
One: the placement's legality has no copper in it. The five shapes are what that misses on these boards.
Not the router: Loom's walls and its own check are not in any of these findings (no track or via is named). Not the
pours: the only pour findings are esp32-poe's starved thermals, not looked at here (B616). Not the bar: the counts
come back the same from `perfboard-engine run` outside the bar.

## Why stage 1 and our tests did not see it
- Stage 1 (M7b) judged "ours" on multichannel and One-Air-Max seeds 1 to 3, with exit check 4 counting every copper
  error of the full DRC, pads included. It saw none because its placements were made with D1c's gap of 1 mm
  between parts (`adapters/mcp/src/d1demo/boards.py`, `GAP_NM`): that room hides shapes B and E and most of A. The
  MCP tool's default, which the bar runs and a user gets, is no gap (`answers.DEFAULT_GAP_MM = 0`).
- The boards were kind: multichannel and One-Air-Max have no part with pads out of its courtyard except One-Air-Max's
  five test points (fixed), no logo of copper, and One-Air-Max's two copper graphics lie away from the parts.
- Our placement tests check legality with our own model only; no test runs KiCad's DRC on a placement.
- The bar's "new" check compares counts by type with the board as shipped, so multichannel's 25 against 24 shows
  one new clearance, while all 25 of ours are new pad-to-pad findings.

## The small case
`tests/boards/placement-blind-copper/` (README there): one group per shape, A to E, each legal to our score and each
refused by KiCad's DRC. `tests/integration/kicad/PlacementBlindCopperTest.cpp` pins it: our score's overlap, outside
and keepout terms are 0, and the DRC finds the five errors. It runs under a 120 s deadline (the shared
`tests/integration/common/Deadline.hpp`, moved out of `ZoneTwinsTest`). Throwaway branch `check/b603` (`ec47966`, main
`dc3dacc` plus only these test files), on the build machine: build clean, the test passes in 0.34 s,
`scripts/test.sh` 1001 of 1001, `scripts/lint.sh` clean. No engine code changed, so no route can change.

## The options (nothing changed in the engine)
Any change to the placement's rules changes its score, and so the path of its search: the measured seed placements
of multichannel and One-Air-Max may move. So nothing was changed; the lead and the user decide (B615).
- **(a) A check after the search, no new search rule.** Before a placement is committed, KiCad's own copper checks
  (`clearance`, `shorting_items`, `hole_clearance`) run on the parts it moved (the scoped DRC of M5-T8b, or a full
  DRC on a small board), and a placement that adds such an error is reported "not legal: copper", with the parts
  named. Placements do not move; a placement that is bad today is told, not hidden. About a day.
- **(b) The part box learns its pads** (shape A): the box is the courtyard joined with the pads' copper. Changes
  nothing on a board whose pads lie inside their courtyards; on One-Air-Max its five test points grow (by 0.75 mm),
  so its seeds may move. About half a day.
- **(c) Copper the placement can't see becomes walls** (C, D): a footprint's copper shapes in its box, the board's
  copper graphics as fixed boxes. One-Air-Max has two board copper graphics. About a day.
- **(d) Clearance in the boxes** (B, E): each part's box grown by half the largest clearance its pads ask for (the
  board's minimum, its net classes, a pad's own clearance), holes by their own. Moves multichannel's placements
  (its 0.30 mm minimum is wider than its parts' margins). About a day, and a tuning question (more room costs
  wire length).
- (b) to (d) need the count sheet's nine rows run again and the user's word on moved placements; (a) does not.
