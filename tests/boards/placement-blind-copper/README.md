# placement-blind-copper (B603)

A small board made by hand in KiCad 5.1's file format, for `tests/integration/kicad/PlacementBlindCopperTest.cpp`:
five groups of parts that our placement score calls legal (no courtyard meets another, none lies over a hole, none
is off the board) and KiCad's DRC refuses. Each copies what our placement did on a launch board (BACKLOG B603,
B608; `docs/research/shorts-on-our-placement.md`). Parts are 0603 resistors unless named.

| Group | Parts | What KiCad's DRC finds | As on |
|---|---|---|---|
| A | U1, a SOIC-8 whose pads stick out of its courtyard by 1.85 mm (sol's `flash:SOIC-8`); R1 with its courtyard 0.1 mm from U1's | `shorting_items` (R1's pad on U1's pad 3) | sol-mainboard |
| B | RV1, one through-hole pad on the front; R2 on the back, its courtyard 0.1 mm past RV1's pad, on a net of the class `Wide` (clearance 0.6 mm) | `clearance` (0.35 mm) | multichannel (board minimum 0.30 mm), castor |
| C | G1, a logo: copper graphics, no pads, no courtyard; R3 on its corner | `clearance` (0, R3's pad on the logo) | castor-pollux-mainboard |
| D | R4 on the board's own copper text "X" | `clearance` (0) | kit-dev-coldfire ("JTAG_EN" on F.Cu) |
| E | MH1, a 3.3 mm mounting hole with its own clearance 1.85 mm; R5 with its courtyard 0.1 mm from MH1's | `hole_clearance` (0.45 mm) | esp32-c3-devkit-lipo, esp32-poe |

Made for perfboard; under the repository's licence.
