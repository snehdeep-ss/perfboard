#!/usr/bin/env python3
"""Writes pour-joins.kicad_pcb and pour-joins.kicad_pro (L1-V2): the known-answer board for the power and
ground joins (the M7c plan's "T6a's rule and design", point 5; the README works the answer out by hand).

Run from anywhere: python3 tests/boards/pour-joins/make-board.py
The board is 4 copper layers, KiCad 9's format: In1.Cu typed "power" with a GND plane over the whole board, a
+3V3 pour on B.Cu over the right half, a VBUS pour on F.Cu in the lower left corner, and a keepout for vias
inside U1's left row. No tracks; the pours are not filled (a route refills them).
"""

from pathlib import Path

NETS = ["GND", "+3V3", "VBUS", "S1", "S2", "S3", "S4", "S5", "S6", "S7", "S8", "S9", "S10", "S11",
        "N1", "N2", "N3", "N4"]  # fmt: skip
POWER = ("GND", "+3V3", "VBUS")

# U1: two rows of 8 pads, 0.3 x 1.5 mm at 0.5 mm pitch, its centre at (30, 25). The left row (pins 1 to 8,
# top to bottom) at x 28, the right row (pins 9 to 16, bottom to top) at x 32.
U1_LEFT = ["S1", "S2", "GND", "S3", "S4", "VBUS", "GND", "GND"]
U1_RIGHT = ["S5", "S6", "+3V3", "S7", "S8", "S9", "S10", "S11"]


def u1_pads() -> list[tuple]:
    pads = []
    for i, net in enumerate(U1_LEFT):
        pads.append((str(i + 1), -2.0, -1.75 + 0.5 * i, 1.5, 0.3, net, "smd"))
    for i, net in enumerate(U1_RIGHT):
        pads.append((str(i + 9), 2.0, 1.75 - 0.5 * i, 1.5, 0.3, net, "smd"))
    return pads


def two_pads(left: str, right: str) -> list[tuple]:
    """An 0603's two pads, 1.6 mm apart."""
    return [("1", -0.8, 0, 0.8, 0.95, left, "smd"), ("2", 0.8, 0, 0.8, 0.95, right, "smd")]


# (refdes, library name, x, y, courtyard half width, half height, pads)
# pads: (number, x, y, width, height, net, kind: smd or tht)
PARTS = [
    ("U1", "TSSOP-16", 30, 25, 3.2, 2.4, u1_pads()),
    ("R1", "R_0603", 20, 22, 1.5, 0.8, two_pads("S1", "N1")),
    ("R2", "R_0603", 20, 26, 1.5, 0.8, two_pads("S2", "N2")),
    ("R3", "R_0603", 40, 22, 1.5, 0.8, two_pads("S5", "N3")),
    ("R4", "R_0603", 40, 18, 1.5, 0.8, two_pads("S6", "N4")),
    ("C1", "C_0603", 36, 33, 1.5, 0.8, two_pads("GND", "+3V3")),
    ("J1", "PinHeader_1x01", 14, 14, 1.2, 1.2, [("1", 0, 0, 1.7, 1.7, "GND", "tht")]),
    ("J2", "TestPoint_Pad", 14, 36, 1.2, 1.2, [("1", 0, 0, 1.5, 1.5, "VBUS", "smd")]),
    # J3: a through-hole pad on +3V3 inside the +3V3 pour, so the pour joins something besides U1.11's via.
    ("J3", "PinHeader_1x01", 46, 14, 1.2, 1.2, [("1", 0, 0, 1.7, 1.7, "+3V3", "tht")]),
]

