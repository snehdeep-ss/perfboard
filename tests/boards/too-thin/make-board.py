#!/usr/bin/env python3
"""Writes too-thin.kicad_pcb (M5-T17): the known-answer board for the too-thin check (its README lists every
case and the answer it must give, worked by hand).

Run from anywhere: python3 tests/boards/too-thin/make-board.py
The board is 4 copper layers with its own stackup (35 um copper on each), KiCad 9's format, 60 x 40 mm (from
(10, 10) to (70, 50)): tracks of the planted nets, U1 (a buck: VIN, GND, SW) and L1 with U1's switch node
routed, R1 and R2 (pads only), and J1 (one 3 x 3 mm pad with a thin track inside it). No pours, so nothing needs KiCad's filler: the file is this script's text.
"""

from pathlib import Path

NETS = ["PWR", "EDGE_LO", "EDGE_HI", "INNER", "NOCUR", "SW", "VIN", "GND", "VOUT", "IO1", "IO2", "NECK"]

# Tracks: (net, layer, width mm, x0, y0, x1, y1). The README's case number in the comment.
TRACKS = [
    ("PWR", "F.Cu", 0.25, 15, 15, 25, 15),  # 1: the 0.25 mm track: too thin
    ("PWR", "F.Cu", 1, 25, 15, 35, 15),  # 1: the 1 mm track: not listed
    ("EDGE_LO", "F.Cu", 0.506, 15, 20, 25, 20),  # 2: 634 nm under the 0.506634 mm needed: too thin
    ("EDGE_HI", "B.Cu", 0.507, 15, 25, 25, 25),  # 3: 366 nm over: wide enough
    ("INNER", "In1.Cu", 0.25, 15, 30, 25, 30),  # 4: an inner layer at 35 um: not checked (B225)
    ("NOCUR", "F.Cu", 0.2, 15, 35, 25, 35),  # 5: no current given: not checked, named
    ("SW", "F.Cu", 0.5, 51, 20, 54, 20),  # 7: the switch node, 3 mm
    ("SW", "F.Cu", 0.5, 54, 20, 54, 24),  # 7: and 4 mm
    ("NECK", "F.Cu", 0.2, 39.5, 40, 40.5, 40),  # 9: inside J1's 3 x 3 mm pad: covered by its own copper
]
VIAS = [("SW", 54, 24)]  # 7: one via on the switch node

# Parts: (refdes, value, library name, x, y, pads: (number, x offset, net, pin name)).
PARTS = [
    ("U1", "BUCK", "SOT-3", 50, 20, [("1", -1, "VIN", "VIN"), ("2", 0, "GND", "GND"), ("3", 1, "SW", "SW")]),
    ("L1", "1uH", "L_0805", 60, 20, [("1", -1, "SW", "1"), ("2", 1, "VOUT", "2")]),
    # Pads only, no copper: every corpus board has nets of pads alone (the integration tests compare them with
    # KiCad's ratsnest). IO1 is also given a current: it has no tracks (case 6).
    ("R1", "10k", "R_0402", 55, 45, [("1", -0.5, "IO1", "1"), ("2", 0.5, "IO2", "2")]),
    ("R2", "10k", "R_0402", 60, 45, [("1", -0.5, "IO1", "1"), ("2", 0.5, "IO2", "2")]),
    # Case 9: one 3 x 3 mm pad on NECK, its 0.2 mm track lying wholly inside it.
    ("J1", "PAD", "PAD_3x3", 40, 40, [("1", 0, "NECK", "1")]),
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
    return f"a5171000-0000-4000-8000-{n:012x}"


def net_id(net: str) -> int:
    return NETS.index(net) + 1


def footprint(part: tuple, n: int) -> list[str]:
    """An SMD part on F.Cu; uses the IDs n to n + 9."""
    refdes, value, lib, x, y, pads = part
    lines = [f'\t(footprint "perfboard_test:{lib}"', '\t\t(layer "F.Cu")', f'\t\t(uuid "{uuid(n)}")',
             f"\t\t(at {x} {y})"]  # fmt: skip
    for k, (name, text, dy, layer) in enumerate((("Reference", refdes, -1.5, "F.SilkS"),
                                                 ("Value", value, 1.5, "F.Fab"))):  # fmt: skip
        lines += [f'\t\t(property "{name}" "{text}"', f"\t\t\t(at 0 {dy} 0)", f'\t\t\t(layer "{layer}")',
                  f'\t\t\t(uuid "{uuid(n + 1 + k)}")', "\t\t\t(effects (font (size 1 1) (thickness 0.15)))",
                  "\t\t)"]  # fmt: skip
    half = {3: 1.6, 2: 1.0, 1: 1.6}[len(pads)]
    size = 3 if len(pads) == 1 else 0.5
    tall = 1.6 if len(pads) == 1 else 0.6
    lines += ["\t\t(fp_rect", f"\t\t\t(start {-half} {-tall})", f"\t\t\t(end {half} {tall})",
              "\t\t\t(stroke (width 0.05) (type solid))", "\t\t\t(fill no)", '\t\t\t(layer "F.CrtYd")',
              f'\t\t\t(uuid "{uuid(n + 3)}")', "\t\t)"]  # fmt: skip
    for k, (number, dx, net, pin) in enumerate(pads):
        lines += [f'\t\t(pad "{number}" smd rect', f"\t\t\t(at {dx} 0)", f"\t\t\t(size {size} {size})",
                  '\t\t\t(layers "F.Cu" "F.Mask" "F.Paste")', f'\t\t\t(net {net_id(net)} "{net}")',
                  f'\t\t\t(pinfunction "{pin}")', '\t\t\t(pintype "passive")', f'\t\t\t(uuid "{uuid(n + 4 + k)}")',
                  "\t\t)"]  # fmt: skip
    lines.append("\t)")
    return lines


def segment(track: tuple, n: int) -> list[str]:
    net, layer, width, x0, y0, x1, y1 = track
    return ["\t(segment", f"\t\t(start {x0} {y0})", f"\t\t(end {x1} {y1})", f"\t\t(width {width})",
            f'\t\t(layer "{layer}")', f"\t\t(net {net_id(net)})", f'\t\t(uuid "{uuid(n)}")', "\t)"]  # fmt: skip


def via(net: str, x: float, y: float, n: int) -> list[str]:
    return ["\t(via", f"\t\t(at {x} {y})", "\t\t(size 0.6)", "\t\t(drill 0.3)", '\t\t(layers "F.Cu" "B.Cu")',
            f"\t\t(net {net_id(net)})", f'\t\t(uuid "{uuid(n)}")', "\t)"]  # fmt: skip


def board() -> str:
    layers = ['(0 "F.Cu" signal)', '(4 "In1.Cu" signal)', '(6 "In2.Cu" signal)', '(2 "B.Cu" signal)',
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
        lines += segment(track, n)
        n += 1
    for net, x, y in VIAS:
        lines += via(net, x, y, n)
        n += 1
    lines += ["\t(gr_rect", "\t\t(start 10 10)", "\t\t(end 70 50)", "\t\t(stroke (width 0.05) (type solid))",
              "\t\t(fill no)", '\t\t(layer "Edge.Cuts")', f'\t\t(uuid "{uuid(n)}")', "\t)",
              "\t(embedded_fonts no)", ")"]  # fmt: skip
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    out = Path(__file__).resolve().parent / "too-thin.kicad_pcb"
    out.write_text(board())
    print(f"wrote {out}")
