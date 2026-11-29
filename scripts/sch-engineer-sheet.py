#!/usr/bin/env python3
"""The engineer's own pages in the KiCad-free runner's plain picture form (M8b2-T6a-1b, step 0).

For each reference design folder, this reads the engineer's sheet that the design was cut from (the copy and
the netlist that scripts/sch-readability.py `prepare` wrote under --work), with the spike's reader
(docs/research/schematic-readability-spike/readability.py: the reader every count of T2.2's bar was measured
with), and writes one file a page into --out:

    <design>-<page>.engineer.tsv

The runner (tests/unit/schematic/DesignScoreTest.cpp, PERFBOARD_SCH_SVG_OUT) reads it from that folder and
draws it by the same function as our own page, at the same scale. Each line, tab-separated, positions in nm:

    kind  owner  name  text  x0  y0  x1  y1

  pins      a unit's pins' box, both ends of every pin, rounded out to the 1.27 mm grid (R4's box)
  body      a unit's body box: every drawn shape (half its stroke on each side) and both ends of every pin
            (grown by KiCad's pin mark, 0.3811 mm), rounded out to the grid (A3's rule)
  field     a shown field's box (name: the field's name), by T3's bound: n x 1.6933 + 0.2224 by 2.0433 mm at
            1.27 mm text, along or across by the field's drawn angle, placed by its justification as written
  power     a power symbol's or a PWR_FLAG's body box (text: its Value)
  label, global_label
            a label's point (x0 y0 = x1 y1; name: the way its text runs: right, up, left or down); the runner
            makes its box with the layout's own LabelBoxNm (a hierarchical label is drawn as a global one)
  noconnect a no-connect flag's point
  sheet     a sheet symbol's box
  wire      a wire's two ends
  junction  a junction's point

`owner` is our reference (parts.tsv maps the engineer's to ours); a part the design left out keeps the
engineer's reference with a "*" after it. Usage:

  python3 scripts/sch-engineer-sheet.py --work build/sch-readability/work --designs DIR --out DIR
"""

from __future__ import annotations

import argparse
import math
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SPIKE = ROOT / "docs/research/schematic-readability-spike"
sys.path.insert(0, str(SPIKE))
import readability as rd  # noqa: E402  (the spike's reader: every count of the bar was measured with it)

NM = 100  # nm in one of the reader's units (0.0001 mm)
GRID = rd.GRID  # 1.27 mm in the reader's units
PIN_MARK = 3811  # KiCad's mark round a pin's end, 0.3811 mm (LayoutRules.hpp, k_pinMarkNm)
CHAR = 16933  # one character of 1.27 mm text (k_charNm)
FIELD_EXTRA = 2224  # k_fieldExtraNm
FIELD_HEIGHT = 20433  # k_fieldHeightNm
TEXT_SIZE = 12700  # the size those numbers are for
DIRECTIONS = {0: "right", 90: "up", 180: "left", 270: "down"}


def grown(box: tuple[int, int, int, int], by: int) -> tuple[int, int, int, int]:
    return (box[0] - by, box[1] - by, box[2] + by, box[3] + by)


def joined(a: tuple[int, int, int, int] | None, b: tuple[int, int, int, int]) -> tuple[int, int, int, int]:
    return b if a is None else (min(a[0], b[0]), min(a[1], b[1]), max(a[2], b[2]), max(a[3], b[3]))


def rounded_out(box: tuple[int, int, int, int]) -> tuple[int, int, int, int]:
    return (rd.floor_grid(box[0]), rd.floor_grid(box[1]), rd.ceil_grid(box[2]), rd.ceil_grid(box[3]))


def points_box(points: list[tuple[int, int]]) -> tuple[int, int, int, int]:
    xs = [p[0] for p in points]
    ys = [p[1] for p in points]
    return (min(xs), min(ys), max(xs), max(ys))


def xy(node: list) -> tuple[int, int]:
    return (rd.units(node[1]), rd.units(node[2]))


def circle_through(a: tuple[int, int], b: tuple[int, int], c: tuple[int, int]) -> tuple[float, float, float]:
    """The circle through three points (an arc counts by its whole circle, as A3 says)."""
    d = 2 * (a[0] * (b[1] - c[1]) + b[0] * (c[1] - a[1]) + c[0] * (a[1] - b[1]))
    if d == 0:
        return ((a[0] + c[0]) / 2, (a[1] + c[1]) / 2, math.dist(a, c) / 2)
    ux = (
        (a[0] ** 2 + a[1] ** 2) * (b[1] - c[1])
        + (b[0] ** 2 + b[1] ** 2) * (c[1] - a[1])
        + (c[0] ** 2 + c[1] ** 2) * (a[1] - b[1])
    ) / d
    uy = (
        (a[0] ** 2 + a[1] ** 2) * (c[0] - b[0])
        + (b[0] ** 2 + b[1] ** 2) * (a[0] - c[0])
        + (c[0] ** 2 + c[1] ** 2) * (b[0] - a[0])
    ) / d
    return (ux, uy, math.dist((ux, uy), a))


