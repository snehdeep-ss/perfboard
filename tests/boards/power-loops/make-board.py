#!/usr/bin/env python3
"""Writes power-loops.kicad_pcb (M5-T14): the known-answer board for the power loops (its README).

Run from anywhere: python3 tests/boards/power-loops/make-board.py
The board is 2 layers, KiCad 9's format, parts only (no tracks, no pours). Each part is listed below with its
place, its angle and its pads (number, place in the part's own frame in mm, net, pin name, pin type).
"""

from pathlib import Path

NETS = ["VIN", "PGND", "SW", "VOUT", "PMID", "SW1", "SW2", "SYS", "+3V3", "GND", "IO", "BUS",
        "BIN", "BSW", "BOUT", "IIN", "ISW", "INEG", "CIN", "CHO", "CSW", "CLO", "COUT"]

# (refdes, value, library name, x, y, angle, courtyard half width, half height, pads)
# pads: (number, x, y, size, net, pin name, pin type)
PARTS = [
    # A buck regulator: its VIN pin written with KiCad's markup (V_{IN}).
    ("U1", "BUCK", "QFN-4", 20, 20, 0, 1.6, 1.6, [
        ("1", -1, 0, 0.5, "VIN", "V_{IN}", "power_in"),
        ("2", 0, 0, 0.5, "PGND", "GND", "power_in"),
        ("3", 1, 0, 0.5, "SW", "SW", "power_out"),
        ("4", 0, 1, 0.5, "VOUT", "FB", "input"),
    ]),
    ("L1", "1uH", "L_2016", 25, 16, 0, 1.6, 0.8, [
        ("1", -1, 0, 0.8, "SW", "1", "passive"),
        ("2", 1, 0, 0.8, "VOUT", "2", "passive"),
    ]),
    # U1's two input capacitors: C1 gives the loop; C2 is longer, and turned round (180 degrees).
    ("C1", "10uF", "C_0402", 19.5, 17, 0, 0.9, 0.5, [
        ("1", -0.5, 0, 0.4, "VIN", "1", "passive"),
        ("2", 0.5, 0, 0.4, "PGND", "2", "passive"),
    ]),
    ("C2", "22uF", "C_0402", 22.5, 24, 180, 0.9, 0.5, [
        ("1", -0.5, 0, 0.4, "VIN", "1", "passive"),
        ("2", 0.5, 0, 0.4, "PGND", "2", "passive"),
    ]),
    # A 4-switch buck-boost (as BQ25672): two switch nodes, PMID on the buck side and SYS on the boost side.
    ("U2", "BUCKBOOST", "QFN-5", 40, 20, 0, 1.6, 1.6, [
        ("1", -1, -1, 0.5, "PMID", "PMID", "power_in"),
        ("2", 0, -1, 0.5, "SW1", "SW1", "power_out"),
        ("3", 1, 0, 0.5, "PGND", "GND", "power_in"),
        ("4", 0, 1, 0.5, "SW2", "SW2", "power_out"),
        ("5", -1, 1, 0.5, "SYS", "SYS", "power_out"),
    ]),
    ("L2", "1uH", "L_2016", 44, 20, 0, 0.8, 1.6, [
        ("1", 0, -1, 0.8, "SW1", "1", "passive"),
        ("2", 0, 1, 0.8, "SW2", "2", "passive"),
    ]),
    ("C3", "10uF", "C_0402", 39.5, 16, 0, 0.9, 0.5, [
        ("1", -0.5, 0, 0.4, "PMID", "1", "passive"),
        ("2", 0.5, 0, 0.4, "PGND", "2", "passive"),
    ]),
    ("C4", "10uF", "C_0402", 37.5, 25, 0, 0.9, 0.5, [
        ("1", -0.5, 0, 0.4, "SYS", "1", "passive"),
        ("2", 0.5, 0, 0.4, "PGND", "2", "passive"),
    ]),
    # A chip with a decoupling capacitor (FindDecoupling's pair).
    ("U3", "MCU", "QFN-3", 60, 20, 0, 1.6, 1.6, [
        ("1", -1, 0, 0.5, "+3V3", "VDD", "power_in"),
        ("2", 1, 0, 0.5, "GND", "VSS", "power_in"),
        ("3", 0, 1, 0.5, "IO", "IO", "bidirectional"),
    ]),
    ("C5", "100nF", "C_0402", 60, 16, 0, 0.9, 0.5, [
        ("1", -0.5, 0, 0.4, "+3V3", "1", "passive"),
        ("2", 0.5, 0, 0.4, "GND", "2", "passive"),
    ]),
    # A control: a pin named SW with no inductor on its net is no switch node.
    ("U4", "LOADSWITCH", "QFN-3", 60, 30, 0, 1.6, 1.6, [
        ("1", -1, 0, 0.5, "BUS", "SW", "output"),
        ("2", 1, 0, 0.5, "GND", "GND", "power_in"),
        ("3", 0, 1, 0.5, "+3V3", "VIN", "power_in"),
    ]),
    ("R1", "10k", "R_0402", 64, 30, 0, 0.9, 0.5, [
        ("1", -0.5, 0, 0.4, "BUS", "1", "passive"),
        ("2", 0.5, 0, 0.4, "IO", "2", "passive"),
    ]),
    # M5-T14's review: three chips whose input capacitor is NOT their hot loop, so no loop may be reported.
    # A boost: L3 runs from the switch pin to U5's own input (BIN).
    ("U5", "BOOST", "QFN-4", 20, 30, 0, 1.6, 1.6, [
        ("1", -1, 0, 0.5, "BIN", "VIN", "power_in"),
        ("2", 0, 0, 0.5, "PGND", "GND", "power_in"),
        ("3", 1, 0, 0.5, "BSW", "SW", "power_out"),
        ("4", 0, 1, 0.5, "BOUT", "FB", "input"),
    ]),
    ("L3", "4u7", "L_2016", 24, 30, 0, 1.6, 0.8, [
        ("1", -1, 0, 0.8, "BSW", "1", "passive"),
        ("2", 1, 0, 0.8, "BIN", "2", "passive"),
    ]),
    ("C6", "10uF", "C_0402", 19.5, 27, 0, 0.9, 0.5, [
        ("1", -0.5, 0, 0.4, "BIN", "1", "passive"),
        ("2", 0.5, 0, 0.4, "PGND", "2", "passive"),
    ]),
    # An inverting converter: L4 runs from the switch pin to U6's own ground (PGND).
    ("U6", "INVERTER", "QFN-4", 40, 30, 0, 1.6, 1.6, [
        ("1", -1, 0, 0.5, "IIN", "VIN", "power_in"),
        ("2", 0, 0, 0.5, "PGND", "GND", "power_in"),
        ("3", 1, 0, 0.5, "ISW", "SW", "power_out"),
        ("4", 0, 1, 0.5, "INEG", "FB", "input"),
    ]),
    ("L4", "4u7", "L_2016", 44, 30, 0, 1.6, 0.8, [
        ("1", -1, 0, 0.8, "ISW", "1", "passive"),
        ("2", 1, 0, 0.8, "PGND", "2", "passive"),
    ]),
    ("C7", "10uF", "C_0402", 39.5, 27, 0, 0.9, 0.5, [
        ("1", -0.5, 0, 0.4, "IIN", "1", "passive"),
        ("2", 0.5, 0, 0.4, "PGND", "2", "passive"),
    ]),
    # A controller: gate-drive pins HO and LO, its switches outside it (not drawn: the pins stay alone).
    ("U7", "CONTROLLER", "QFN-5", 50, 30, 0, 1.6, 1.6, [
        ("1", -1, -1, 0.5, "CIN", "VIN", "power_in"),
        ("2", 0, -1, 0.5, "CHO", "HO", "output"),
        ("3", 1, -1, 0.5, "CSW", "SW", "input"),
        ("4", 1, 0, 0.5, "CLO", "LO", "output"),
        ("5", -1, 0, 0.5, "PGND", "GND", "power_in"),
    ]),
    ("L5", "4u7", "L_2016", 54, 30, 0, 0.8, 1.6, [
        ("1", 0, -1, 0.8, "CSW", "1", "passive"),
        ("2", 0, 1, 0.8, "COUT", "2", "passive"),
    ]),
    ("C8", "10uF", "C_0402", 49.5, 27, 0, 0.9, 0.5, [
        ("1", -0.5, 0, 0.4, "CIN", "1", "passive"),
        ("2", 0.5, 0, 0.4, "PGND", "2", "passive"),
    ]),
]


