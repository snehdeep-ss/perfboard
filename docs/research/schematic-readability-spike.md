# Readability spike, step S1: R1 to R4 on engineers' sheets (M8b2-T1)

Throwaway measuring run for the plan `docs/plan/milestones/M8b2-readable-drawing.md` (task T1, step S1). It gives
numbers and no verdict. S4 is the lead's (its counts are in "D5" below). S2 and S3 are at the end of this note
("S2: our plain drawing", "S3: the text bound").

## What was measured, with what
- **Script:** `docs/research/schematic-readability-spike/readability.py` (grown from the layout spike's
  `metrics.py`). Results: `docs/research/schematic-readability-spike/results.json`. Branch `spike/m8b2-measure`,
  made from `m8b-schematic` at `9244ff6` (the lead's final decision lines). Never merged.
- **Machine:** the laptop (WSL2, Python 3), not the build machine. A built `kicad-cli` of our KiCad pin
  (`137344c0`) was already in the main tree: `build/Release/kicad/kicad-cli`, version 10.99.0, built Nov 6 (the pin's
  commit is from Nov 5), run with `KICAD_RUN_FROM_BUILD_DIR=1` and an empty config folder, on copies of the demos.
  It is the main tree's build of 2026-11-06, not a fresh build of the pin. The coordinator accepted it for these
  small netlist jobs. No cloud hour was used. The binary's exact commit is not proven, only its date and version.
- **Files:** the demos of the submodule, read only, copied to `build/m8b2-spike/work/` (not committed). Only
  `.kicad_sch`, `.kicad_pro` and `sym-lib-table` were copied: no `fp-lib-table`, so no pin is dropped by a
  footprint pad map (M8b-1's rule L2).
- **Nets and pin types** come from `kicad-cli sch export netlist --format kicadsexpr` of each project's root
  schematic. Nothing about connectivity is guessed. Wires, junctions, labels, symbol placements and the symbols'
  pins come from the sheet's own text. Pin positions use KiCad's own transform (`SCH_SYMBOL::SetOrientation`, the
  parser's `T_at`).

## Choices where the plan left room (all fixed before the numbers were read; 9 and 10 are the first form of the group rule)
1. A sheet is one `.kicad_sch` page. A sheet used many times (`channel_strip`: 4 times, `ampli_ht`: 2) is measured
   at its first instance (lowest sheet path).
2. A part is a placed symbol that is not a power symbol (a library symbol with `(power)`, or a reference starting
   `#`) and is in KiCad's netlist. Other units of a multi-unit part are found by their shared Reference text (the
   netlist names one symbol uuid per part). Two symbols are not in the netlist because they are `on_board no`
   (cm5 `IO`: R601, SW601; `PCIe-M2`: TP701, M705): left out and counted in `results.json`.
3. Pin count of a part: its unique pin numbers in the netlist (the whole design). Anchor: 5 or more pins, or `J`/`P`
   and digits. A connector is an anchor only (never also a small part). Small part: at most 4 pins and not an anchor.
4. Power net: a `power_in` or `power_out` pin, or the name on part 1's list (`PowerNets.cpp`: the 11 names, and
   `+3V3` style names), on the net name without its `/sheet/` path.
5. R2 counts proper crossings (inner point of both wires, diagonal wires included) with no junction at the point.
6. Wire length is `|dx|+|dy|` per segment (as the layout spike). Diagonal wires: only `recovery_usb`, 4.
7. Wired piece: wires joined by shared ends and by junctions. A pin joins at a wire end, or at a junction. Its pins
   are part pins only (power symbols, labels and sheet pins are not pins), at their connection points. The piece's
   whole wire length counts, stubs to labels included. The box is over the pins' connection points.
8. A piece whose pins all sit on one point (pins touching, plus a stub to a label) has a box of 0. It is counted as
   the definition says. `R3 without zero-box pieces` is shown beside it. The layout spike's generated sheet has only
   such pieces, so its R3 is undefined.
9. R4: a part's box is the box round both ends of all pins of the placed unit (and unit 0), rounded out to the
   1.27 mm grid (part 1's `BoxOf`). The gap is x gap plus y gap. Nearest anchor ties go to the lower reference.
   The part counts as in its group when the group's anchor is the nearest and the gap is at most 25.4 mm.
10. Group rule (throwaway copy of the plan's four points). Rule 1 ties: more pins on the shared nets, then the lower
    reference. Rule 2: a ground net is a name containing `GND`, or `VSS`, `EARTH`, `0V`; the power net is the
    first (by name) non-ground power net of the part; ties as in rule 1 (more pins on that net, then the lower
    reference). Rule 3 looks one level only: the first small part, in reference order, that has a group by 1 or 2.
11. Quartiles: inclusive method (linear steps between values). Median and quartiles are over the 20 sheets of the
    table. The generated sheet is an extra point and is not in D2 or D3.

## Checks of the script itself
- **Pin math:** 1,731 connected, non-power-pin pins on the 20 sheets: every one has a wire, label, junction, other pin,
  no-connect or sheet pin at the computed point (0 without). Hidden power pins are skipped (they connect by name).
- **Geometry equals KiCad's nets:** wired pieces with pins of more than one net: 0 of all pieces.
- **Same bytes:** two full runs gave the same `results.json` (compared with `cmp`).
- **Hand count:** see below.
- **A first full run** (before the checks above) had a matching bug: other units of multi-unit parts were not found,
  and rule 2's tie used `power_in` twice instead of "more pins on that net". Both were fixed. The first run's
  medians were R1 1.043, R2 0.162, R3 1.257, R4 45.19; the fixed script gives R3 1.198, R4 50.0 (R1, R2 equal).
  No definition was changed.

## D1: the reference set
*(Added at T3, 2026-11-22: one of the 20 files, `level_shifter_x8`, is in its project's folder but no page of the
project uses it; this script measured the file by itself. The bar was set with it and stays; exit check 1's second
half leaves it out. Without it the medians would be R1 1.087, R2 0.167, R3 1.239, R4 61.9 %, R5 64.2 %: the plan's
"M8b2-T3: the lead's calls".)*

**20 sheets from 11 projects measured with no script error. Sheets left out: none.** Projects: royalblue54L_feather (3), jetson-agx-thor-baseboard (3), tiny_tapeout (1), openair-max
(2), ecc83 (1), multichannel (2), complex_hierarchy (2), sonde xilinx (1), interf_u (1),
kit-dev-coldfire-xilinx_5213 (1), cm5_minima (3).

## The numbers, every sheet
R1 labels per signal net, R2 crossings per signal net, R3 wire detour, R4 parts in their group in percent. `-` is
undefined (no wired piece with a box).

| Project | Sheet | Parts | R1 | R2 | R3 | R4 (%) |
|---|---|---|---|---|---|---|
| royalblue54L_feather | nRF54L15 | 20 | 1.857 | 0.000 | 1.051 | 68.8 |
| royalblue54L_feather | nPM1300 | 13 | 1.583 | 0.000 | 1.000 | 100.0 |
| royalblue54L_feather | Debugger | 29 | 1.348 | 0.174 | 1.109 | 61.9 |
| jetson-agx-thor-baseboard | recovery_usb | 49 | 1.087 | 0.913 | 1.113 | 38.5 |
| jetson-agx-thor-baseboard | sfp | 35 | 0.917 | 0.458 | 1.290 | 28.6 |
| jetson-agx-thor-baseboard | level_shifter_x8 | 6 | 1.000 | 0.000 | 1.094 | 50.0 |
| tiny_tapeout | rp2040 | 25 | 1.545 | 0.136 | 1.643 | 38.1 |
| openair-max | Battery-Holder | 37 | 1.231 | 0.192 | 1.239 | 37.5 |
| openair-max | Solar-Module | 55 | 1.333 | 0.074 | 1.283 | 40.4 |
| ecc83 | ecc83-pp | 15 | 0.000 | 0.125 | 1.062 | 50.0 |
| multichannel | channel_strip | 26 | 0.050 | 0.200 | 1.311 | 56.5 |
| multichannel | multichannel_mixer | 10 | 0.000 | 0.400 | 1.992 | 85.7 |
| complex_hierarchy | complex_hierarchy | 10 | 0.250 | 0.000 | 1.274 | 100.0 |
| complex_hierarchy | ampli_ht | 29 | 0.182 | 0.045 | 1.139 | 62.5 |
| sonde xilinx | sonde xilinx | 25 | 0.583 | 1.042 | 1.156 | 40.0 |
| interf_u | interf_u | 24 | 1.889 | 0.361 | 1.112 | 7.1 |
| kit-dev-coldfire-xilinx_5213 | xilinx | 21 | 1.966 | 0.017 | 1.114 | 5.9 |
| cm5_minima | IO | 17 | 0.895 | 0.158 | 1.288 | 88.9 |
| cm5_minima | PCIe-M2 | 20 | 1.000 | 0.286 | 1.417 | 40.0 |
| cm5_minima | CM5_MINIMA_3 | 20 | 1.167 | 0.167 | 1.789 | 100.0 |
| (layout spike) | generated-recovery-usb | 49 | 3.395 | 0.000 | - | 28.2 |

Counts they are made of:

| Sheet | Signal nets | Labels (local / global / hier) | Crossings | Wire (m) | Wired pieces | Wire in pieces (mm) | HPWL sum (mm) | Anchors | Small | With group | In group | No group |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| nRF54L15 | 35 | 65 (58 / 0 / 7) | 0 | 0.38 | 18 | 313.7 | 298.4 | 3 | 17 | 16 | 11 | 1 |
| nPM1300 | 12 | 19 (15 / 0 / 4) | 0 | 0.33 | 15 | 283.2 | 283.2 | 1 | 12 | 9 | 9 | 3 |
| Debugger | 23 | 31 (28 / 0 / 3) | 4 | 0.72 | 23 | 607.1 | 547.4 | 5 | 24 | 21 | 13 | 3 |
| recovery_usb | 46 | 50 (43 / 0 / 7) | 42 | 2.57 | 51 | 2360.9 | 2120.9 | 6 | 43 | 39 | 15 | 4 |
| sfp | 24 | 22 (17 / 0 / 5) | 11 | 0.91 | 23 | 734.1 | 569.0 | 3 | 32 | 28 | 8 | 4 |
| level_shifter_x8 | 16 | 16 (0 / 0 / 16) | 0 | 0.12 | 4 | 88.9 | 81.3 | 2 | 4 | 4 | 2 | 0 |
| rp2040 | 44 | 68 (29 / 0 / 39) | 6 | 0.73 | 17 | 438.1 | 266.7 | 4 | 21 | 21 | 8 | 0 |
| Battery-Holder | 26 | 32 (30 / 0 / 2) | 5 | 1.04 | 19 | 769.6 | 621.0 | 5 | 32 | 32 | 12 | 0 |
| Solar-Module | 27 | 36 (30 / 0 / 6) | 2 | 1.01 | 30 | 795.0 | 619.8 | 2 | 53 | 52 | 21 | 1 |
| ecc83-pp | 8 | 0 (0 / 0 / 0) | 1 | 0.30 | 8 | 284.5 | 268.0 | 9 | 6 | 6 | 3 | 0 |
| channel_strip | 20 | 1 (0 / 0 / 1) | 4 | 0.60 | 20 | 577.9 | 440.7 | 2 | 24 | 23 | 13 | 1 |
| multichannel_mixer | 5 | 0 (0 / 0 / 0) | 2 | 0.35 | 7 | 298.4 | 149.9 | 3 | 7 | 7 | 6 | 0 |
| complex_hierarchy | 4 | 1 (1 / 0 / 0) | 0 | 0.17 | 7 | 135.9 | 106.7 | 3 | 7 | 4 | 4 | 3 |
| ampli_ht | 22 | 4 (4 / 0 / 0) | 1 | 0.67 | 21 | 626.1 | 549.9 | 3 | 26 | 16 | 10 | 10 |
| sonde xilinx | 24 | 14 (14 / 0 / 0) | 25 | 1.69 | 26 | 1661.2 | 1436.4 | 5 | 20 | 20 | 8 | 0 |
| interf_u | 108 | 204 (204 / 0 / 0) | 39 | 3.43 | 28 | 1239.5 | 1115.1 | 10 | 14 | 14 | 1 | 0 |
| xilinx | 59 | 116 (105 / 0 / 11) | 1 | 1.86 | 12 | 346.7 | 311.1 | 4 | 17 | 17 | 1 | 0 |
| IO | 19 | 17 (2 / 0 / 15) | 3 | 0.53 | 11 | 255.3 | 198.1 | 6 | 11 | 9 | 8 | 2 |
| PCIe-M2 | 14 | 14 (13 / 0 / 1) | 4 | 0.76 | 11 | 522.0 | 368.3 | 2 | 18 | 15 | 6 | 3 |
| CM5_MINIMA_3 | 6 | 7 (7 / 0 / 0) | 1 | 1.24 | 7 | 259.1 | 144.8 | 2 | 18 | 1 | 1 | 17 |
| generated-recovery-usb | 38 | 129 (129 / 0 / 0) | 0 | 0.44 | 18 | 104.1 | 0.0 | 6 | 43 | 39 | 11 | 4 |

Shown, never judged:

| Sheet | Junctions | Bends per wired piece | Power symbols per power pin | Wired share | Area (mm) | Parts with no group | R3 without zero-box pieces |
|---|---|---|---|---|---|---|---|
| nRF54L15 | 13 | 0.39 | 0.45 | 0.43 | 196.8 x 100.3 | 1 | 1.051 |
| nPM1300 | 16 | 0.40 | 0.42 | 0.59 | 167.6 x 115.6 | 3 | 1.000 |
| Debugger | 28 | 0.61 | 0.27 | 0.64 | 194.3 x 128.3 | 3 | 1.109 |
| recovery_usb | 39 | 0.65 | 0.50 | 0.91 | 260.4 x 130.8 | 4 | 1.101 |
| sfp | 23 | 0.43 | 0.53 | 0.84 | 194.3 x 71.1 | 4 | 1.217 |
| level_shifter_x8 | 6 | 0.00 | 0.67 | 0.00 | 57.1 x 54.6 | 0 | 1.094 |
| rp2040 | 21 | 0.35 | 0.39 | 0.30 | 135.9 x 167.6 | 0 | 1.595 |
| Battery-Holder | 24 | 0.89 | 12.00 | 0.67 | 242.6 x 118.1 | 0 | 1.239 |
| Solar-Module | 38 | 0.73 | 3.36 | 0.63 | 240.0 x 116.8 | 1 | 1.283 |
| ecc83-pp | 8 | 0.62 | 1.00 | 1.00 | 160.0 x 135.9 | 0 | 1.062 |
| channel_strip | 16 | 1.10 | 1.29 | 0.95 | 191.8 x 77.5 | 1 | 1.311 |
| multichannel_mixer | 10 | 1.14 | 1.17 | 0.93 | 128.3 x 113.0 | 0 | 1.992 |
| complex_hierarchy | 7 | 1.00 | 0.88 | 1.00 | 193.0 x 116.8 | 3 | 1.274 |
| ampli_ht | 13 | 0.71 | 1.45 | 0.95 | 233.7 x 121.9 | 10 | 1.139 |
| sonde xilinx | 27 | 1.27 | 0.50 | 0.97 | 238.8 x 161.3 | 0 | 1.156 |
| interf_u | 39 | 1.04 | 0.40 | 0.23 | 360.7 x 238.8 | 0 | 1.112 |
| xilinx | 23 | 0.25 | 0.21 | 0.17 | 242.6 x 176.5 | 0 | 1.114 |
| IO | 12 | 0.82 | 0.79 | 0.53 | 161.3 x 110.5 | 2 | 1.288 |
| PCIe-M2 | 40 | 0.55 | 0.35 | 0.52 | 223.5 x 156.2 | 3 | 1.417 |
| CM5_MINIMA_3 | 18 | 0.57 | 0.54 | 0.60 | 207.6 x 166.4 | 17 | 1.789 |
| generated-recovery-usb | 0 | 1.67 | 0.79 | 0.22 | 284.5 x 227.3 | 4 | - |

## D2: the engineers' numbers (20 sheets) and D3's bar
| Metric | n | Q1 | Median | Q3 | Min | Max | Bar (D3) |
|---|---|---|---|---|---|---|---|
| R1 | 20 | 0.500 | 1.043 | 1.397 | 0.000 | 1.966 | 1.304 |
| R2 | 20 | 0.038 | 0.162 | 0.305 | 0.000 | 1.042 | 0.253 |
| R3 | 20 | 1.111 | 1.198 | 1.295 | 1.000 | 1.992 | 1.497 |
| R4 | 20 | 38.370 | 50.000 | 72.991 | 5.882 | 100.000 | 40.000 |

D3's bar by the plan's formula, from these medians: **R1 at most 1.304; R2 at most 0.253; R3 at most 1.497; R4 at
least 40.0 percent.**

## The layout spike's generated sheet (an extra point, not in D2)
`generated-recovery-usb.kicad_sch`: R1 3.395 (129 labels, 38 signal nets), R2 0.000 (0 crossings), R3 undefined
(18 wired pieces, all with a box of 0), R4 28.2 percent. Wire 0.44 m, 175 wires, 0 junctions, 46 power symbols.

## Hand count against the script
Done with `grep`, `awk` and `sed` on the file's text and the netlist's text, not with the script's code.
- **Smallest sheet, `level_shifter_x8` (6 parts):** labels `grep -cP '^\t\((label|global_label|hierarchical_label) '`
  gives 16 (all hierarchical). Signal nets: an `awk` listing of the netlist's nets that have a pin on C1, C2, C9, C10,
  U1, U80 gives 3 power nets, 4 one-pin nets (unconnected) and 16 signal nets (8 I2C pairs). Wires 42; `awk`
  tests of every horizontal wire against every vertical wire: 0 crossings. R1 = 16/16 = 1.0, R2 = 0. The script
  gives 16 labels, 16 signal nets, 0 crossings, 42 wires.
- **`multichannel_mixer` (10 parts), because its R2 is not 0:** labels 0; signal nets 5 (`/CH1/OUT`,
  `Net-(C4-Pad2)`, `Net-(IC1A-OUT)`, `Net-(IC1B-IN+)`, `vbias`); `awk` finds 47 wires and 2 crossings, at
  (115.57, 119.38) and (154.94, 62.23); the wire pairs are listed, each crossing is at an inner point of both
  wires, and `grep` finds no junction at either point. R1 = 0, R2 = 2/5 = 0.4. The script gives the same.
- I could not look at a picture (no PDF renderer on the laptop), so the crossings are checked from wire
  coordinates, not by eye.

## Agreement with the layout spike's old numbers
`recovery_usb`: wires 190 (same), labels 50 (same), junctions 39 (same), power symbols 29 (same), parts 49 (same),
wire length 2.57 m (same: 2.573 m). Crossings: **42 here against 40 there**. The old script counted only horizontal
against vertical; the sheet has two crossed diagonal wire pairs (the differential pairs' X), 2 crossings more; with
orthogonal wires only my code also gives 40. Nets: 46 signal nets here against 42 "nets with two or more pins"
there: the old count was of the cut-out sheet's own nets, power nets included. Mine counts non-power nets with a pin
on the sheet that have 2 or more pins in the whole design. The generated sheet: wires 175, labels 129, power
symbols 46, wire 0.44 m, 0 crossings, 0 junctions: all the same as the old note. The old "area" (320 x 246 mm) is
the page; mine is the extent of the drawn items.

## For the lead's blind marking (S4, D5)
In `build/m8b2-spike/s4/` (not committed): `recovery_usb.pdf` and `nRF54L15.pdf` (one page each, from the root's
page 7 and page 4 with `--pages`; the sheet files alone will not load as a root), `<sheet>-parts.md` (anchors and
small parts with value and the net on each pin), `<sheet>-rule-answer.json` (the rule's answer; not shown here or
in the report).

## Observations (not verdicts)
- Rule 2 depends on pin typing: on `Debugger` the MCU's VDD pins are `unspecified`, so the anchor with the most
  `power_in` pins on the rail is a connector or a level shifter.
- On `openair-max` (Battery-Holder, Solar-Module) the nets drawn with `GND` symbols (`PGND`, `BAT-`) have no power
  pin and their names are not on the list, so the plan's rule counts them as signal nets. Six sheets have 1 such
  signal net named like a power symbol (`signal_nets_named_like_a_power_symbol` in `results.json`).
- Several old sheets (`interf_u`, `xilinx`) have R4 near 6 percent: the rule and the 25.4 mm range do not fit
  chips drawn very large; S4 judges the rule.

## Second pass: the group rule, second form (plan `4f9db71`)
Decision line D5 missed: the lead's blind marks agreed with the first form on 44 of 60 small parts (73 percent,
against 80). The lead rewrote the rule (plan, "The group rule, second form"). The script now runs both forms
(`R4` is the first form's and has not changed; `R4_v2` and the `_v2` counts are the second form's). The first
form's numbers stay in the tables above.

### R1 to R3 did not move
All keys of all 21 sheets in `results.json` that existed before (R1, R2, R3, every count, the shown numbers, the
first form's R4 and D2 and D3) were compared with the file of the first pass: **0 differences**. The only change
to `results.json` is the added `_v2` keys.

### R4 by both forms
| Sheet | Small parts | R4 first form (%) | With group / in group / no group | R4 second form (%) | With group / in group / no group |
|---|---|---|---|---|---|
| nRF54L15 | 17 | 68.8 | 16 / 11 / 1 | 62.5 | 16 / 10 / 1 |
| nPM1300 | 12 | 100.0 | 9 / 9 / 3 | 83.3 | 12 / 10 / 0 |
| Debugger | 24 | 61.9 | 21 / 13 / 3 | 75.0 | 24 / 18 / 0 |
| recovery_usb | 43 | 38.5 | 39 / 15 / 4 | 44.2 | 43 / 19 / 0 |
| sfp | 32 | 28.6 | 28 / 8 / 4 | 25.0 | 32 / 8 / 0 |
| level_shifter_x8 | 4 | 50.0 | 4 / 2 / 0 | 100.0 | 4 / 4 / 0 |
| rp2040 | 21 | 38.1 | 21 / 8 / 0 | 38.1 | 21 / 8 / 0 |
| Battery-Holder | 32 | 37.5 | 32 / 12 / 0 | 34.4 | 32 / 11 / 0 |
| Solar-Module | 53 | 40.4 | 52 / 21 / 1 | 37.7 | 53 / 20 / 0 |
| ecc83-pp | 6 | 50.0 | 6 / 3 / 0 | 83.3 | 6 / 5 / 0 |
| channel_strip | 24 | 56.5 | 23 / 13 / 1 | 56.5 | 23 / 13 / 1 |
| multichannel_mixer | 7 | 85.7 | 7 / 6 / 0 | 85.7 | 7 / 6 / 0 |
| complex_hierarchy | 7 | 100.0 | 4 / 4 / 3 | 100.0 | 6 / 6 / 1 |
| ampli_ht | 26 | 62.5 | 16 / 10 / 10 | 62.5 | 16 / 10 / 10 |
| sonde xilinx | 20 | 40.0 | 20 / 8 / 0 | 60.0 | 20 / 12 / 0 |
| interf_u | 14 | 7.1 | 14 / 1 / 0 | 7.1 | 14 / 1 / 0 |
| xilinx | 17 | 5.9 | 17 / 1 / 0 | 11.8 | 17 / 2 / 0 |
| IO | 11 | 88.9 | 9 / 8 / 2 | 54.5 | 11 / 6 / 0 |
| PCIe-M2 | 18 | 40.0 | 15 / 6 / 3 | 43.8 | 16 / 7 / 2 |
| CM5_MINIMA_3 | 18 | 100.0 | 1 / 1 / 17 | 16.7 | 6 / 1 / 12 |
| generated-recovery-usb | 43 | 28.2 | 39 / 11 / 4 | 30.2 | 43 / 13 / 0 |

### D2 and D3 again for R4
| R4 | n | Q1 | Median | Q3 | Min | Max | Bar |
|---|---|---|---|---|---|---|---|
| first form | 20 | 38.37 | 50.00 | 72.99 | 5.88 | 100.00 | 40.00 |
| second form | 20 | 36.90 | 55.53 | 77.08 | 7.14 | 100.00 | 45.53 |

R1 to R3 are as above (medians 1.043, 0.162, 1.198; bars 1.304, 0.253, 1.497). With the second form the **R4 bar
is 45.53 percent** (the median 55.53 minus 10 points), against 40.0 with the first form. The second form's R4
needs a rail part only to be nearest to one of its set, so more parts have a group (no group: 0 on most sheets).

### Calls I had to make in the second form (the plan's words left room)
1. **Order of rules.** Rule 2 is tried before rule 3, as in the first form: a part with a rail pin and signal nets
   only to small parts gets a set by rule 2, not a group from its mate.
2. **Ground net:** the same name test as before (the name, without its sheet path, contains `GND`, or is `VSS`,
   `EARTH` or `0V`). The set is made from the part's other power nets; ground pins make no set. A part with a
   ground pin only is not a rail part.
3. **Power net:** the plan's rule (a `power_in` or `power_out` pin on it, or a name on part 1's list). The pin
   types are used only to decide whether a net is a power net, never to pick an anchor.
4. **"A pin on that power net"** means a pin of a unit placed on this sheet. An anchor with its rail pin on
   another sheet is not in the set. Connectors are anchors, so they can be in a set.
5. **Rule 1's tie:** "more pins in all" is the number of unique pin numbers of the part in the netlist (the whole
   design); then the lower reference.
6. **Rule 3** passes on the mate's anchor or its set as it is. A part is "behind small parts" only if rules 1 and 2
   gave it nothing and it shares a signal net with a small part that has a group by 1 or 2 (one level only).
7. **R4 with a set:** the nearest anchor is found among all anchors on the sheet (gap as before, ties to the
   lower reference); the part counts as in its group when that nearest anchor is in the set and its gap is at most
   25.4 mm. A tie between a member and a non-member goes to the lower reference.
8. **An empty set** (no anchor has a pin on the rail) is no group, and rule 3 may then still apply.
9. **A set of one anchor** is scored like one anchor.

## Third pass: the group rule, third form (plan `45315e3`)
Rule 1 now gives a **set**: every anchor tied on the most shared signal nets, no tie-break. Rules 2 to 4 and "R4 with
a set" stand. The script now runs three forms (`R4`, `R4_v2`, `R4_v3` and the `_v2`, `_v3` counts); the first two
forms' numbers are unchanged.

### R1 to R3 did not move
Every key of the 21 sheets in `results.json` that existed after the second pass (R1 to R3, all counts, the shown
numbers, the first and second forms' R4 with their counts, D2 and D3) was compared with the second pass's file:
**0 differences.** Only the `_v3` keys and `d2_R4_third_form`, `d3_bar_R4_third_form` were added.

### R4 by the three forms
| Sheet | Small parts | R4 first form (%) | R4 second form (%) | R4 third form (%) | Third form: with group / in group / no group |
|---|---|---|---|---|---|
| nRF54L15 | 17 | 68.8 | 62.5 | 75.0 | 16 / 12 / 1 |
| nPM1300 | 12 | 100.0 | 83.3 | 83.3 | 12 / 10 / 0 |
| Debugger | 24 | 61.9 | 75.0 | 87.5 | 24 / 21 / 0 |
| recovery_usb | 43 | 38.5 | 44.2 | 46.5 | 43 / 20 / 0 |
| sfp | 32 | 28.6 | 25.0 | 25.0 | 32 / 8 / 0 |
| level_shifter_x8 | 4 | 50.0 | 100.0 | 100.0 | 4 / 4 / 0 |
| rp2040 | 21 | 38.1 | 38.1 | 61.9 | 21 / 13 / 0 |
| Battery-Holder | 32 | 37.5 | 34.4 | 40.6 | 32 / 13 / 0 |
| Solar-Module | 53 | 40.4 | 37.7 | 39.6 | 53 / 21 / 0 |
| ecc83-pp | 6 | 50.0 | 83.3 | 83.3 | 6 / 5 / 0 |
| channel_strip | 24 | 56.5 | 56.5 | 56.5 | 23 / 13 / 1 |
| multichannel_mixer | 7 | 85.7 | 85.7 | 100.0 | 7 / 7 / 0 |
| complex_hierarchy | 7 | 100.0 | 100.0 | 100.0 | 6 / 6 / 1 |
| ampli_ht | 26 | 62.5 | 62.5 | 62.5 | 16 / 10 / 10 |
| sonde xilinx | 20 | 40.0 | 60.0 | 80.0 | 20 / 16 / 0 |
| interf_u | 14 | 7.1 | 7.1 | 7.1 | 14 / 1 / 0 |
| xilinx | 17 | 5.9 | 11.8 | 11.8 | 17 / 2 / 0 |
| IO | 11 | 88.9 | 54.5 | 81.8 | 11 / 9 / 0 |
| PCIe-M2 | 18 | 40.0 | 43.8 | 43.8 | 16 / 7 / 2 |
| CM5_MINIMA_3 | 18 | 100.0 | 16.7 | 16.7 | 6 / 1 / 12 |
| generated-recovery-usb | 43 | 28.2 | 30.2 | 34.9 | 43 / 15 / 0 |

### D2 and D3 for R4, each form
| R4 | n | Q1 | Median | Q3 | Min | Max | Bar |
|---|---|---|---|---|---|---|---|
| first form | 20 | 38.37 | 50.00 | 72.99 | 5.88 | 100.00 | 40.00 |
| second form | 20 | 36.90 | 55.53 | 77.08 | 7.14 | 100.00 | 45.53 |
| third form | 20 | 40.37 | 62.20 | 83.33 | 7.14 | 100.00 | 52.20 |

With the third form the **R4 bar is 52.20 percent** (median 62.20 minus 10 points). R1 to R3 bars are as before
(1.304, 0.253, 1.497).

### The second form's calls 1 to 9: which change
- **Call 5 changes:** rule 1 has no tie-break. "More pins in all" is no longer used. Only anchors with the same
  number of shared signal nets as the best are tied, and all of them are in the set.
- **Call 6 widens:** rule 3 may now pass on a set that came from rule 1 as well as one from rule 2.
- **Call 9 widens:** a set of one anchor (rule 1 with no tie) is scored like one anchor, as before; sets from ties
  are scored as sets.
- Calls 1, 2, 3, 4, 7 and 8 stand as written.

## D5 (the group rule against the lead's blind marks)
Counts from the lead's files in `build/m8b2-spike/s4/` (not committed). No per-part answer is given here.

**First form** (`lead-marks.json`, `d5-compare.json`): **44 of 60 small parts agree (73 percent); `nRF54L15` 16 of
17; `recovery_usb` 28 of 43.** D5 wants 80 percent: **miss.** The 16 misses, counted by the rule that gave the
first form's answer: rule 2 (rail parts) 7 (1 on `nRF54L15`, 6 on `recovery_usb`); rule 1 (the tie-break) 4; no
group by the rule 4; rule 3 1. The plan names two kinds of miss: (a) parts on a supply rail, where rule 2 leaned
on `power_in` pin types; (b) rule 1's tie-break choosing a protection array before the chip.

**Second form** (`d5-compare-v2.json`): `nRF54L15` 15 of 17 (88 percent), `recovery_usb` 39 of 43 (91 percent),
the blind third sheet `rp2040` **16 of 21 (76 percent), under the 80 percent line.** In the plan's words, every
miss on `rp2040` and `nRF54L15` is one case: a part on a net between two anchors (the pull-ups on the lines
between the RP2040 and its flash; the tuning capacitors between the radio module and its antenna connector). The
netlist ties them, the engineer picks one by drawing the part there, and the tie-break "the bigger part" picked the
other. (The 4 misses on `recovery_usb`: the plan does not describe them.)

**The user's decision** (the plan: "The second form missed on the blind sheet, and the user decided"): of three
options (R4 means "drawn at one of the chips it is connected to", checked on a fourth blind sheet; or drop R4 from
the score; or stop part 2) the answer was **"Any connected chip (Recommended)"**. The third form follows: rule 1
gives the set of every tied anchor, no tie-break. If the fourth sheet (`Debugger`) fails the 80 percent line, R4
leaves the score (shown, never judged) and the user is told.

The third form against the lead's marks on four sheets (the lead, 2026-11-20; the marks are in
`build/m8b2-spike/s4/lead-marks.json`, the comparison in `d5-compare-v3.json`, both made on the laptop and not in
git): `nRF54L15` 17 of 17, `recovery_usb` 40 of 43 (93 %), `rp2040` 21 of 21, `Debugger` 24 of 24. `Debugger` was
marked blind after the third form was written, before its answer was opened. The three misses are R265, R338 and
R339 on `recovery_usb`: pull-ups of the power switch's enable circuit, which the netlist ties to the chip on the
3.3 V rail and the engineer drew at the switch. **D5 passes with the third form.** With sets an agreement is
easier to reach: R4 now says "drawn at a chip it is connected to", no more.

## The decision lines, read by the lead (2026-11-20)
| Line | Result | |
|---|---|---|
| D1, the reference set | 20 sheets from 11 projects measured with no script error (the line wants 10 from 5) | **pass** |
| D2, the engineers' numbers | medians R1 1.043, R2 0.162, R3 1.198, R4 62.2 % (third form); quartiles in the tables above | computed |
| D3, the bar (Q95 a) | R1 at most 1.304; R2 at most 0.253; R3 at most 1.497; R4 at least 52.2 % | set, before any readable layout of ours exists |
| D4, the gap (the stop line) | the plain drawing misses R1 and R4 on 3 of 3 review designs (R1 2.59, 2.76, 6.60; R4 12.0 %, 14.0 %, 28.6 %); its numbers were written down before they were compared | **pass** (no stop) |
| D5, the group rule | first form 73 % (miss); second form missed on the blind sheet (76 %); the user chose the third form's meaning; third form 93 to 100 % on four sheets, one blind after the change | **pass**, with the third form |
| D6, the three review designs | beacon-like, `recovery_usb` and `rp2040` go through our ops with no refusal; no swap | **pass** |
| D7, the time box | about 4 helper hours and 0.05 cloud hours for S1 to S3 (the box: 2 days and 3 cloud hours); the lead's marking is outside it | **pass** |

**So the spike does not say stop.** What it taught beyond its lines, for T2: (1) engineers use about one label
for each signal net (the median R1 is 1.04), so "few labels" in the plan's goal means "no more than engineers",
not "almost none"; (2) R2 is 0 and R3 has no value on every plain drawing (no wires), so the bar's R2 and R3 only
start to bite once T5 and T6a draw wires; (3) 7 of 21 designs were refused by part 1's engine, by code:
`HIDDEN_POWER_PIN` on 3 old designs, `BAD_REFDES_PREFIX` on references like `PWR_SW1`, `BAD_SYMBOL` on a part with
no pins, and `DRAWING_OVERLAP` on a part whose two supply pins face each other (U602 on `cm5 IO`): the last is a
case the readable layout must handle, the others are part 1's known limits; (4) the text bound for labels (S3):
a label of n characters is at most n x 1.6933 mm plus 0.540 (local), 3.716 (global) or 1.842 (hierarchical).

## Files for the lead's blind sheets
In `build/m8b2-spike/s4/` (not committed):
- Third sheet (second form): `rp2040.pdf` (one page, root page 2 of `tinytapeout-demo`), `rp2040-parts.md`,
  `rp2040-rule-answer-v2.json`, and the second form's answers for the first two sheets
  (`nRF54L15-rule-answer-v2.json`, `recovery_usb-rule-answer-v2.json`).
- **Fourth sheet (third form): `Debugger.pdf`** (one page, root page 2 of `RoyalBlue54L-Feather`),
  **`Debugger-parts.md`** (anchors; small parts with the net on each pin; nothing about groups) and
  **`Debugger-rule-answer-v3.json`**. The third form's answers for the other three sheets are
  `nRF54L15-rule-answer-v3.json`, `recovery_usb-rule-answer-v3.json` and `rp2040-rule-answer-v3.json`. In the v3
  files a group is always a list of anchors (empty for no group) with the rule that gave it.
The answers are not shown here.

## Not proven
- The `kicad-cli` binary is the laptop's, not a fresh build of the pin on the build machine.
- The group rule's agreement with an eye: S4.
- Sheets used several times are measured at one instance.
- Choices 1 to 11 are mine; the lead may read some differently (for example R3's zero-box pieces).

## Cloud time
0 hours. The build machine was not started (its status: TERMINATED). Helper working time for S1: about 2 hours.


## S2: our plain drawing

### How it was run
- **The designs.** The beacon-like design is part 1's own file, `tests/schematics/beacon-like/transactions.jsonl`
  (11 transactions, 2 sheets `radio` and `power`), unchanged. Every other design is one whole sheet of the
  reference table, written as transactions by `whole_sheet.py` (part 1's `scripts/beacon-like.py` grown to a whole
  sheet; it uses beacon-like's own functions for the netlist, the symbol texts and the net names). Its parts are
  the sheet's parts at its first instance (as S1 measures it), all onto one sheet of ours with the demo sheet's
  name. **One transaction per anchor with its small parts** (the group rule's third form, from S1's script; a set
  goes to its first anchor in reference order); small parts with no group come last, in one transaction. A pin
  whose net reaches other demo sheets keeps the net's name and stays on it alone (as beacon-like does), so a net
  that crosses sheets in the demo is a one-pin net in ours.
- **The engine:** part 1's plain method as it is (`perfboard-schematic run new ... --journal ... --save-copy ...`),
  built from the spike branch at `246861c` (the drawing code is `m8b-schematic` `b451270`'s; the branch adds only
  docs, scripts and the throwaway S3 program). KiCad `137344c0`.
- **Machine:** a 16-core cloud machine, the side line's checkout `~/perfboard-schematic`,
  marker `m8b-schematic`, kind `count`, one chain (`~/m8b2-s2s3-chain.sh`, kept outside the checkout). The build
  was **not from clean**: an incremental build of `perfboard-schematic`, `spike-text-boxes`, `kicad-cli` and the
  two kiface modules over the exit run's build: **22 s**. KiCad's netlists of the 11 projects were made there by
  the fresh `kicad-cli` of the pin (not the laptop's), with no footprint table; the transaction files made there
  are byte-equal to the ones the laptop made from S1's netlists (4 compared with `cmp`).
- **Each design:** `run` (each transaction is proved by part 1's proof in the worker, KiCad's netlist against the
  design, before it is kept); then, on copies of the saved project, the worker's `erc` and `kicad-cli sch export
  netlist`. **The proof on the saved copy:** kicad-cli's netlist against the design's `expected-netlist.txt` by
  part 1's compare (`compare_nets` of `scripts/sch-crosscheck.py`: nets as pin sets), and every named net's name.
- **Measured** by S1's `readability.py` (third form) on each saved sheet, with kicad-cli's netlist of the saved
  copy (`s2_measure.py`; numbers in `schematic-readability-spike/s2-results.json`). Each design took about 1 s in
  the worker.

### The numbers (written before any look at the bar)
"eng." is the engineer's number for the same sheet from S1 (R4 by the third form). For the beacon-like design the
engineer's sheet is the one it was cut from (`radio` from `nRF54L15`, `power` from `nPM1300`): a cut, not the same
sheet. `-` is undefined (R1, R2: no signal net; R3: no wired piece with a box).

| Design | Sheet (ours) | Went through? | R1 ours / eng. | R2 ours / eng. | R3 ours / eng. | R4 ours / eng. (%) | ERC of our plain drawing (worker's `erc`) |
|---|---|---|---|---|---|---|---|
| beacon-like | power | yes: 11 of 11 transactions accepted and proved; kicad-cli netlist of the saved copy equal (51 named nets, names equal) | 2.125 / 1.583 | 0.000 / 0.000 | - / 1.000 | 0.0 / 83.3 | 7 errors (pin_not_driven 2, pin_to_pin 3, power_pin_not_driven 2); 110 warnings (isolated_pin_label 20, lib_symbol_issues 90) |
| beacon-like | radio | yes: 11 of 11 transactions accepted and proved; kicad-cli netlist of the saved copy equal (51 named nets, names equal) | 2.789 / 1.857 | 0.000 / 0.000 | - / 1.051 | 23.1 / 75.0 | 7 errors (pin_not_driven 2, pin_to_pin 3, power_pin_not_driven 2); 110 warnings (isolated_pin_label 20, lib_symbol_issues 90) |
| nRF54L15 | nRF54L15 | yes: 4 of 4 transactions accepted and proved; kicad-cli netlist of the saved copy equal (37 named nets, names equal) | 2.900 / 1.857 | 0.000 / 0.000 | - / 1.051 | 25.0 / 75.0 | 1 errors (power_pin_not_driven 1); 56 warnings (isolated_pin_label 15, lib_symbol_issues 41) |
| nPM1300 | nPM1300 | yes: 1 of 1 transactions accepted and proved; kicad-cli netlist of the saved copy equal (19 named nets, names equal) | 3.400 / 1.583 | 0.000 / 0.000 | - / 1.000 | 0.0 / 83.3 | 7 errors (pin_not_driven 1, pin_to_pin 2, power_pin_not_driven 4); 58 warnings (isolated_pin_label 7, lib_symbol_issues 51) |
| Debugger | Debugger | yes: 5 of 5 transactions accepted and proved; kicad-cli netlist of the saved copy equal (28 named nets, names equal) | 3.111 / 1.348 | 0.000 / 0.174 | - / 1.109 | 20.8 / 87.5 | 2 errors (power_pin_not_driven 2); 104 warnings (isolated_pin_label 6, lib_symbol_issues 71, pin_to_pin 27) |
| recovery_usb | recovery_usb | yes: 6 of 6 transactions accepted and proved; kicad-cli netlist of the saved copy equal (50 named nets, names equal) | 2.763 / 1.087 | 0.000 / 0.913 | - / 1.113 | 14.0 / 46.5 | 2 errors (power_pin_not_driven 2); 105 warnings (isolated_pin_label 8, lib_symbol_issues 97) |
| sfp | sfp | yes: 3 of 3 transactions accepted and proved; kicad-cli netlist of the saved copy equal (27 named nets, names equal) | 3.600 / 0.917 | 0.000 / 0.458 | - / 1.290 | 9.4 / 25.0 | 1 errors (power_pin_not_driven 1); 76 warnings (isolated_pin_label 9, lib_symbol_issues 67) |
| level_shifter_x8 | level_shifter_x8 | yes: 2 of 2 transactions accepted and proved; kicad-cli netlist of the saved copy equal (19 named nets, names equal) | - / 1.000 | - / 0.000 | - / 1.094 | 25.0 / 100.0 | 3 errors (power_pin_not_driven 3); 40 warnings (isolated_pin_label 16, lib_symbol_issues 24) |
| rp2040 | rp2040 | yes: 4 of 4 transactions accepted and proved; kicad-cli netlist of the saved copy equal (47 named nets, names equal) | 6.600 / 1.545 | 0.000 / 0.136 | - / 1.643 | 28.6 / 61.9 | 1 errors (pin_not_driven 1); 106 warnings (isolated_pin_label 34, lib_symbol_issues 72) |
| Battery-Holder | - | refused: 1 of 5 transactions (codes `BAD_REFDES_PREFIX`, `UNKNOWN_REF`) | - | - | - | - | - |
| Solar-Module | - | refused: 2 of 2 transactions (codes `BAD_REFDES_PREFIX`, `UNKNOWN_REF`, `UNKNOWN_SHEET`) | - | - | - | - | - |
| ecc83-pp | ecc83-pp | yes: 9 of 9 transactions accepted and proved; kicad-cli netlist of the saved copy equal (9 named nets, names equal) | 2.750 / 0.000 | 0.000 / 0.125 | - / 1.062 | 0.0 / 83.3 | 0 errors (none); 25 warnings (lib_symbol_issues 25) |
| channel_strip | channel_strip | yes: 3 of 3 transactions accepted and proved; kicad-cli netlist of the saved copy equal (22 named nets, names equal) | 2.947 / 0.050 | 0.000 / 0.200 | - / 1.311 | 0.0 / 56.5 | 2 errors (pin_not_driven 1, power_pin_not_driven 1); 38 warnings (isolated_pin_label 1, lib_symbol_issues 37) |
| multichannel_mixer | multichannel_mixer | yes: 3 of 3 transactions accepted and proved; kicad-cli netlist of the saved copy equal (7 named nets, names equal) | 3.000 / 0.000 | 0.000 / 0.400 | - / 1.992 | 0.0 / 100.0 | 1 errors (pin_not_connected 1); 30 warnings (lib_symbol_issues 27, pin_to_pin 3) |
| complex_hierarchy | complex_hierarchy | yes: 4 of 4 transactions accepted and proved; kicad-cli netlist of the saved copy equal (8 named nets, names equal) | 2.000 / 0.250 | 0.000 / 0.000 | - / 1.274 | 16.7 / 100.0 | 1 errors (power_pin_not_driven 1); 27 warnings (lib_symbol_issues 27) |
| ampli_ht | ampli_ht | yes: 4 of 4 transactions accepted and proved; kicad-cli netlist of the saved copy equal (25 named nets, names equal) | 2.636 / 0.182 | 0.000 / 0.045 | - / 1.139 | 0.0 / 62.5 | 2 errors (power_pin_not_driven 2); 44 warnings (lib_symbol_issues 44) |
| sonde xilinx | - | refused: 2 of 5 transactions (codes `HIDDEN_POWER_PIN`, `UNKNOWN_REF`) | - | - | - | - | - |
| interf_u | - | refused: 2 of 10 transactions (codes `HIDDEN_POWER_PIN`, `UNKNOWN_REF`) | - | - | - | - | - |
| xilinx | - | refused: 1 of 4 transactions (codes `HIDDEN_POWER_PIN`, `UNKNOWN_REF`) | - | - | - | - | - |
| IO | - | refused: 1 of 6 transactions (codes `DRAWING_OVERLAP`) | - | - | - | - | - |
| PCIe-M2 | - | refused: 1 of 3 transactions (codes `BAD_SYMBOL`) | - | - | - | - | - |
| CM5_MINIMA_3 | CM5_MINIMA_3 | yes: 3 of 3 transactions accepted and proved; kicad-cli netlist of the saved copy equal (11 named nets, names equal) | 3.500 / 1.167 | 0.000 / 0.167 | - / 1.789 | 0.0 / 16.7 | 1 errors (power_pin_not_driven 1); 51 warnings (isolated_pin_label 4, lib_symbol_issues 47) |

**The three review designs, our plain drawing's four numbers** (the beacon-like design as one design: its two
sheets' counts added, 70 labels over 27 signal nets, 3 of 25 small parts in their group):

| Review design | R1 | R2 | R3 | R4 (%) |
|---|---|---|---|---|
| beacon-like (radio + power) | 2.593 | 0.000 | undefined | 12.0 |
| recovery_usb | 2.763 | 0.000 | undefined | 14.0 |
| rp2040 | 6.600 | 0.000 | undefined | 28.6 |

Counts they are made of:

| Sheet (ours) | Parts | Signal nets | Labels (on one-pin nets) | Crossings | Wires | Wired pieces (all zero-box) | Anchors | Small | With group / in group / no group | Not nearest / too far | Power symbols | PWR_FLAGs |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| beacon-like/power | 14 | 8 | 17 (4) | 0 | 58 | 0 | 2 | 12 | 12 / 0 / 0 | 11 / 1 | 41 | 2 |
| beacon-like/radio | 15 | 19 | 53 (16) | 0 | 71 | 2 | 2 | 13 | 13 / 3 / 0 | 10 / 0 | 18 | 0 |
| nRF54L15/nRF54L15 | 20 | 20 | 58 (15) | 0 | 78 | 2 | 3 | 17 | 16 / 4 / 1 | 10 / 2 | 20 | 1 |
| nPM1300/nPM1300 | 13 | 5 | 17 (7) | 0 | 55 | 0 | 1 | 12 | 12 / 0 / 0 | 0 / 12 | 38 | 0 |
| Debugger/Debugger | 29 | 18 | 56 (6) | 0 | 96 | 6 | 5 | 24 | 24 / 5 / 0 | 13 / 6 | 40 | 2 |
| recovery_usb/recovery_usb | 49 | 38 | 105 (8) | 0 | 152 | 18 | 6 | 43 | 43 / 6 / 0 | 29 / 8 | 47 | 1 |
| sfp/sfp | 35 | 15 | 54 (9) | 0 | 84 | 7 | 3 | 32 | 32 / 3 / 0 | 21 / 8 | 30 | 2 |
| level_shifter_x8/level_shifter_x8 | 6 | 0 | 16 (16) | 0 | 34 | 0 | 2 | 4 | 4 / 1 / 0 | 0 / 3 | 18 | 0 |
| rp2040/rp2040 | 25 | 10 | 66 (34) | 0 | 111 | 2 | 4 | 21 | 21 / 6 / 0 | 1 / 14 | 45 | 2 |
| ecc83-pp/ecc83-pp | 15 | 8 | 22 (0) | 0 | 29 | 0 | 9 | 6 | 6 / 0 / 0 | 5 / 1 | 7 | 1 |
| channel_strip/channel_strip | 26 | 19 | 56 (1) | 0 | 65 | 0 | 2 | 24 | 23 / 0 / 1 | 15 / 8 | 9 | 1 |
| multichannel_mixer/multichannel_mixer | 10 | 5 | 15 (0) | 0 | 29 | 0 | 3 | 7 | 7 / 0 / 0 | 6 / 1 | 14 | 2 |
| complex_hierarchy/complex_hierarchy | 10 | 4 | 8 (0) | 0 | 24 | 0 | 3 | 7 | 6 / 1 / 1 | 2 / 3 | 16 | 1 |
| ampli_ht/ampli_ht | 29 | 22 | 58 (0) | 0 | 71 | 0 | 3 | 26 | 16 / 0 / 10 | 5 / 11 | 13 | 1 |
| CM5_MINIMA_3/CM5_MINIMA_3 | 20 | 4 | 14 (4) | 0 | 39 | 2 | 2 | 18 | 6 / 0 / 12 | 3 / 3 | 25 | 2 |

What the counts show about the plain drawing (observations, not verdicts):
- **Every pin on a net has its own stub and label**, so labels outnumber signal nets 2 to 7 times. R1's
  denominator counts only nets with 2 or more pins **in our design**: a net that crossed sheets in the demo has
  one pin here and is no signal net, yet its label counts (the "on one-pin nets" figure). Without those labels R1
  would still be 2.55 (recovery_usb, 97 / 38) and 3.20 (rp2040, 32 / 10).
- **R2 is 0 on every plain drawing:** it has no wire but the 2.54 mm stubs, which never cross.
- **R3 is undefined on every plain drawing:** the only wired pieces are pins whose stubs meet at one point (a box
  of 0), as for the layout spike's generated sheet in S1.
- **R4:** parts go into cells in reading order, so most small parts are not nearest to an anchor of their group
  ("not nearest"), or are farther than 25.4 mm ("too far").

### Refusals, by code
**13 of the 20 whole sheets went through, 7 were refused; with the beacon-like design, 14 of 21 designs went
through.** Counted by refused transaction (one transaction may carry two codes):

| Code | Transactions | Designs | What it was |
|---|---|---|---|
| `HIDDEN_POWER_PIN` | 5 | 3 (`sonde xilinx`, `interf_u`, `xilinx`) | old symbols with hidden `power_in` pins (`74LS125`, `628128`, `4003APG120`, `XCR3256-TQ144`), B524 |
| `BAD_REFDES_PREFIX` | 2 | 2 (`Battery-Holder`, `Solar-Module`) | the demo's references `PWR_SW1`, `Battery1`, `Solarpower1`: the script passes the demo's prefix; an AI would choose `SW` or `BT` |
| `DRAWING_OVERLAP` | 1 | 1 (`IO`) | see "A finding" below |
| `BAD_SYMBOL` | 1 | 1 (`PCIe-M2`) | `CM5IO:SolderNut` (a mechanical part) has 0 pins; a part needs 1 to 2000 |
| `UNKNOWN_REF` | 8 | 7 | follows the codes above: ops of the same transaction that name a part the refused `AddSymbol` would have added |
| `UNKNOWN_SHEET` | 1 | 1 (`Solar-Module`) | follows: its refused first transaction would have added the sheet |

Never met: `PIN_OFF_GRID`, `SHEET_FULL`, `SYMBOL_TEXT_DIFFERS`, `NO_SYMBOL_TEXT`. No internal error, no run with
a non-zero exit. A refused design's partial drawing is not judged (`s2-results.json` keeps its numbers, marked
`went_through: false`).

**A finding (not a bug: part 1's check works as written).** `cm5_minima/IO`, part `U602` (`74LVC1G07_copy_1`,
our `U2`): its supply pins have length 0 and point at each other: pin 5 at (0, 2.54) angle 90, pin 3 at
(0, -2.54) angle 270. The plain method's stub goes "away from the pin's body", here toward the other pin, so the
`+5V` and `GND` power symbols land on one point; `CheckLayout` refuses it (`DRAWING_OVERLAP`: "power_symbol of
U2.3 GND at (246380000, 53340000) nm lies on wire of U2.5 +5V"). A small case for M8b-2's layout: a two-pin
symbol with zero-length pins facing each other.

### ERC of the plain drawings (the worker's `erc`; H5 compares against these)
| Design | Errors by type | Warnings by type |
|---|---|---|
| beacon-like | `pin_not_driven` 2, `pin_to_pin` 3, `power_pin_not_driven` 2 (the 7 of B529) | `lib_symbol_issues` 90, `isolated_pin_label` 20 |
| recovery_usb | `power_pin_not_driven` 2 | `lib_symbol_issues` 97, `isolated_pin_label` 8 |
| rp2040 | `pin_not_driven` 1 | `lib_symbol_issues` 72, `isolated_pin_label` 34 |

The other designs are in the big table above. Error types met on any plain drawing: `power_pin_not_driven`,
`pin_not_driven`, `pin_to_pin`, `pin_not_connected` (`multichannel_mixer`, 1). Warnings: `lib_symbol_issues`
(the demo symbols are in no library table here), `isolated_pin_label` (one-pin nets), `pin_to_pin`.

### D4 and D6, by their own words
The bar (the third form): R1 at most 1.304, R2 at most 0.253, R3 at most 1.497, R4 at least 52.2 %.

| Review design | R1 against 1.304 | R4 against 52.2 % | R2 against 0.253 | R3 against 1.497 |
|---|---|---|---|---|
| beacon-like | 2.593: misses | 12.0: misses | 0.000: meets (shown, not judged) | undefined |
| recovery_usb | 2.763: misses | 14.0: misses | 0.000: meets (shown, not judged) | undefined |
| rp2040 | 6.600: misses | 28.6: misses | 0.000: meets (shown, not judged) | undefined |

The beacon-like design's two sheets miss on R1 and R4 one by one too (radio 2.789 and 23.1 %; power 2.125 and
0.0 %).
- **D4: pass.** The plain drawing misses the bar on R1 and R4 on 3 of the 3 review designs (the line asks 2 of 3).
- **D6: pass.** Each of the three review designs goes through our ops with no refusal (11 of 11, 6 of 6, 4 of 4
  transactions), and its saved copy gives kicad-cli a netlist equal to the design's (pin sets and names). No swap
  was needed.

R2 is met by every plain drawing and R3 is undefined on every plain drawing; by D4's own words such a metric is
shown, not judged. Whether that asks the right thing is the lead's reading.

## S3: the text bound
**How:** a throwaway program on the spike branch only, `spike-text-boxes` (`apps/schematic/SpikeTextBoxesMain.cpp`,
`src/perfboard/kicad_sch/SpikeTextBoxes.cpp`, built on the build machine with the worker). It opens a project in
the worker (the beacon-like design's saved copy, so the items get a schematic's settings) and makes, for each
string, a text, a local label, a global label (fields auto-placed as the engine's drawing does) and a hierarchical
label at KiCad's default size 1.27 mm (the stroke font, pen 0.1588 mm), never added to a page, and prints KiCad's
own boxes (`GetTextBox`, `GetBoundingBox`, `GetBodyBoundingBox`). The strings (`s3_texts.py`): each printable ASCII
character (0x20 to 0x7E) alone and 2, 5, 10, 20 and 40 times, and 300 seeded random strings of 1 to 48 characters
(strings with KiCad's markup openers `~{`, `^{`, `_{`, `${` left out). Output: `s3-boxes.jsonl` (870 lines).

| What | Value |
|---|---|
| The widest character | `m` (then `@` 1.6329 mm, then `& + - < = >` 1.5724 mm) |
| Its width `w` (the step per character) | **1.6933 mm**, the same between every count measured (1, 2, 5, 10, 20, 40) |
| `c`, local label | **0.540 mm** |
| `c`, global label (the engine's label today) | **3.716 mm** |
| `c`, hierarchical label | **1.842 mm** |
| `c`, plain text | 0.222 mm |
| Box heights | local 2.361, global 2.700, hierarchical 1.619 mm |

**The bound: a label of n characters is at most n x 1.6933 + c mm long**, c as above for its kind. **How c was
found:** for every string measured, c = (KiCad's box width) - n x w; c is the largest of these, met by the runs of
`m` (equal at every n, since a run of `m` grows by exactly w per character); no string is wider than its bound.
**Checked** on the 293 distinct random strings: 0 over the bound; the widest uses 89 % of it (global label).
Not covered: other text sizes, bold or italic, characters outside ASCII (risk 5: H1 judges them).

## S2 and S3: time (D7)
- **Cloud:** my marker `m8b-schematic` from 19:16:50 to the stop at 19:19:31 UTC (about 3 minutes, 0.05 hours).
  The launch line's `m5-t17` marker was live when I started; I started only after its `scripts/smoke.sh` had
  ended (seen with `ps` on the machine at 19:16).
- **Helper time for S2 and S3:** about 1 hour (18:59 to about 20:00 UTC, reading included).
- **The whole spike so far:** S1 about 3 helper hours and 0 cloud hours (the plan's count), S2 and S3 about 1
  helper hour and 0.05 cloud hours: about 4 helper hours and 0.05 cloud hours against D7's 2 days and 3 cloud
  hours. The lead's reading and S4 are outside the box (the lead's final line 4).

## Not proven (S2 and S3)
- R1 on our drawings counts only nets with 2 or more pins in **our** design: nets that crossed sheets in the demo
  are one-pin nets here, so ours and the engineers' R1 do not have quite the same denominator (both counts are in
  the tables).
- The beacon-like design is a 2-sheet cut; its "engineer's" numbers are of the sheets it was cut from.
- The 7 refused designs are not measured; their refusals come from the demos' old symbols and references, and no
  change was tried.
- S3's bound is for 1.27 mm text in printable ASCII only.