def shape_boxes(lib_node: list, unit: int, style: int) -> list[tuple[int, int, int, int]]:
    """The library's boxes of the unit's shapes and of unit 0's (library axes, y up), each grown by half its
    stroke."""
    boxes = []
    for sub in rd.kids(lib_node, "symbol"):
        m = re.search(r"_(\d+)_(\d+)$", sub[1])
        u, s = (int(m.group(1)), int(m.group(2))) if m else (0, 0)
        if u not in (0, unit) or s not in (0, style):
            continue
        for shape in sub:
            if not isinstance(shape, list) or not shape:
                continue
            stroke = rd.kid(shape, "stroke")
            width = rd.kid(stroke, "width") if stroke else None
            half = rd.units(width[1]) // 2 if width else 0
            box = None
            if shape[0] == "rectangle":
                box = points_box([xy(rd.kid(shape, "start")), xy(rd.kid(shape, "end"))])
            elif shape[0] in ("polyline", "bezier"):
                box = points_box([xy(p) for p in rd.kids(rd.kid(shape, "pts"), "xy")])
            elif shape[0] == "circle":
                cx, cy = xy(rd.kid(shape, "center"))
                r = rd.units(rd.kid(shape, "radius")[1])
                box = (cx - r, cy - r, cx + r, cy + r)
            elif shape[0] == "arc":
                cx, cy, r = circle_through(
                    xy(rd.kid(shape, "start")), xy(rd.kid(shape, "mid")), xy(rd.kid(shape, "end"))
                )
                box = (math.floor(cx - r), math.floor(cy - r), math.ceil(cx + r), math.ceil(cy + r))
            if box is not None:
                boxes.append(grown(box, half))
    return boxes


def lib_node_of(sheet: rd.Sheet, raw_libs: dict[str, list], placed: rd.Placed) -> list | None:
    lib = sheet.lib_of(placed)
    return raw_libs.get(lib.name) if lib else None


def turned_box(t: tuple, box: tuple[int, int, int, int], at: tuple[int, int]) -> tuple[int, int, int, int]:
    """A library box (y up) on the page: the symbol's transform, then its place."""
    corners = [rd.apply(t, (x, -y)) for x in (box[0], box[2]) for y in (box[1], box[3])]
    b = points_box(corners)
    return (b[0] + at[0], b[1] + at[1], b[2] + at[0], b[3] + at[1])


def is_hidden(prop: list) -> bool:
    if rd.kid(prop, "hide") is not None and rd.kid(prop, "hide")[1:2] == ["yes"]:
        return True
    effects = rd.kid(prop, "effects")
    if effects is None:
        return False
    hide = rd.kid(effects, "hide")
    return (hide is not None and hide[1:2] != ["no"]) or "hide" in effects


def field_box(prop: list, text: str, t: tuple) -> tuple[int, int, int, int] | None:
    """A shown field's box on the page: T3's bound, along or across by the drawn angle, by its justification
    as written (KiCad's own turning of the justification with the symbol is not copied: a field may sit up to
    its own length off on a turned or mirrored symbol)."""
    at = rd.kid(prop, "at")
    if at is None or not text:
        return None
    x, y = rd.units(at[1]), rd.units(at[2])
    angle = int(float(at[3])) % 180 if len(at) > 3 else 0
    effects = rd.kid(prop, "effects")
    font = rd.kid(effects, "font") if effects else None
    size = rd.kid(font, "size") if font else None
    scale = rd.units(size[1]) / TEXT_SIZE if size else 1.0
    length = round((len(text) * CHAR + FIELD_EXTRA) * scale)
    height = round(FIELD_HEIGHT * scale)
    justify = rd.kid(effects, "justify") if effects else None
    words = set(justify[1:]) if justify else set()
    is_vertical = (angle == 90) != (t[1] != 0)
    if "left" in words:
        start, end = 0, length
    elif "right" in words:
        start, end = -length, 0
    else:
        start, end = -length // 2, length - length // 2
    if "top" in words:
        low, high = 0, height
    elif "bottom" in words:
        low, high = -height, 0
    else:
        low, high = -height // 2, height - height // 2
    if is_vertical:  # the text reads upward: along -y
        return (x + low, y - end, x + high, y - start)
    return (x + start, y + low, x + end, y + high)


def our_names(design: Path) -> dict[str, str]:
    """The engineer's reference -> ours, from parts.tsv."""
    names = {}
    for line in (design / "parts.tsv").read_text(encoding="utf-8").splitlines()[1:]:
        columns = line.split("\t")
        names[columns[0]] = columns[1]
    return names