def uuid(n: int) -> str:
    return f"b5140000-0000-4000-8000-{n:012x}"


def footprint(part: tuple, first: int) -> tuple[list[str], int]:
    refdes, value, lib, x, y, angle, hw, hh, pads = part
    n = first
    at = f"{x} {y}" + (f" {angle}" if angle else "")
    lines = [
        f'\t(footprint "perfboard_test:{lib}"',
        '\t\t(layer "F.Cu")',
        f'\t\t(uuid "{uuid(n)}")',
        f"\t\t(at {at})",
    ]
    n += 1
    for name, text, dy, layer in (("Reference", refdes, -2.5, "F.SilkS"), ("Value", value, 2.5, "F.Fab")):
        lines += [
            f'\t\t(property "{name}" "{text}"',
            f"\t\t\t(at 0 {dy} {angle})",
            f'\t\t\t(layer "{layer}")',
            f'\t\t\t(uuid "{uuid(n)}")',
            "\t\t\t(effects (font (size 1 1) (thickness 0.15)))",
            "\t\t)",
        ]
        n += 1
    lines += [
        "\t\t(fp_rect",
        f"\t\t\t(start {-hw} {-hh})",
        f"\t\t\t(end {hw} {hh})",
        "\t\t\t(stroke (width 0.05) (type solid))",
        "\t\t\t(fill no)",
        '\t\t\t(layer "F.CrtYd")',
        f'\t\t\t(uuid "{uuid(n)}")',
        "\t\t)",
    ]
    n += 1
    for number, px, py, size, net, pin, pintype in pads:
        pad_at = f"{px} {py}" + (f" {angle}" if angle else "")
        lines += [
            f'\t\t(pad "{number}" smd rect',
            f"\t\t\t(at {pad_at})",
            f"\t\t\t(size {size} {size})",
            '\t\t\t(layers "F.Cu" "F.Mask" "F.Paste")',
            f'\t\t\t(net {NETS.index(net) + 1} "{net}")',
            f'\t\t\t(pinfunction "{pin}")',
            f'\t\t\t(pintype "{pintype}")',
            f'\t\t\t(uuid "{uuid(n)}")',
            "\t\t)",
        ]
        n += 1
    lines.append("\t)")
    return lines, n