# (net, layers, outline box, kind): kind "pour" or "no_vias" (a keepout that forbids vias only).
ZONES = [
    ("GND", ["In1.Cu"], (10, 10, 50, 40), "pour"),
    ("+3V3", ["B.Cu"], (30, 10, 50, 40), "pour"),
    ("VBUS", ["F.Cu"], (10, 32, 18, 40), "pour"),
    ("", ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"], (28.75, 22.5, 30.0, 27.5), "no_vias"),
]


def uuid(n: int) -> str:
    return f"b7020000-0000-4000-8000-{n:012x}"


def net_ref(net: str) -> str:
    return f'(net {NETS.index(net) + 1} "{net}")'


def footprint(part: tuple, first: int) -> tuple[list[str], int]:
    refdes, lib, x, y, hw, hh, pads = part
    n = first
    lines = [f'\t(footprint "perfboard_test:{lib}"', '\t\t(layer "F.Cu")', f'\t\t(uuid "{uuid(n)}")',
             f"\t\t(at {x} {y})"]  # fmt: skip
    n += 1
    for name, text, dy, layer in (("Reference", refdes, -3.0, "F.SilkS"), ("Value", lib, 3.0, "F.Fab")):
        lines += [f'\t\t(property "{name}" "{text}"', f"\t\t\t(at 0 {dy} 0)", f'\t\t\t(layer "{layer}")',
                  f'\t\t\t(uuid "{uuid(n)}")', "\t\t\t(effects (font (size 1 1) (thickness 0.15)))", "\t\t)"]  # fmt: skip
        n += 1
    lines += ["\t\t(fp_rect", f"\t\t\t(start {-hw} {-hh})", f"\t\t\t(end {hw} {hh})",
              "\t\t\t(stroke (width 0.05) (type solid))", "\t\t\t(fill no)", '\t\t\t(layer "F.CrtYd")',
              f'\t\t\t(uuid "{uuid(n)}")', "\t\t)"]  # fmt: skip
    n += 1
    for number, px, py, w, h, net, kind in pads:
        if kind == "tht":
            head = f'\t\t(pad "{number}" thru_hole circle'
            more = ["\t\t\t(drill 1.0)", '\t\t\t(layers "*.Cu" "*.Mask")']
        else:
            head = f'\t\t(pad "{number}" smd rect'
            more = ['\t\t\t(layers "F.Cu" "F.Mask" "F.Paste")']
        lines += [head, f"\t\t\t(at {px} {py})", f"\t\t\t(size {w} {h})", *more, f"\t\t\t{net_ref(net)}",
                  f'\t\t\t(uuid "{uuid(n)}")', "\t\t)"]  # fmt: skip
        n += 1
    lines.append("\t)")
    return lines, n


def zone(spec: tuple, n: int) -> list[str]:
    net, layers, (x0, y0, x1, y1), kind = spec
    named = net_ref(net) if net else '(net 0) (net_name "")'
    layer_line = f'\t\t(layer "{layers[0]}")' if len(layers) == 1 else \
        "\t\t(layers " + " ".join(f'"{layer}"' for layer in layers) + ")"  # fmt: skip
    lines = ["\t(zone", f"\t\t{named}" if not net else f"\t\t(net {NETS.index(net) + 1})",
             *([] if not net else [f'\t\t(net_name "{net}")']), layer_line, f'\t\t(uuid "{uuid(n)}")',
             "\t\t(hatch edge 0.5)", "\t\t(connect_pads (clearance 0.2))", "\t\t(min_thickness 0.25)",
             "\t\t(filled_areas_thickness no)"]  # fmt: skip
    if kind == "no_vias":
        lines += ["\t\t(keepout (tracks allowed) (vias not_allowed) (pads allowed) (copperpour allowed)"
                  " (footprints allowed))", '\t\t(placement (enabled no) (sheetname ""))']  # fmt: skip
    lines += ["\t\t(fill (thermal_gap 0.5) (thermal_bridge_width 0.5))",
              f"\t\t(polygon (pts (xy {x0} {y0}) (xy {x1} {y0}) (xy {x1} {y1}) (xy {x0} {y1})))", "\t)"]  # fmt: skip
    return lines


def board() -> str:
    layers = ['(0 "F.Cu" signal)', '(4 "In1.Cu" power)', '(6 "In2.Cu" signal)', '(2 "B.Cu" signal)',
              '(13 "F.Paste" user)', '(15 "B.Paste" user)', '(5 "F.SilkS" user "F.Silkscreen")',
              '(7 "B.SilkS" user "B.Silkscreen")', '(1 "F.Mask" user)', '(3 "B.Mask" user)',
              '(25 "Edge.Cuts" user)', '(31 "F.CrtYd" user "F.Courtyard")',
              '(29 "B.CrtYd" user "B.Courtyard")', '(35 "F.Fab" user)', '(33 "B.Fab" user)']  # fmt: skip
    lines = ["(kicad_pcb", "\t(version 20241229)", '\t(generator "perfboard")', '\t(generator_version "9.0")',
             "\t(general", "\t\t(thickness 1.6)", "\t\t(legacy_teardrops no)", "\t)", '\t(paper "A4")',
             "\t(layers", *(f"\t\t{layer}" for layer in layers), "\t)", "\t(setup",
             "\t\t(pad_to_mask_clearance 0)", "\t\t(allow_soldermask_bridges_in_footprints no)", "\t)",
             '\t(net 0 "")']  # fmt: skip
    lines += [f'\t(net {i + 1} "{name}")' for i, name in enumerate(NETS)]
    n = 1
    for part in PARTS:
        more, n = footprint(part, n)
        lines += more
    for spec in ZONES:
        lines += zone(spec, n)
        n += 1
    lines += ["\t(gr_rect", "\t\t(start 10 10)", "\t\t(end 50 40)", "\t\t(stroke (width 0.05) (type solid))",
              "\t\t(fill no)", '\t\t(layer "Edge.Cuts")', f'\t\t(uuid "{uuid(n)}")', "\t)",
              "\t(embedded_fonts no)", ")"]  # fmt: skip
    return "\n".join(lines) + "\n"


def net_class(name: str, track: float, clearance: float, via: float, drill: float, priority: int) -> str:
    return (
        "      {\n"
        f'        "bus_width": 12, "clearance": {clearance}, "diff_pair_gap": 0.25, "diff_pair_via_gap": 0.25,\n'
        f'        "diff_pair_width": 0.2, "line_style": 0, "microvia_diameter": 0.3, "microvia_drill": 0.1,\n'
        f'        "name": "{name}", "pcb_color": "rgba(0, 0, 0, 0.000)", "priority": {priority},\n'
        f'        "schematic_color": "rgba(0, 0, 0, 0.000)", "track_width": {track}, "via_diameter": {via},\n'
        f'        "via_drill": {drill}, "wire_width": 6\n'
        "      }"
    )


def project() -> str:
    classes = ",\n".join([net_class("Default", 0.2, 0.15, 0.6, 0.3, 2147483647),
                          net_class("POWER", 0.4, 0.15, 0.8, 0.4, 0)])  # fmt: skip
    patterns = ",\n".join(f'      {{"netclass": "POWER", "pattern": "{net}"}}' for net in POWER)
    return (
        "{\n"
        '  "meta": {"filename": "pour-joins.kicad_pro", "version": 3},\n'
        '  "net_settings": {\n'
        f'    "classes": [\n{classes}\n    ],\n'
        '    "meta": {"version": 4},\n'
        '    "net_colors": null,\n'
        '    "netclass_assignments": null,\n'
        f'    "netclass_patterns": [\n{patterns}\n    ]\n'
        "  }\n"
        "}\n"
    )


if __name__ == "__main__":
    here = Path(__file__).resolve().parent
    (here / "pour-joins.kicad_pcb").write_text(board())
    (here / "pour-joins.kicad_pro").write_text(project())
    print(f"wrote {here / 'pour-joins.kicad_pcb'} and {here / 'pour-joins.kicad_pro'}")
