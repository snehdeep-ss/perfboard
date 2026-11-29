#!/usr/bin/env python3
"""Writes the return-path board (M5-T16) with its pours NOT filled: the known-answer board for the return-path
check (its README lists every case and the finding it must give).

Run from anywhere: python3 tests/boards/return-path/make-board.py OUT.kicad_pcb
The file in git, return-path.kicad_pcb, is this board filled and saved by KiCad itself (the README says how):
the check reads the fills, so they must be KiCad's own.

The board is 4 copper layers with its own stackup, KiCad 9's format, 100 x 60 mm (from (10, 10) to (110, 70)):
GND on In1.Cu over the board with a slot and a small square cut out; In2.Cu split, GND left of x 60 and +3V3
right of it; signal tracks on F.Cu and B.Cu, three signal vias, one GND via, C1 (GND to +3V3), and R1 and R2
(pads only).
"""

import sys
from pathlib import Path

NETS = ["GND", "+3V3", "SIG1", "SIG2", "SIG3", "SIG4", "SIG5", "SIG6", "SIG7", "IO1", "IO2"]

# Tracks: (net, layer, x0, y0, x1, y1), all 0.2 mm wide.
TRACKS = [
    ("SIG1", "F.Cu", 25, 30, 35, 30),  # across the slot's middle: planted (void, 0.5 mm)
    ("SIG2", "F.Cu", 45, 30, 55, 30),  # across the 1 mm square: quiet
    ("SIG3", "B.Cu", 55, 50, 65, 50),  # across In2's split: planted (split)
    ("SIG4", "F.Cu", 70, 20, 90, 20),  # over solid plane: quiet
]
# Signal vias (F.Cu to B.Cu), each with a 5 mm track on F.Cu into it from the left and on B.Cu out to the right.
SIGNAL_VIAS = [
    ("SIG5", 25, 55),  # no GND via within 5.08 mm: planted (layer change)
    ("SIG6", 45, 55),  # the GND via 2 mm away: quiet
    ("SIG7", 75, 55),  # B.Cu over +3V3, F.Cu over GND: C1 (GND to +3V3) 3 mm away: quiet
]
GND_VIA = (45, 57)

# Zones: (net, layer, priority, outline, holes); each a rectangle (x0, y0, x1, y1).
ZONES = [
    ("GND", "In1.Cu", 0, (10, 10, 110, 70), [(29.75, 24, 30.25, 36), (49.5, 29.5, 50.5, 30.5)]),
    ("GND", "In2.Cu", 0, (10, 10, 60, 70), []),
    ("+3V3", "In2.Cu", 1, (60, 10, 110, 70), []),
]

STACKUP = [
    '(layer "F.Cu" (type "copper") (thickness 0.035))',
    '(layer "dielectric 1" (type "prepreg") (thickness 0.2) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))',
    '(layer "In1.Cu" (type "copper") (thickness 0.035))',
    '(layer "dielectric 2" (type "core") (thickness 1.06) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))',
    '(layer "In2.Cu" (type "copper") (thickness 0.035))',
    '(layer "dielectric 3" (type "prepreg") (thickness 0.2) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))',
    '(layer "B.Cu" (type "copper") (thickness 0.035))',
]


def uuid(n: int) -> str:
    return f"a5170000-0000-4000-8000-{n:012x}"


def net_id(net: str) -> int:
    return NETS.index(net) + 1


def rect(x0: float, y0: float, x1: float, y1: float) -> str:
    return f"(pts (xy {x0} {y0}) (xy {x1} {y0}) (xy {x1} {y1}) (xy {x0} {y1}))"


# Parts: (refdes, value, library name, x, y, pads: (number, x offset, net)). C1 joins GND to +3V3 next to SIG7's
# via. R1 and R2 have pads only, no copper (two nets of pads alone, as every corpus board has: the integration
# tests compare such nets with KiCad's ratsnest); they sit in a corner, away from every case.
PARTS = [
    ("C1", "100nF", "C_0402", 75, 58, [("1", -0.5, "GND"), ("2", 0.5, "+3V3")]),
    ("R1", "10k", "R_0402", 95, 65, [("1", -0.5, "IO1"), ("2", 0.5, "IO2")]),
    ("R2", "10k", "R_0402", 100, 65, [("1", -0.5, "IO1"), ("2", 0.5, "IO2")]),
]


def footprint(part: tuple, n: int) -> list[str]:
    """A two-pad SMD part on F.Cu; uses the IDs n to n + 5."""
    refdes, value, lib, x, y, pads = part
    lines = [f'\t(footprint "perfboard_test:{lib}"', '\t\t(layer "F.Cu")', f'\t\t(uuid "{uuid(n)}")',
             f"\t\t(at {x} {y})"]  # fmt: skip
    for k, (name, text, dy, layer) in enumerate((("Reference", refdes, -1.5, "F.SilkS"),
                                                 ("Value", value, 1.5, "F.Fab"))):  # fmt: skip
        lines += [f'\t\t(property "{name}" "{text}"', f"\t\t\t(at 0 {dy} 0)", f'\t\t\t(layer "{layer}")',
                  f'\t\t\t(uuid "{uuid(n + 1 + k)}")', "\t\t\t(effects (font (size 1 1) (thickness 0.15)))",
                  "\t\t)"]  # fmt: skip
    lines += ["\t\t(fp_rect", "\t\t\t(start -1 -0.5)", "\t\t\t(end 1 0.5)", "\t\t\t(stroke (width 0.05) (type solid))",
              "\t\t\t(fill no)", '\t\t\t(layer "F.CrtYd")', f'\t\t\t(uuid "{uuid(n + 3)}")', "\t\t)"]  # fmt: skip
    for k, (number, dx, net) in enumerate(pads):
        lines += [f'\t\t(pad "{number}" smd rect', f"\t\t\t(at {dx} 0)", "\t\t\t(size 0.5 0.5)",
                  '\t\t\t(layers "F.Cu" "F.Mask" "F.Paste")', f'\t\t\t(net {net_id(net)} "{net}")',
                  f'\t\t\t(uuid "{uuid(n + 4 + k)}")', "\t\t)"]  # fmt: skip
    lines.append("\t)")
    return lines