def pages_of(design: Path) -> list[tuple[str, str]]:
    """(our page, the engineer's sheet file stem) for a design folder."""
    lines = (design / "parts.tsv").read_text(encoding="utf-8").splitlines()
    header = lines[0].split("\t")
    if "our_sheet" not in header:
        return [(design.name, design.name)]
    ours, theirs = header.index("our_sheet"), header.index("demo_sheet")
    count: dict[tuple[str, str], int] = {}
    for line in lines[1:]:
        columns = line.split("\t")
        key = (columns[ours], columns[theirs].strip("/"))
        count[key] = count.get(key, 0) + 1
    best: dict[str, tuple[int, str]] = {}
    for (page, stem), n in count.items():
        if page not in best or n > best[page][0]:
            best[page] = (n, stem)
    return sorted((page, stem) for page, (_, stem) in best.items())


def write_page(work: Path, design: Path, page: str, stem: str, out: Path) -> int:
    project, sheet_file = next(
        (p, f) for p, _, files in rd.TABLE for f in files if Path(f).stem == stem
    )
    path = work / "projects" / project / sheet_file
    sheet = rd.Sheet(path)
    netlist = rd.Netlist(work / "netlists" / f"{project}.net")
    mapping, _ = rd.instance_comps(sheet, netlist)
    raw_libs = {n[1]: n for n in rd.kids(rd.kid(rd.parse_sexpr(path.read_text(encoding="utf-8")), "lib_symbols"), "symbol")}
    names = our_names(design)
    rows: list[str] = []

    def row(kind: str, owner: str, name: str, text: str, box: tuple[int, int, int, int]) -> None:
        clean = text.replace("\t", " ").replace("\n", " ")
        rows.append("\t".join([kind, owner, name, clean, *(str(v * NM) for v in box)]))

    for placed in sheet.placed:
        lib = sheet.lib_of(placed)
        node = lib_node_of(sheet, raw_libs, placed)
        t = rd.transform_of(placed.angle, placed.mirror)
        pins = sheet.pins_of(placed)
        body = None
        for shape in shape_boxes(node, placed.unit, placed.style) if node else []:
            body = joined(body, turned_box(t, shape, placed.pos))
        for _, root, end, _ in pins:
            body = joined(body, grown((root[0], root[1], root[0], root[1]), PIN_MARK))
            body = joined(body, grown((end[0], end[1], end[0], end[1]), PIN_MARK))
        if body is None:
            body = (placed.pos[0], placed.pos[1], placed.pos[0], placed.pos[1])
        body = rounded_out(body)
        is_power = (lib is not None and lib.is_power) or placed.ref_in_file.startswith("#")
        comp = mapping.get(placed.uuid)
        if is_power:
            owner = ""
            row("power", owner, "", placed.props.get("Value", ""), body)
        else:
            demo = comp["ref"] if comp else placed.ref_in_file
            owner = names.get(demo, demo + "*")
            row("body", owner, str(placed.unit), demo, body)
            if pins:
                ends = [p[1] for p in pins] + [p[2] for p in pins]
                row("pins", owner, str(placed.unit), demo, rounded_out(points_box(ends)))
        for prop in rd.kids(placed.node, "property"):
            if len(prop) < 3 or is_hidden(prop):
                continue
            name = prop[1]
            text = prop[2]
            if name == "Reference" and comp:
                text = comp["ref"]
            box = field_box(prop, text, t)
            if box is not None:
                row("field", owner, name, text, box)
    for a, b in sheet.wires:
        row("wire", "", "", "", (a[0], a[1], b[0], b[1]))
    for j in sheet.junctions:
        row("junction", "", "", "", (j[0], j[1], j[0], j[1]))
    root = rd.parse_sexpr(path.read_text(encoding="utf-8"))
    for kind in ("label", "global_label", "hierarchical_label"):
        for node in rd.kids(root, kind):
            at = rd.kid(node, "at")
            x, y = rd.units(at[1]), rd.units(at[2])
            way = DIRECTIONS.get(int(float(at[3])) % 360 if len(at) > 3 else 0, "right")
            row("label" if kind == "label" else "global_label", "", way, node[1], (x, y, x, y))
    for x, y in sheet.no_connect_points:
        row("noconnect", "", "", "", (x, y, x, y))
    for a, b in sheet.sheet_boxes:
        row("sheet", "", "", "", (a[0], a[1], b[0], b[1]))
    target = out / f"{design.name}-{page}.engineer.tsv"
    target.write_text("\n".join(rows) + "\n", encoding="utf-8")
    return len(rows)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--work", required=True, type=Path)
    parser.add_argument("--designs", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    designs = sorted(p for p in args.designs.iterdir() if (p / "parts.tsv").exists())
    if not designs:
        print(f"no design folder with a parts.tsv in {args.designs}", file=sys.stderr)
        return 1
    for design in designs:
        for page, stem in pages_of(design):
            count = write_page(args.work, design, page, stem, args.out)
            print(f"{design.name}/{page}: {count} lines from {stem}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
