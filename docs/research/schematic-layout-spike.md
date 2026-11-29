# Spike: can the engine draw a correct, reviewable KiCad schematic by itself? (2026-10-15)

**Question (user, 2026-10-15):** M8b keeps the KiCad schematic as the source of truth and the engine draws it
(ROADMAP, "How M8b works"). Before M5 is planned: can we generate a real `.kicad_sch` that is **provably
correct**, and how far is its drawing from one an engineer drew?

**Test sheet:** "Recovery USB Port 2" of Antmicro's Jetson AGX Thor baseboard (Apache-2.0), 49 parts:
- a USB-C connector, a USB 3 mux (HD3SS3220), three ESD arrays and a power switch;
- 30 resistors, capacitors, transistors, LEDs and test points;
- 42 nets with two or more pins.

**What the generator was given:**
- the sheet's real symbols and every part's fields (MPN, footprint, ...);
- the known-good netlist, read from the board file.

**What it was not given:** the original placement, wires or labels. Everything about the drawing is decided by
the generator.

## Answer in short
- **Correct: yes, and proven.** KiCad's own netlist of the generated drawing equals the known-good design:
  **42 of 42 nets, 167 of 167 pins**. KiCad's ERC finds no real problem. The proof (`checknet.py`) is the check
  M8b runs after every change.
- **Reviewable: not yet.** The drawing is tidy (0 wire crossings, everything inside the frame, no overlapping
  symbols), but it reads like a netlist with pictures. 129 net labels instead of 50, and no visible signal flow.
  The original reads like a design.
- **The gap is clear, and it is M8b's real work:**
  - draw the main signal paths as wires, with series parts inline and protection tapping off;
  - group parts by function (power switch, VBUS detect, configuration straps);
  - keep labels for long or off-sheet connections only;
  - write notes from the design intent.

## Pictures
Original (drawn by Antmicro's engineer):

![original](schematic-layout-spike/original-recovery-usb.png)

Generated (this spike, second pass):

![generated](schematic-layout-spike/generated-recovery-usb.png)

The generated file is `schematic-layout-spike/generated-recovery-usb.kicad_sch`. It opens in KiCad 9 or newer,
on its own (no project needed).

**Licence of these files:** the board is Antmicro's (Copyright (c) 2025-2026 Antmicro), under the Apache License 2.0
(KiCad's demo `jetson-agx-thor-baseboard` holds its `LICENSE`; the same text is `proto/LICENSE` in this repo).
`original-recovery-usb.png` is a picture of its sheet. `generated-recovery-usb.kicad_sch` and its picture
`generated-recovery-usb.png` hold its symbols and part fields, drawn again by this spike: changed by perfboard (the
`.kicad_sch` file says so in its title block's comments). All three stay under Apache-2.0. The scripts beside them
(`schgen.py`, `checknet.py`, `metrics.py`) are perfboard's.

## Numbers
| | Original (Antmicro) | Generated |
|---|---|---|
| parts | 49 | 49 |
| nets / pins equal to the design | (it is the design) | **42 / 42, 167 / 167** |
| real ERC errors | 0 | 0 (see note) |
| wires | 190 | 175 |
| total wire length | 2.57 m | 0.44 m |
| wire crossings without a joint | 40 (mostly where the differential pairs cross over) | **0** |
| net labels (local + hierarchical) | 50 | **129** |
| power symbols | 29 | 46 |
| junctions | 39 | 0 |
| drawing area | 320 × 246 mm (A3 page) | 282 × 227 mm |
| visible signal flow (chip → series caps → connector) | yes | **no** |
| notes explaining modes and straps | yes | no |

**ERC note.** The generated sheet shows two kinds of finding:
- **3 "power pin not driven" errors:** the sheet was cut out of the board, and GND, +5V and +3V3 are driven on
  other sheets.
- **8 "isolated label" warnings:** nets that continue on other sheets. The original uses hierarchical labels
  for these.

A generator for a whole project adds the power source (or `PWR_FLAG`) and the hierarchical labels.

Both sheets also carry 127–144 "library" warnings, because this machine has no KiCad symbol or footprint
libraries set up. Those are not about the design.

## How the generator works (spike, about 400 lines of Python)
1. **Big parts in signal-flow order.** Parts with 5+ pins are ordered by signal flow: the connector first, then
   the part with the most shared signal nets. They are laid out in rows of about 400 mm.
2. **Small parts at their pin.** Each small part goes next to the chip pin it shares a signal net with, turned
   so it points away from the chip and wired straight to the pin, when the spot is free. Otherwise it goes in
   the nearest free spot, with labels.
3. **Every other pin end:**
   - a short wire, then a net label, or a power symbol for GND / +5V / +3V3;
   - a no-connect flag if the pin is unused.
4. **Two safety rules, learned the hard way in this spike:**
   - **A wire with a label.** A pin wired straight to a small part still needs the net's label when the net
     goes on to other parts. Without it, 12 of 42 nets came out split.
   - **Reserved stubs.** The short stub in front of every chip pin is kept free before small parts are
     placed. Without it, a GND symbol landed on another net's wire and shorted `U56.24` to ground.

   Both were caught at once by the netlist check. That's why M8b must run that check after every drawing
   change.
5. **No coordinates from a model.** The layout is plain geometry. A language model is never asked where
   things go.

## What this means for M8b
- **Correctness:** solved by construction plus proof. The netlist round trip catches every wiring mistake the
  drawing can make (split nets, shorts), as it did twice here. Keep it as a hard gate.
- **Readability: the core of M8b.** In order of payoff:
  1. Real wires between chips along the signal path. That needs orthogonal routing around symbols, for which
     **libavoid** is a candidate (C++, used by Inkscape).
  2. Series parts placed inline on those wires: AC-coupling caps, 0 Ω links.
  3. Protection and pull parts tapping off the line.
  4. Grouping by function, using the design's own structure and the vendor's reference circuit as a template.
  5. Connectors at the page edge.
  6. Notes written from the design intent.
- **A "readability score" from the metrics above,** to tune the layout without a person each time:
  - labels per net;
  - crossings;
  - wire length;
  - parts in their functional group.
- **A person still judges the result,** side by side with the engineer's sheet, as here.
- **Engine work:** the spike writes the file itself. M8b does this through KiCad's own schematic code
  (`eeschema`, an ADR first), so the file is always what KiCad writes, and ERC and export run in process.

## Reproduce
In `docs/research/schematic-layout-spike/` (spike code, not maintained):
1. Make the reference netlist: `python3 ../atopile-spike/refnet.py <board> ref.json`.
2. Draw the sheet: `python3 schgen.py <original sheet> ref.json recovery_usb.kicad_sch out.kicad_sch`.
3. Export the drawing's netlist: `kicad-cli sch export netlist --format kicadsexpr -o out.net out.kicad_sch`.
4. Check it: `python3 checknet.py out.net ref.json recovery_usb.kicad_sch`.
5. Measure readability: `python3 metrics.py <original sheet> out.kicad_sch`.

`kicad-cli` was built from our pinned KiCad: targets `kicad-cli`, `eeschema_kiface` and `cvpcb_kiface` (the
netlist export needs cvpcb), run with `KICAD_RUN_FROM_BUILD_DIR=1`.
