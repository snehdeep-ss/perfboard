# Why no legal placement on moteus-r5 (B602; 2026-11-18)

In 2026-11 one board's results were taken out of this note (it is no longer used); the rest is as measured.

**Question:** `place_parts`' default job (seed 1, 8 seeds, 60 s, no gap) ends PLACEMENT_NOT_LEGAL on
moteus-r5, while the other 9 launch boards place. Which rules does the best try break, on which parts, and why?

**Short answer.** Our placement rule says no two courtyards may meet, measured by boxes. The designer broke that
rule on purpose: moteus-r5's project excludes 22 courtyard findings and leaves 29 more, with its power
stage's FETs, capacitors and resistors packed into each other's courtyards and parts under its AUX2H1 header. Our
boxes make it worse: a part turned 45° gets a box much larger than its courtyard (moteus-r5 has 10 such
parts). The connectors stay where they are (the engine's own rule), so the parts the designer put under them
or packed among them have nowhere legal to go. More seeds or time do not help.

## How it was found
On the build machine, engine `ec47966` (main's code at `1567082`), every run under `timeout -s KILL` with its own
`HOME`:
- the default job on the board, then 16 seeds and 300 s;
- a 2 s one-seed job on 17 boards (the 10 launch boards and 7 routed corpus boards) for our terms of the board as
  shipped (the report's "before");
- a job with every part named fixed, so the report lists every part breaking a rule as shipped;
- KiCad's own DRC as shipped (`hello --drc-items`), and again on copies of the projects with the courtyard rule set
  to "error", counting excluded findings too;
- the MCP adapter over stdio (`open_board`, `place_parts` with its defaults, `metrics`), for the answer a user gets.

## The board

| | moteus-r5 |
|---|---|
| Parts, moved by the job, fixed by the engine | 142, 129, 13 (connectors, test point, mounting holes) |
| Our terms as shipped | 96 pairs (120.7 mm²), 2 off the board |
| KiCad's courtyard check as shipped | 29 errors, plus 22 the project excludes: 51 pairs |
| What the designer overlapped | the power stage (Q1 to Q6 with C21 to C23, R9 to R17), parts under the header AUX2H1 (C10, C11, C29, C30, R3, R4, R27 to R31, U4), AUX1 with AUX2 and TEMP1 |
| Parts turned off the 90° grid (boxes larger than the courtyard) | 10 (among them U3 at -45°, U5 at -135°) |
| Best of 8 seeds, 60 s | 16 parts still breaking a rule: Q1, Q2, Q3, Q4, Q6, R9, R11, R13, R15, C16, C23, AUX2, VP1, SWD1, U3, U5 (search 4.0 s) |
| Best of 16 seeds, 300 s | the same 16 |
| Fixed parts already breaking a rule (left as they are) | 8: TP1, CAN_DBG1, J1, X1, X2, H2, AUX1, AUX2H1 |

The parts left breaking a rule are the ones the designer packed among the fixed parts or each other. The
search ends long before its time limit (its moves per seed are fixed), so a longer limit changes nothing; more
seeds leave moteus-r5 at 16.

## How many boards are legal by our rule as their engineers shipped them
A job with every part fixed lists every part that breaks a rule on the board as shipped. "Fixed by the engine"
are parts the default job would not move anyway (connectors, mounting holes, test points, parts with no pads); the
search tolerates those. "Movable" ones it must fix.

| Board | Parts | Breaking a rule as shipped | of them fixed by the engine | movable | KiCad's courtyard findings as shipped (the project's own settings; "rule on": a copy with the rule set to error) |
|---|---|---|---|---|---|
| sol-mainboard | 59 | 0 | 0 | 0 | not run |
| tigard | 92 | 8 | 8 | 0 | 2 |
| castor-pollux-mainboard | 235 | 16 | 16 | 0 | 0 |
| RoyalBlue54L-Feather (corpus) | 71 | 19 | 19 | 0 | 11 |
| pic_programmer (corpus) | 63 | 9 | 8 | 1 | 0 |
| kit-dev-coldfire | 160 | 6 | 4 | 2 | 0 |
| ecc83 (corpus) | 15 | 3 | 1 | 2 | 0 |
| CM5_MINIMA_3 (corpus) | 112 | 26 | 18 | 8 | 1 |
| esp32-c3-devkit-lipo | 61 | 20 | 8 | 12 | 0 |
| multichannel | 114 | 16 | 0 | 16 (out of their placement areas, not overlaps) | 0 |
| One-Air-Max | 210 | 24 | 8 | 16 | 0 |
| Jetson (corpus) | 1,125 | 69 | 35 | 34 | not run |
| vme-wren (corpus) | 1,508 | 64 | 21 | 43 | not run |
| pico-ice | 101 | 56 | 12 | 44 | 0; rule on: 55 (its project ignores the rule) |
| moteus-r5 | 142 | 76 | 6 | 70 | 29, plus 22 its project excludes |
| esp32-poe | 143 | 84 | 12 | 72 | 0 |
| tinytapeout-demo (corpus) | 309 | 119 | 24 | 95 | 8 |

**Only 1 of the 17 boards (sol-mainboard) breaks none of our rules as shipped; 4 have no movable part breaking one;
13 have movable parts that do.** Three reasons, in the table's numbers:
- **The designer overlapped courtyards on purpose** (KiCad's own check, rule on, finds the pairs):
  pico-ice 55, moteus-r5 51, RoyalBlue 11, tinytapeout 8.
- **Our boxes are bigger than the courtyards:** parts turned off the 90° grid (moteus-r5 10), and
  courtyards that are not rectangles (B54). moteus-r5: our 96 pairs against KiCad's 51.
- **Our estimated courtyards for parts that have none** (the pads' and body's box plus 0.25 mm): esp32-poe's parts
  have almost no courtyards; KiCad finds 0 overlaps, our estimate 75 pairs. One-Air-Max (203 of 210 parts without
  a courtyard) 14 pairs.
- multichannel's 16 are parts outside their placement areas (the board's rule areas for its channels), as shipped.

The boards that still place (esp32-poe, pico-ice, One-Air-Max) have the room to spread these parts apart; the
placement is then legal by our rule but looser than the designer's.

## What a user sees today (the MCP adapter, exact)
```
Error executing tool place_parts: PLACEMENT_NOT_LEGAL: not placed (PLACEMENT_NOT_LEGAL): wire 1304.8 -> 1308.3 mm, 0 of 8 seeds legal
nothing changed: PLACEMENT_NOT_LEGAL: no seed of 8 placed every part legally; the best leaves 16 breaking a rule (overlap, off the board, out of its area, in a keepout or off its edge) (hint: give the job more moves or seeds, fewer rules, or more room; nothing was changed)
breaking a rule: Q1, R13, R11, R15, C16, AUX2, Q6, VP1, Q4, R9, Q3, Q2, SWD1, C23, U5, U3
fixed parts already breaking a rule: TP1, CAN_DBG1, J1, X2, H2, AUX1, X1, AUX2H1
search 4.0 s of the 60 s limit
```
(This is moteus-r5.) The board is unchanged (revision 0 after). The answer names
the parts but not the rule each breaks, and its hint sends the AI the wrong way: more moves, seeds or time do not
help (16 seeds and 300 s gave the same), and it does not say that the board as given already breaks the rule.
A better answer (proposed; the adapter is another helper's):
```
not placed: no placement keeps every courtyard apart on this board, and the board as you gave it doesn't either:
70 of the parts the job moves break that rule as shipped (the designer packed them; this board's project excludes
22 of KiCad's courtyard findings). Still overlapping after 8 seeds: Q1, Q2, Q3, Q4, Q6, R9, R11, R13, R15, C16, C23,
AUX2, VP1, SWD1, U3, U5. More seeds or time will not help. Nothing changed.
Next: keep the designer's placement (route_board works on it), place a part of the board (place_parts with
movable: [...] naming parts that have room), or tell the user this board is too dense for an automatic placement.
```
That needs the engine to say, per part, which rule it breaks and against which part, and whether the board as
shipped already broke it (B618).

## The small cases
- `tests/boards/courtyard-on-purpose/` (README there): an 0402 capacitor under a two-pin header, on a board with no
  room elsewhere. The default job answers PLACEMENT_NOT_LEGAL naming C1 (run on the machine);
  `tests/integration/kicad/CourtyardOnPurposeTest.cpp` pins the board's facts (our 1 overlapping pair, and KiCad's
  own check finding the same pair), under a 120 s deadline.
- `tests/unit/model/ScoreBoxesTest.cpp`: a 3 x 1 mm courtyard turned 45° "overlaps" a 1 x 1 mm courtyard that its
  true shape does not reach. A pure unit test of the model (no KiCad, no loop that can wait).

## The proof
Throwaway branch `check/b602` (`af8731b`: main `1567082` plus only these test files), on the build machine: build
clean, the two new tests pass (0.28 s and 0.00 s), `scripts/test.sh` 1003 of 1003, `scripts/lint.sh` clean. No engine
code changed.

## Options (nothing changed in the engine)
Every option below changes the placement's legality, so it joins the placement question with the user (B615).
- **(a) Better answers, no rule change** (B618): the engine reports, for each part still breaking a rule, the rule
  and the other part, and whether the board as shipped broke it already; the adapter's answer as above. Changes no
  placement. About a day (engine and adapter).
- **(b) Honour the designer's own courtyard settings:** a project that sets `courtyards_overlap` to "ignore" turns
  the overlap term off for that board, and a pair the project excludes is allowed. Changes only pico-ice and
  moteus-r5 among these boards; none of the count sheet's nine rows (multichannel's and One-Air-Max's projects keep
  the rule, with no exclusions). About a day.
- **(c) Keep the designer's overlaps:** a pair whose courtyards overlap as shipped may keep overlapping where both
  parts stay put or move together. Harder to state and to search; two to three days.
- **(d) Exact courtyard shapes for turned and odd parts** (B54): no box larger than the courtyard. Moves placements
  wherever a part is off the grid or its courtyard is not a rectangle (multichannel and One-Air-Max have no part off
  the grid; their round or L-shaped courtyards would change). Several days, and a speed cost in the search.
- **(e) A smaller estimate for parts with no courtyard** (the pads' copper and body without the 0.25 mm): moves
  One-Air-Max's placements (203 of its 210 parts have no courtyard). Half a day, then a tuning round.