def segment(net: str, layer: str, x0: float, y0: float, x1: float, y1: float, n: int) -> list[str]:
    return ["\t(segment", f"\t\t(start {x0} {y0})", f"\t\t(end {x1} {y1})", "\t\t(width 0.2)",
            f'\t\t(layer "{layer}")', f"\t\t(net {net_id(net)})", f'\t\t(uuid "{uuid(n)}")', "\t)"]  # fmt: skip


def via(net: str, x: float, y: float, n: int) -> list[str]:
    return ["\t(via", f"\t\t(at {x} {y})", "\t\t(size 0.6)", "\t\t(drill 0.3)", '\t\t(layers "F.Cu" "B.Cu")',
            f"\t\t(net {net_id(net)})", f'\t\t(uuid "{uuid(n)}")', "\t)"]  # fmt: skip


def zone(spec: tuple, n: int) -> list[str]:
    net, layer, priority, outline, holes = spec
    lines = ["\t(zone", f"\t\t(net {net_id(net)})", f'\t\t(net_name "{net}")', f'\t\t(layer "{layer}")',
             f'\t\t(uuid "{uuid(n)}")', "\t\t(hatch edge 0.5)"]  # fmt: skip
    if priority:
        lines.append(f"\t\t(priority {priority})")
    lines += ["\t\t(connect_pads (clearance 0.5))", "\t\t(min_thickness 0.25)", "\t\t(filled_areas_thickness no)",
              "\t\t(fill (thermal_gap 0.5) (thermal_bridge_width 0.5) (island_removal_mode 1))",
              f"\t\t(polygon {rect(*outline)})"]  # fmt: skip
    lines += [f"\t\t(polygon {rect(*hole)})" for hole in holes]  # each polygon after the first is a hole
    lines.append("\t)")
    return lines


def board() -> str:
    layers = ['(0 "F.Cu" signal)', '(4 "In1.Cu" power)', '(6 "In2.Cu" power)', '(2 "B.Cu" signal)',
              '(13 "F.Paste" user)', '(15 "B.Paste" user)', '(5 "F.SilkS" user "F.Silkscreen")',
              '(7 "B.SilkS" user "B.Silkscreen")', '(1 "F.Mask" user)', '(3 "B.Mask" user)',
              '(25 "Edge.Cuts" user)', '(31 "F.CrtYd" user "F.Courtyard")',
              '(29 "B.CrtYd" user "B.Courtyard")', '(35 "F.Fab" user)', '(33 "B.Fab" user)']  # fmt: skip
    lines = ["(kicad_pcb", "\t(version 20241229)", '\t(generator "perfboard")', '\t(generator_version "9.0")',
             "\t(general", "\t\t(thickness 1.6)", "\t\t(legacy_teardrops no)", "\t)", '\t(paper "A4")',
             "\t(layers", *(f"\t\t{layer}" for layer in layers), "\t)", "\t(setup", "\t\t(stackup",
             *(f"\t\t\t{layer}" for layer in STACKUP), '\t\t\t(copper_finish "None")',
             "\t\t\t(dielectric_constraints no)", "\t\t)", "\t\t(pad_to_mask_clearance 0)",
             "\t\t(allow_soldermask_bridges_in_footprints no)", "\t)", '\t(net 0 "")']  # fmt: skip
    lines += [f'\t(net {i + 1} "{name}")' for i, name in enumerate(NETS)]
    n = 1
    for part in PARTS:
        lines += footprint(part, n)
        n += 10
    for track in TRACKS:
        lines += segment(*track, n)
        n += 1
    for net, x, y in SIGNAL_VIAS:
        lines += segment(net, "F.Cu", x - 5, y, x, y, n)
        lines += via(net, x, y, n + 1)
        lines += segment(net, "B.Cu", x, y, x + 5, y, n + 2)
        n += 3
    lines += via("GND", *GND_VIA, n)
    n += 1
    for spec in ZONES:
        lines += zone(spec, n)
        n += 1
    lines += ["\t(gr_rect", "\t\t(start 10 10)", "\t\t(end 110 70)", "\t\t(stroke (width 0.05) (type solid))",
              "\t\t(fill no)", '\t\t(layer "Edge.Cuts")', f'\t\t(uuid "{uuid(n)}")', "\t)",
              "\t(embedded_fonts no)", ")"]  # fmt: skip
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: make-board.py OUT.kicad_pcb (the unfilled board; see the README)")
    out = Path(sys.argv[1])
    out.write_text(board())
    print(f"wrote {out}")