def board() -> str:
    lines = [
        "(kicad_pcb",
        "\t(version 20241229)",
        '\t(generator "perfboard")',
        '\t(generator_version "9.0")',
        "\t(general",
        "\t\t(thickness 1.6)",
        "\t\t(legacy_teardrops no)",
        "\t)",
        '\t(paper "A4")',
        "\t(layers",
        '\t\t(0 "F.Cu" signal)',
        '\t\t(2 "B.Cu" signal)',
        '\t\t(13 "F.Paste" user)',
        '\t\t(15 "B.Paste" user)',
        '\t\t(5 "F.SilkS" user "F.Silkscreen")',
        '\t\t(7 "B.SilkS" user "B.Silkscreen")',
        '\t\t(1 "F.Mask" user)',
        '\t\t(3 "B.Mask" user)',
        '\t\t(25 "Edge.Cuts" user)',
        '\t\t(31 "F.CrtYd" user "F.Courtyard")',
        '\t\t(29 "B.CrtYd" user "B.Courtyard")',
        '\t\t(35 "F.Fab" user)',
        '\t\t(33 "B.Fab" user)',
        "\t)",
        "\t(setup",
        "\t\t(pad_to_mask_clearance 0)",
        "\t\t(allow_soldermask_bridges_in_footprints no)",
        "\t)",
        '\t(net 0 "")',
    ]
    lines += [f'\t(net {i + 1} "{name}")' for i, name in enumerate(NETS)]
    n = 1
    for part in PARTS:
        more, n = footprint(part, n)
        lines += more
    lines += [
        "\t(gr_rect",
        "\t\t(start 10 10)",
        "\t\t(end 70 35)",
        "\t\t(stroke (width 0.05) (type solid))",
        "\t\t(fill no)",
        '\t\t(layer "Edge.Cuts")',
        f'\t\t(uuid "{uuid(n)}")',
        "\t)",
        "\t(embedded_fonts no)",
        ")",
    ]
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    out = Path(__file__).resolve().parent / "power-loops.kicad_pcb"
    out.write_text(board())
    print(f"wrote {out}")
