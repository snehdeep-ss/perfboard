#!/usr/bin/env python3
"""M8b-2, task T1, step S1 (throwaway): the readability score R1 to R4 of a KiCad schematic sheet.

Grown from docs/research/schematic-layout-spike/metrics.py. The definitions are the plan's, word for word
(docs/plan/milestones/M8b2-readable-drawing.md, "The readability score"). Nothing here is part of the engine.

What it reads:
  * the sheet's own text (.kicad_sch): wires, junctions, labels, placed symbols, the symbols' pins (lib_symbols);
  * KiCad's own netlist (kicad-cli sch export netlist --format kicadsexpr): which pin is on which net, the pin types.
    Connectivity is never guessed here.

Commands:
  readability.py all    --out DIR   export the netlists, measure every sheet of the table, write results
  readability.py one    SHEET.kicad_sch NETLIST   measure one sheet (debug)
Units inside: 0.0001 mm (the file's own resolution), as whole numbers.
"""
from __future__ import annotations

import argparse
import json
import math
import os
import re
import shutil
import statistics
import subprocess
import sys
from fractions import Fraction
from pathlib import Path

U = 10000  # units per mm
GRID = 12700  # 1.27 mm, the grid of the plan's box (part 1's k_gridNm)
GROUP_RANGE = 254000  # 25.4 mm, R4's range


# ----------------------------------------------------------------------------------------------- s-expressions
_TOKEN = re.compile(r'\(|\)|"(?:[^"\\]|\\.)*"|[^\s()"]+')


def parse_sexpr(text: str) -> list:
    """The text as nested lists. Quoted strings lose their quotes; atoms stay as they are."""
    stack: list[list] = [[]]
    for tok in _TOKEN.findall(text):
        if tok == "(":
            stack.append([])
        elif tok == ")":
            done = stack.pop()
            stack[-1].append(done)
        elif tok[0] == '"':
            stack[-1].append(tok[1:-1].replace('\\"', '"').replace("\\\\", "\\"))
        else:
            stack[-1].append(tok)
    return stack[0][0]


def kids(node: list, head: str) -> list[list]:
    return [c for c in node if isinstance(c, list) and c and c[0] == head]


def kid(node: list, head: str) -> list | None:
    found = kids(node, head)
    return found[0] if found else None


def units(value: str) -> int:
    return int(round(float(value) * U))


# ------------------------------------------------------------------------------------------------ the transform
def _mul(old: tuple, temp: tuple) -> tuple:
    """KiCad's SCH_SYMBOL::SetOrientation: new = old * temp (eeschema/sch_symbol.cpp:3823-3830)."""
    ox1, oy1, ox2, oy2 = old
    tx1, ty1, tx2, ty2 = temp
    return (ox1 * tx1 + ox2 * ty1, oy1 * tx1 + oy2 * ty1, ox1 * tx2 + ox2 * ty2, oy1 * tx2 + oy2 * ty2)


_ORIENT = {0: (1, 0, 0, 1), 90: (0, 1, -1, 0), 180: (-1, 0, 0, -1), 270: (0, -1, 1, 0)}  # the parser, T_at
_MIRROR_X = (1, 0, 0, -1)
_MIRROR_Y = (-1, 0, 0, 1)


def transform_of(angle: int, mirror: str | None) -> tuple:
    t = _ORIENT[angle % 360]
    if mirror == "x":
        t = _mul(t, _MIRROR_X)
    elif mirror == "y":
        t = _mul(t, _MIRROR_Y)
    return t


def apply(t: tuple, point: tuple[int, int]) -> tuple[int, int]:
    """TRANSFORM::TransformCoordinate. The library point is already in screen direction (y down)."""
    x1, y1, x2, y2 = t
    return (x1 * point[0] + y1 * point[1], x2 * point[0] + y2 * point[1])


_DIR = {0: (1, 0), 90: (0, 1), 180: (-1, 0), 270: (0, -1)}  # a pin's direction, file's y up


# ------------------------------------------------------------------------------------------- reading a sheet
class LibSymbol:
    def __init__(self, node: list) -> None:
        self.name = node[1]
        self.is_power = any(isinstance(c, list) and c and c[0] == "power" for c in node)
        self.extends = (kid(node, "extends") or [None, None])[1]
        self.pins: dict[tuple[int, int], list[tuple]] = {}  # (unit, style) -> [(number, x, y, angle, length, type)]
        for sub in kids(node, "symbol"):
            m = re.search(r"_(\d+)_(\d+)$", sub[1])
            unit, style = (int(m.group(1)), int(m.group(2))) if m else (0, 0)
            for pin in kids(sub, "pin"):
                at = kid(pin, "at")
                length = kid(pin, "length")
                number = kid(pin, "number")
                self.pins.setdefault((unit, style), []).append(
                    (
                        number[1] if number else "",
                        units(at[1]),
                        units(at[2]),
                        int(float(at[3])) % 360 if len(at) > 3 else 0,
                        units(length[1]) if length else 0,
                        pin[1],
                    )
                )


class Placed:
    """One placed symbol (one unit of a part)."""

    def __init__(self, node: list) -> None:
        self.node = node
        lib_id = kid(node, "lib_id")[1]
        lib_name = kid(node, "lib_name")
        self.lib_key = lib_name[1] if lib_name else lib_id
        self.lib_id = lib_id
        at = kid(node, "at")
        self.pos = (units(at[1]), units(at[2]))
        self.angle = int(float(at[3])) % 360 if len(at) > 3 else 0
        mirror = kid(node, "mirror")
        self.mirror = mirror[1] if mirror else None
        unit = kid(node, "unit")
        self.unit = int(unit[1]) if unit else 1
        style = kid(node, "convert") or kid(node, "body_style")
        self.style = int(style[1]) if style else 1
        uuid = kid(node, "uuid")
        self.uuid = uuid[1] if uuid else ""
        self.props = {p[1]: p[2] for p in kids(node, "property") if len(p) > 2}
        self.ref_in_file = self.props.get("Reference", "")


class Sheet:
    def __init__(self, path: Path) -> None:
        self.path = path
        root = parse_sexpr(path.read_text(encoding="utf-8"))
        self.version = (kid(root, "version") or [None, ""])[1]
        self.lib: dict[str, LibSymbol] = {}
        libs = kid(root, "lib_symbols")
        for node in kids(libs, "symbol") if libs else []:
            self.lib[node[1]] = LibSymbol(node)
        self.placed = [Placed(n) for n in kids(root, "symbol")]
        self.wires = []
        for w in kids(root, "wire"):
            pts = kids(kid(w, "pts"), "xy")
            self.wires.append(((units(pts[0][1]), units(pts[0][2])), (units(pts[1][1]), units(pts[1][2]))))
        self.junctions = [(units(kid(j, "at")[1]), units(kid(j, "at")[2])) for j in kids(root, "junction")]
        self.labels = []  # (kind, (x, y), text)
        for kind in ("label", "global_label", "hierarchical_label"):
            for n in kids(root, kind):
                at = kid(n, "at")
                self.labels.append((kind, (units(at[1]), units(at[2])), n[1]))
        self.no_connect_points = [(units(kid(n, "at")[1]), units(kid(n, "at")[2])) for n in kids(root, "no_connect")]
        self.no_connects = len(self.no_connect_points)
        self.buses = len(kids(root, "bus"))
        self.sheet_boxes = []
        self.sheet_pin_points = []
        for n in kids(root, "sheet"):
            at, size = kid(n, "at"), kid(n, "size")
            x, y = units(at[1]), units(at[2])
            self.sheet_boxes.append(((x, y), (x + units(size[1]), y + units(size[2]))))
            for sp in kids(n, "pin"):
                sat = kid(sp, "at")
                self.sheet_pin_points.append((units(sat[1]), units(sat[2])))

    def lib_of(self, placed: Placed) -> LibSymbol | None:
        lib = self.lib.get(placed.lib_key) or self.lib.get(placed.lib_id)
        if lib and not lib.pins and lib.extends:
            parent = self.lib.get(lib.extends) or self.lib.get(lib.extends.split(":")[-1])
            if parent:
                return parent
        return lib

    def pins_of(self, placed: Placed) -> list[tuple]:
        """The placed unit's pins on the page: (number, connection point, inner end, type)."""
        lib = self.lib_of(placed)
        if not lib:
            return []
        t = transform_of(placed.angle, placed.mirror)
        out = []
        for (unit, style), pins in lib.pins.items():
            if unit not in (0, placed.unit) or style not in (0, placed.style):
                continue
            for number, x, y, angle, length, ptype in pins:
                dx, dy = _DIR[angle]
                root = apply(t, (x, -y))
                end = apply(t, (x + dx * length, -(y + dy * length)))
                out.append(
                    (number, (root[0] + placed.pos[0], root[1] + placed.pos[1]), (end[0] + placed.pos[0], end[1] + placed.pos[1]), ptype)
                )
        return out


# --------------------------------------------------------------------------------------------- the netlist
class Netlist:
    def __init__(self, path: Path) -> None:
        root = parse_sexpr(path.read_text(encoding="utf-8"))
        self.comps = []  # dict: ref, value, uuids, sheetpath
        for c in kids(kid(root, "components"), "comp"):
            sp = kid(c, "sheetpath")
            ts = kid(c, "tstamps")
            self.comps.append(
                {
                    "ref": kid(c, "ref")[1],
                    "value": (kid(c, "value") or [None, ""])[1],
                    "uuids": ts[1].split() if ts and len(ts) > 1 else [],
                    "sheetpath": kid(sp, "tstamps")[1] if sp else "/",
                }
            )
        self.nets: dict[str, list[tuple]] = {}  # name -> [(ref, pin, function, type)]
        for n in kids(kid(root, "nets"), "net"):
            name = kid(n, "name")[1]
            nodes = []
            for node in kids(n, "node"):
                nodes.append(
                    (
                        kid(node, "ref")[1],
                        kid(node, "pin")[1],
                        (kid(node, "pinfunction") or [None, ""])[1],
                        (kid(node, "pintype") or [None, ""])[1],
                    )
                )
            self.nets[name] = nodes
        self.net_of: dict[tuple[str, str], str] = {}
        self.type_of: dict[tuple[str, str], str] = {}
        self.func_of: dict[tuple[str, str], str] = {}
        self.pins_of_ref: dict[str, set[str]] = {}
        for name, nodes in self.nets.items():
            for ref, pin, func, ptype in nodes:
                self.net_of[(ref, pin)] = name
                self.type_of[(ref, pin)] = ptype
                self.func_of[(ref, pin)] = func
                self.pins_of_ref.setdefault(ref, set()).add(pin)
        self.by_uuid: dict[str, list[dict]] = {}
        for c in self.comps:
            for u in c["uuids"]:
                self.by_uuid.setdefault(u, []).append(c)
        self._power_cache: dict[str, bool] = {}

    def is_power(self, net: str) -> bool:
        """The plan's power net: a power_in or power_out pin, or a name on part 1's list (PowerNets.cpp)."""
        if net not in self._power_cache:
            nodes = self.nets[net]
            self._power_cache[net] = any(n[3] in ("power_in", "power_out") for n in nodes) or is_power_name(base_name(net))
        return self._power_cache[net]

    def is_ground(self, net: str) -> bool:
        b = base_name(net).upper()
        return "GND" in b or b in ("VSS", "EARTH", "0V")


_POWER_NAMES = {"GND", "GNDA", "GNDD", "GNDPWR", "Earth", "VCC", "VDD", "VEE", "VSS", "VBUS", "VBAT"}


def base_name(net: str) -> str:
    """KiCad's net name without its sheet path ("/sheet/NAME" -> "NAME")."""
    return net.rsplit("/", 1)[-1]


def is_power_name(name: str) -> bool:
    """schematic::IsPowerNetName: the 11 names, or sign, digits, 'V', digits (+3V3, -12V)."""
    return name in _POWER_NAMES or re.fullmatch(r"[+-]\d+V\d*", name) is not None


def ref_key(ref: str) -> list:
    return [int(p) if p.isdigit() else p for p in re.split(r"(\d+)", ref)]


# ------------------------------------------------------------------------------------------------ geometry
def on_segment(p: tuple[int, int], a: tuple[int, int], b: tuple[int, int]) -> bool:
    cross = (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0])
    if cross != 0:
        return False
    return min(a[0], b[0]) <= p[0] <= max(a[0], b[0]) and min(a[1], b[1]) <= p[1] <= max(a[1], b[1])


def crossings(wires: list, junctions: set) -> tuple[int, int]:
    """(crossings at inner points of both wires with no junction, crossings that have a junction)."""
    n_free = n_joined = 0
    boxes = [(min(a[0], b[0]), max(a[0], b[0]), min(a[1], b[1]), max(a[1], b[1])) for a, b in wires]
    order = sorted(range(len(wires)), key=lambda i: boxes[i][0])
    for oi, i in enumerate(order):
        a, b = wires[i]
        for j in order[oi + 1 :]:
            if boxes[j][0] > boxes[i][1]:
                break
            if boxes[j][2] > boxes[i][3] or boxes[j][3] < boxes[i][2]:
                continue
            c, d = wires[j]
            d1 = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
            d2 = (b[0] - a[0]) * (d[1] - a[1]) - (b[1] - a[1]) * (d[0] - a[0])
            d3 = (d[0] - c[0]) * (a[1] - c[1]) - (d[1] - c[1]) * (a[0] - c[0])
            d4 = (d[0] - c[0]) * (b[1] - c[1]) - (d[1] - c[1]) * (b[0] - c[0])
            if d1 * d2 < 0 and d3 * d4 < 0:  # a proper crossing: an inner point of both
                t = Fraction(d3, d3 - d4)
                point = (a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1]))
                if point in junctions:
                    n_joined += 1
                else:
                    n_free += 1
    return n_free, n_joined


class DSU:
    def __init__(self, n: int) -> None:
        self.p = list(range(n))

    def find(self, x: int) -> int:
        while self.p[x] != x:
            self.p[x] = self.p[self.p[x]]
            x = self.p[x]
        return x

    def union(self, a: int, b: int) -> None:
        self.p[self.find(a)] = self.find(b)


def wired_pieces(wires: list, junctions: list) -> tuple[DSU, dict]:
    """Wires joined by shared end points and by junctions (a junction joins every wire passing through it)."""
    dsu = DSU(len(wires))
    at_end: dict[tuple, list[int]] = {}
    for i, (a, b) in enumerate(wires):
        at_end.setdefault(a, []).append(i)
        at_end.setdefault(b, []).append(i)
    for ids in at_end.values():
        for k in ids[1:]:
            dsu.union(ids[0], k)
    for j in junctions:
        through = [i for i, (a, b) in enumerate(wires) if on_segment(j, a, b)]
        for k in through[1:]:
            dsu.union(through[0], k)
    return dsu, at_end


def floor_grid(v: int) -> int:
    return (v // GRID) * GRID


def ceil_grid(v: int) -> int:
    return -((-v) // GRID) * GRID


def gap(a: tuple, b: tuple) -> int:
    """The gap between two boxes: x gap plus y gap (0 where they overlap or touch)."""
    dx = max(0, max(a[0], b[0]) - min(a[2], b[2]))
    dy = max(0, max(a[1], b[1]) - min(a[3], b[3]))
    return dx + dy


# ------------------------------------------------------------------------------------------------ measuring
def instance_comps(sheet: Sheet, netlist: Netlist) -> tuple[dict[str, dict], dict]:
    """uuid -> the netlist component, for the first instance of this sheet (a sheet used many times)."""
    paths: dict[str, int] = {}
    for p in sheet.placed:
        for c in netlist.by_uuid.get(p.uuid, []):
            paths[c["sheetpath"]] = paths.get(c["sheetpath"], 0) + 1
    chosen = None
    if paths:
        best = max(paths.values())
        chosen = sorted(sp for sp, n in paths.items() if n == best)[0]
    mapping = {}
    for p in sheet.placed:
        for c in netlist.by_uuid.get(p.uuid, []):
            if c["sheetpath"] == chosen:
                mapping[p.uuid] = c
    # The netlist names only one symbol uuid per part. The other units of a multi-unit part are found through
    # the Reference text they share with it.
    by_ref_text = {p.ref_in_file: mapping[p.uuid] for p in sheet.placed if p.uuid in mapping}
    for p in sheet.placed:
        if p.uuid not in mapping and p.ref_in_file in by_ref_text and not p.ref_in_file.startswith("#"):
            mapping[p.uuid] = by_ref_text[p.ref_in_file]
    return mapping, {"instances": len(paths), "chosen_sheetpath": chosen}


def measure(sheet: Sheet, netlist: Netlist, want_detail: bool = False) -> dict:
    out: dict = {}
    mapping, inst = instance_comps(sheet, netlist)
    out.update(inst)

    # ---- the parts on this sheet (by reference), and the power symbols
    parts: dict[str, dict] = {}
    power_symbols = 0
    pwr_flags = 0
    not_in_netlist = []
    power_pin_points: list[tuple[int, int]] = []
    for p in sheet.placed:
        lib = sheet.lib_of(p)
        ref_file = p.ref_in_file
        if (lib and lib.is_power) or ref_file.startswith("#"):
            if "PWR_FLAG" in p.lib_id or p.props.get("Value", "") == "PWR_FLAG" or ref_file.startswith("#FLG"):
                pwr_flags += 1
            elif lib and lib.is_power:
                power_symbols += 1
            power_pin_points.extend(pt[1] for pt in sheet.pins_of(p))
            continue
        comp = mapping.get(p.uuid)
        if comp is None:
            not_in_netlist.append(ref_file)
            continue
        ref = comp["ref"]
        pins = sheet.pins_of(p)
        part = parts.setdefault(ref, {"value": comp["value"], "units": [], "sheet_pins": {}, "lib_id": p.lib_id})
        xs = [pt[1][0] for pt in pins] + [pt[2][0] for pt in pins] or [p.pos[0]]
        ys = [pt[1][1] for pt in pins] + [pt[2][1] for pt in pins] or [p.pos[1]]
        part["units"].append((floor_grid(min(xs)), floor_grid(min(ys)), ceil_grid(max(xs)), ceil_grid(max(ys))))
        for number, root, end, ptype in pins:
            part["sheet_pins"].setdefault(number, []).append(root)
    out["parts_not_in_netlist"] = len(not_in_netlist)
    out["parts_not_in_netlist_refs"] = not_in_netlist
    out["power_symbols"] = power_symbols
    out["pwr_flags"] = pwr_flags

    for ref, part in parts.items():
        part["pincount"] = len(netlist.pins_of_ref.get(ref, ()))
        # only the pins the netlist knows (a unit's pin the footprint-less netlist lacks is rare; counted)
        part["sheet_pin_nets"] = {
            num: netlist.net_of[(ref, num)] for num in part["sheet_pins"] if (ref, num) in netlist.net_of
        }
    out["pin_numbers_without_node"] = sum(
        1 for part in parts.values() for num in part["sheet_pins"] if (num not in part["sheet_pin_nets"])
    )

    # ---- signal nets on this sheet
    sheet_nets = {n for part in parts.values() for n in part["sheet_pin_nets"].values()}
    signal = sorted(n for n in sheet_nets if not netlist.is_power(n) and len(netlist.nets[n]) >= 2)
    signal_set = set(signal)
    n_sig = len(signal)
    out["signal_nets"] = n_sig
    out["power_nets_on_sheet"] = sum(1 for n in sheet_nets if netlist.is_power(n))
    symbol_names = {p.props.get("Value", "") for p in sheet.placed if (sheet.lib_of(p) and sheet.lib_of(p).is_power) and "PWR_FLAG" not in p.lib_id}
    out["signal_nets_named_like_a_power_symbol"] = sum(1 for n in signal if base_name(n) in symbol_names)  # shown only

    # ---- R1
    by_kind = {"label": 0, "global_label": 0, "hierarchical_label": 0}
    for kind, _, _ in sheet.labels:
        by_kind[kind] += 1
    n_labels = sum(by_kind.values())
    out["labels"] = n_labels
    out["labels_local"], out["labels_global"], out["labels_hier"] = (
        by_kind["label"],
        by_kind["global_label"],
        by_kind["hierarchical_label"],
    )
    out["R1"] = (n_labels / n_sig) if n_sig else None

    # ---- R2
    free, joined = crossings(sheet.wires, set(sheet.junctions))
    out["crossings"] = free
    out["crossings_with_junction"] = joined
    out["R2"] = (free / n_sig) if n_sig else None

    # ---- R3: wired pieces
    manh = lambda w: abs(w[0][0] - w[1][0]) + abs(w[0][1] - w[1][1])
    out["wires"] = len(sheet.wires)
    out["wires_diagonal"] = sum(1 for a, b in sheet.wires if a[0] != b[0] and a[1] != b[1])
    out["wire_len_mm"] = sum(manh(w) for w in sheet.wires) / U
    out["junctions"] = len(sheet.junctions)
    out["no_connects"] = sheet.no_connects
    out["buses"] = sheet.buses
    dsu, at_end = wired_pieces(sheet.wires, sheet.junctions)
    jset = set(sheet.junctions)
    piece_pins: dict[int, dict] = {}  # piece root -> {(ref, number): point}
    pin_on_wire_middle = 0
    for ref, part in parts.items():
        for number, points in part["sheet_pins"].items():
            for pt in points:
                ids = list(at_end.get(pt, ()))
                if not ids and pt in jset:
                    ids = [i for i, (a, b) in enumerate(sheet.wires) if on_segment(pt, a, b)]
                if ids:
                    piece_pins.setdefault(dsu.find(ids[0]), {})[(ref, number)] = pt
                elif any(on_segment(pt, a, b) for a, b in sheet.wires):
                    pin_on_wire_middle += 1
    out["pins_on_wire_middle_no_junction"] = pin_on_wire_middle
    piece_len: dict[int, int] = {}
    for i, w in enumerate(sheet.wires):
        r = dsu.find(i)
        piece_len[r] = piece_len.get(r, 0) + manh(w)
    pieces = {r: pins for r, pins in piece_pins.items() if len(pins) >= 2}
    num = sum(piece_len[r] for r in pieces)
    den = 0
    mixed_pieces = 0
    for r, pins in pieces.items():
        xs = [pt[0] for pt in pins.values()]
        ys = [pt[1] for pt in pins.values()]
        den += (max(xs) - min(xs)) + (max(ys) - min(ys))
        if len({netlist.net_of.get(k) for k in pins}) > 1:
            mixed_pieces += 1
    zero = [r for r, pins in pieces.items() if len({pt for pt in pins.values()}) == 1]
    out["wired_pieces_zero_box"] = len(zero)  # all pins on one point (pins touching, a stub to a label)
    num_x = sum(piece_len[r] for r in pieces if r not in zero)
    out["R3_without_zero_box"] = (num_x / den) if den else None  # shown, not judged
    out["wired_pieces"] = len(pieces)
    out["wired_pieces_mixed_nets"] = mixed_pieces  # a check: must be 0 (my geometry equals KiCad's joins)
    out["wire_in_pieces_mm"] = num / U
    out["hpwl_sum_mm"] = den / U
    out["R3"] = (num / den) if den else None

    # ---- shown numbers: bends per wired piece, wired share, power symbols per power pin, area
    corner_count: dict[tuple, list[int]] = {}
    for i, (a, b) in enumerate(sheet.wires):
        corner_count.setdefault(a, []).append(i)
        corner_count.setdefault(b, []).append(i)
    bends = 0
    for pt, ids in corner_count.items():
        if len(ids) == 2 and pt not in jset and dsu.find(ids[0]) in pieces:
            va, vb = [], []
            for i in ids:
                a, b = sheet.wires[i]
                other = b if a == pt else a
                va.append((other[0] - pt[0], other[1] - pt[1]))
            (ax, ay), (bx, by) = va
            if ax * by - ay * bx != 0 or ax * bx + ay * by > 0:  # not a straight run
                bends += 1
    out["bends"] = bends
    out["bends_per_piece"] = (bends / len(pieces)) if pieces else None
    sig_pins = [(ref, num) for ref, part in parts.items() for num, n in part["sheet_pin_nets"].items() if n in signal_set]
    wired = {k for pins in pieces.values() for k in pins}
    out["signal_pins"] = len(sig_pins)
    out["signal_pins_wired"] = sum(1 for k in sig_pins if k in wired)
    out["wired_share"] = (out["signal_pins_wired"] / len(sig_pins)) if sig_pins else None
    power_pins = sum(1 for part in parts.values() for n in part["sheet_pin_nets"].values() if netlist.is_power(n))
    out["power_pins"] = power_pins
    out["power_symbols_per_power_pin"] = (power_symbols / power_pins) if power_pins else None
    pts = [pt for w in sheet.wires for pt in w] + sheet.junctions + [p for _, p, _ in sheet.labels]
    for part in parts.values():
        for (x0, y0, x1, y1) in part["units"]:
            pts += [(x0, y0), (x1, y1)]
    for a, b in sheet.sheet_boxes:
        pts += [a, b]
    if pts:
        w = (max(p[0] for p in pts) - min(p[0] for p in pts)) / U
        h = (max(p[1] for p in pts) - min(p[1] for p in pts)) / U
        out["area_w_mm"], out["area_h_mm"], out["area_cm2"] = round(w, 1), round(h, 1), round(w * h / 100, 1)

    # ---- a check of the pin math: a connected pin must have something at its point
    here = set(pt for w in sheet.wires for pt in w) | {p for _, p, _ in sheet.labels} | set(sheet.junctions)
    here |= set(sheet.no_connect_points) | set(sheet.sheet_pin_points) | set(power_pin_points)
    count_at: dict[tuple, int] = {}
    for part in parts.values():
        for points in part["sheet_pins"].values():
            for pt in points:
                count_at[pt] = count_at.get(pt, 0) + 1
    missing = 0
    checked = 0
    for ref, part in parts.items():
        for number, points in part["sheet_pins"].items():
            net = part["sheet_pin_nets"].get(number)
            if net is None or len(netlist.nets[net]) < 2 or netlist.type_of.get((ref, number)) in ("power_in", "power_out"):
                continue  # (hidden power pins connect by name, with nothing at their point)
            for pt in points:
                checked += 1
                if not (pt in here or count_at[pt] > 1 or any(on_segment(pt, a, b) for a, b in sheet.wires)):
                    missing += 1
    out["check_pins_connected"] = checked
    out["check_pins_with_nothing_at_point"] = missing

    # ---- anchors, small parts, the group rule, R4
    def is_anchor(ref: str) -> bool:
        return parts[ref]["pincount"] >= 5 or re.fullmatch(r"[JP]\d+", ref) is not None

    anchors = sorted((r for r in parts if is_anchor(r)), key=ref_key)
    small = sorted((r for r in parts if not is_anchor(r) and parts[r]["pincount"] <= 4), key=ref_key)
    out["anchors"] = len(anchors)
    out["small_parts"] = len(small)
    out["parts"] = len(parts)

    def sheet_pins_on(ref: str, nets: set[str]) -> int:
        return sum(1 for n in parts[ref]["sheet_pin_nets"].values() if n in nets)

    def power_in_pins(ref: str, net: str) -> int:
        return sum(1 for num, n in parts[ref]["sheet_pin_nets"].items() if n == net and netlist.type_of.get((ref, num)) == "power_in")

    def rank(cands: list[tuple]) -> str:
        """Most first; the tie-breaks of rule 1: more pins on those nets, then the lower reference."""
        cands.sort(key=lambda c: (-c[0], -c[1], ref_key(c[2])))
        return cands[0][2]

    sig_nets_of = {r: {n for n in parts[r]["sheet_pin_nets"].values() if n in signal_set} for r in parts}
    group: dict[str, str | None] = {}
    rule_used: dict[str, int] = {}
    for s in small:  # rules 1 and 2
        cands = []
        for a in anchors:
            shared = sig_nets_of[s] & sig_nets_of[a]
            if shared:
                cands.append((len(shared), sheet_pins_on(a, shared), a))
        if cands:
            group[s], rule_used[s] = rank(cands), 1
            continue
        pins_nets = set(parts[s]["sheet_pin_nets"].values())
        gnd = [n for n in pins_nets if netlist.is_power(n) and netlist.is_ground(n)]
        pwr = sorted(n for n in pins_nets if netlist.is_power(n) and not netlist.is_ground(n))
        if gnd and pwr:
            # most power_in pins on that net; ties as in rule 1: more pins on that net, then the lower reference
            cands = [(power_in_pins(a, pwr[0]), sheet_pins_on(a, {pwr[0]}), a) for a in anchors if power_in_pins(a, pwr[0]) > 0]
            if cands:
                group[s], rule_used[s] = rank(cands), 2
                continue
        group[s] = None
    for s in small:  # rule 3 (one level: a part that has a group by 1 or 2)
        if group[s] is not None:
            continue
        mates = sorted((m for m in small if m != s and sig_nets_of[s] & sig_nets_of[m]), key=ref_key)
        for m in mates:
            if rule_used.get(m) in (1, 2):
                group[s], rule_used[s] = group[m], 3
                break
    grouped = [s for s in small if group[s] is not None]
    ungrouped = [s for s in small if group[s] is None]
    in_group = 0
    ties = 0
    too_far = 0
    not_nearest = 0
    near: dict[str, tuple[str, int]] = {}
    for s in grouped:
        gaps = []
        for a in anchors:
            g = min(gap(bs, ba) for bs in parts[s]["units"] for ba in parts[a]["units"])
            gaps.append((g, ref_key(a), a))
        gaps.sort()
        best = gaps[0]
        if len(gaps) > 1 and gaps[1][0] == best[0]:
            ties += 1
        near[s] = (best[2], best[0])
        group_gap = min(g for g, _, a in gaps if a == group[s])
        if best[2] != group[s]:
            not_nearest += 1
        elif group_gap > GROUP_RANGE:
            too_far += 1
        else:
            in_group += 1
    out["parts_with_group"] = len(grouped)
    out["parts_in_group"] = in_group
    out["parts_no_group"] = len(ungrouped)
    out["group_not_nearest"] = not_nearest
    out["group_too_far"] = too_far
    out["nearest_ties"] = ties
    out["R4"] = (100.0 * in_group / len(grouped)) if grouped else None  # percent

    # ---- the group rule, second form and third form (the plan: "The group rule, second form / third form").
    # They differ in rule 1 only: the second form breaks a tie (more pins in all, then the lower reference); the
    # third form gives the SET of every tied anchor. Shown beside the first form.
    forms: dict[str, tuple] = {}
    for suffix, tie_is_set in (("_v2", False), ("_v3", True)):
        groupf: dict[str, set[str] | None] = {}
        rulef: dict[str, int] = {}
        is_set: dict[str, bool] = {}
        for s in small:  # rules 1 and 2
            cands = []
            for a in anchors:
                shared = sig_nets_of[s] & sig_nets_of[a]
                if shared:
                    cands.append((len(shared), parts[a]["pincount"], a))
            if cands:
                if tie_is_set:
                    top = max(c[0] for c in cands)
                    groupf[s], rulef[s] = {c[2] for c in cands if c[0] == top}, 1
                    is_set[s] = True
                else:  # most shared nets; ties: more pins in all (the bigger part); then the lower reference
                    groupf[s], rulef[s], is_set[s] = {rank(cands)}, 1, False
                continue
            pins_nets = set(parts[s]["sheet_pin_nets"].values())
            rails = {n for n in pins_nets if netlist.is_power(n) and not netlist.is_ground(n)}
            if rails:  # a set: every anchor with a pin of any type on one of the rails; empty set = no group
                members = {a for a in anchors if any(n in rails for n in parts[a]["sheet_pin_nets"].values())}
                if members:
                    groupf[s], rulef[s], is_set[s] = members, 2, True
                    continue
            groupf[s] = None
        for s in small:  # rule 3: the group (anchor or set) of the first mate that has one by rule 1 or 2
            if groupf[s] is not None:
                continue
            mates = sorted((m for m in small if m != s and sig_nets_of[s] & sig_nets_of[m]), key=ref_key)
            for m in mates:
                if rulef.get(m) in (1, 2):
                    groupf[s], rulef[s], is_set[s] = groupf[m], 3, is_set[m]
                    break
        grouped_f = [x for x in small if groupf[x] is not None]
        in_f = ties_f = far_f = notnear_f = 0
        for x in grouped_f:
            gaps = sorted(
                (min(gap(bs, ba) for bs in parts[x]["units"] for ba in parts[a]["units"]), ref_key(a), a) for a in anchors
            )
            if len(gaps) > 1 and gaps[1][0] == gaps[0][0]:
                ties_f += 1
            best = gaps[0]
            if best[2] not in groupf[x]:
                notnear_f += 1
            elif best[0] > GROUP_RANGE:
                far_f += 1
            else:
                in_f += 1
        out["parts_with_group" + suffix] = len(grouped_f)
        out["parts_in_group" + suffix] = in_f
        out["parts_no_group" + suffix] = len(small) - len(grouped_f)
        out["group_not_nearest" + suffix] = notnear_f
        out["group_too_far" + suffix] = far_f
        out["nearest_ties" + suffix] = ties_f
        out["R4" + suffix] = (100.0 * in_f / len(grouped_f)) if grouped_f else None
        forms[suffix] = (groupf, rulef, is_set)

    detail = {"parts": parts, "group": group, "rule_used": rule_used, "anchors": anchors, "small": small, "signal": signal,
              "group_v2": forms["_v2"][0], "rule_used_v2": forms["_v2"][1], "is_set_v2": forms["_v2"][2],
              "group_v3": forms["_v3"][0], "rule_used_v3": forms["_v3"][1]}
    return (out, detail) if want_detail else out


# -------------------------------------------------------------------------------------- the table of sheets
# (project folder, root schematic, [sheets to measure]); "root" means the root file itself.
TABLE = [
    ("royalblue54L_feather", "RoyalBlue54L-Feather.kicad_sch", ["sch/nRF54L15.kicad_sch", "sch/nPM1300.kicad_sch", "sch/Debugger.kicad_sch"]),
    ("jetson-agx-thor-baseboard", "jetson-agx-thor-baseboard.kicad_sch", ["recovery_usb.kicad_sch", "sfp.kicad_sch", "level_shifter_x8.kicad_sch"]),
    ("tiny_tapeout", "tinytapeout-demo.kicad_sch", ["rp2040.kicad_sch"]),
    ("openair-max", "One-Air-Max.kicad_sch", ["Battery-Holder.kicad_sch", "Solar-Module.kicad_sch"]),
    ("ecc83", "ecc83-pp.kicad_sch", ["ecc83-pp.kicad_sch"]),
    ("multichannel", "multichannel_mixer.kicad_sch", ["channel_strip.kicad_sch", "multichannel_mixer.kicad_sch"]),
    ("complex_hierarchy", "complex_hierarchy.kicad_sch", ["complex_hierarchy.kicad_sch", "ampli_ht.kicad_sch"]),
    ("sonde xilinx", "sonde xilinx.kicad_sch", ["sonde xilinx.kicad_sch"]),
    ("interf_u", "interf_u.kicad_sch", ["interf_u.kicad_sch"]),
    ("kit-dev-coldfire-xilinx_5213", "kit-dev-coldfire-xilinx_5213.kicad_sch", ["xilinx.kicad_sch"]),
    ("cm5_minima", "CM5_MINIMA_3.kicad_sch", ["IO.kicad_sch", "PCIe-M2.kicad_sch", "CM5_MINIMA_3.kicad_sch"]),
]

REPO = Path(__file__).resolve().parents[3]
KICAD_CLI = os.environ.get("KICAD_CLI", str(REPO / "build" / "Release" / "kicad" / "kicad-cli"))


def kicad_env(work: Path) -> dict:
    env = dict(os.environ)
    env["KICAD_RUN_FROM_BUILD_DIR"] = "1"
    env["KICAD_CONFIG_HOME"] = str(work / "kicad-config")
    env["XDG_CONFIG_HOME"] = str(work / "kicad-config")
    env["HOME"] = str(work / "home")
    (work / "home").mkdir(parents=True, exist_ok=True)
    (work / "kicad-config").mkdir(parents=True, exist_ok=True)
    return env


def copy_project(src: Path, dst: Path) -> None:
    """Copy only what the netlist needs: schematics, the project file, the symbol table. No fp-lib-table
    (so no pin is dropped by a footprint pad map: M8b-1's rule L2)."""
    if dst.exists():
        shutil.rmtree(dst)
    for f in sorted(src.rglob("*")):
        if f.is_file() and (f.suffix in (".kicad_sch", ".kicad_pro") or f.name == "sym-lib-table"):
            target = dst / f.relative_to(src)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(f, target)


def run_cli(args: list[str], work: Path, cwd: Path) -> subprocess.CompletedProcess:
    return subprocess.run([KICAD_CLI, *args], cwd=cwd, env=kicad_env(work), capture_output=True, text=True, timeout=600)


def export_netlist(root_sch: Path, out_net: Path, work: Path) -> tuple[bool, str]:
    r = run_cli(["sch", "export", "netlist", "--format", "kicadsexpr", "-o", str(out_net), str(root_sch)], work, root_sch.parent)
    ok = r.returncode == 0 and out_net.exists()
    return ok, (r.stdout + r.stderr).strip()[-400:]


def stats_of(values: list[float]) -> dict:
    if not values:
        return {"n": 0, "q1": None, "median": None, "q3": None}
    q = statistics.quantiles(values, n=4, method="inclusive") if len(values) > 1 else [values[0]] * 3
    return {"n": len(values), "q1": q[0], "median": statistics.median(values), "q3": q[2], "min": min(values), "max": max(values)}


def bar_of(stats: dict) -> dict:
    """D3: R1 <= median x 1.25; R2 <= median x 1.25 + 0.05; R3 <= median x 1.25; R4 >= median - 10 points."""
    return {
        "R1": stats["R1"]["median"] * 1.25,
        "R2": stats["R2"]["median"] * 1.25 + 0.05,
        "R3": stats["R3"]["median"] * 1.25,
        "R4": stats["R4"]["median"] - 10.0,
    }


def cmd_all(args: argparse.Namespace) -> int:
    demos = Path(args.demos)
    out = Path(args.out).resolve()
    work = Path(args.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    results = []
    errors = []
    for project, root_name, sheets in TABLE:
        src = demos / project
        dst = work / "projects" / project
        copy_project(src, dst)
        net_path = work / "netlists" / (project + ".net")
        net_path.parent.mkdir(parents=True, exist_ok=True)
        ok, msg = export_netlist(dst / root_name, net_path, work)
        netlist = None
        if not ok:
            errors.append({"project": project, "sheet": "(netlist)", "error": "netlist export failed: " + msg})
        else:
            try:
                netlist = Netlist(net_path)
            except Exception as e:  # noqa: BLE001 - a script error is reported, never hidden
                errors.append({"project": project, "sheet": "(netlist)", "error": f"netlist read failed: {e!r}"})
        for sheet_file in sheets:
            name = Path(sheet_file).stem
            if netlist is None:
                errors.append({"project": project, "sheet": name, "error": "no netlist"})
                continue
            try:
                sh = Sheet(dst / sheet_file)
                res = measure(sh, netlist)
                res.update({"project": project, "sheet": name, "file_version": sh.version})
                results.append(res)
            except Exception as e:  # noqa: BLE001
                import traceback

                errors.append({"project": project, "sheet": name, "error": repr(e), "trace": traceback.format_exc()[-600:]})
    # the generated sheet of the layout spike (a free extra point; not in the set)
    extra = []
    gen = Path(args.generated)
    if gen.exists():
        gdir = work / "projects" / "_generated"
        if gdir.exists():
            shutil.rmtree(gdir)
        gdir.mkdir(parents=True)
        shutil.copyfile(gen, gdir / gen.name)
        net_path = work / "netlists" / "_generated.net"
        ok, msg = export_netlist(gdir / gen.name, net_path, work)
        if ok:
            res = measure(Sheet(gdir / gen.name), Netlist(net_path))
            res.update({"project": "(layout spike)", "sheet": gen.stem})
            extra.append(res)
        else:
            errors.append({"project": "(layout spike)", "sheet": gen.stem, "error": msg})
    stats = {k: stats_of([r[k] for r in results if r[k] is not None]) for k in ("R1", "R2", "R3", "R4")}
    d1 = {
        "sheets_measured": len(results),
        "projects": len({r["project"] for r in results}),
        "errors": errors,
    }
    stats2 = stats_of([r["R4_v2"] for r in results if r["R4_v2"] is not None])
    stats3 = stats_of([r["R4_v3"] for r in results if r["R4_v3"] is not None])
    doc = {"d2_R4_third_form": stats3, "d3_bar_R4_third_form": stats3["median"] - 10.0 if stats3["n"] else None,
           "d2_R4_second_form": stats2, "d3_bar_R4_second_form": stats2["median"] - 10.0 if stats2["n"] else None,
           "kicad_cli": KICAD_CLI, "d1": d1, "d2": stats, "d3_bar": bar_of(stats) if all(stats[k]["n"] for k in stats) else None, "sheets": results, "extra": extra}
    out.mkdir(parents=True, exist_ok=True)
    (out / "results.json").write_text(json.dumps(doc, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    print(json.dumps({"d1": d1, "d2": stats, "d3_bar": doc["d3_bar"]}, indent=1))
    return 0


S4_SHEETS = [
    ("jetson-agx-thor-baseboard", "recovery_usb.kicad_sch", "recovery_usb"),
    ("royalblue54L_feather", "sch/nRF54L15.kicad_sch", "nRF54L15"),
    ("tiny_tapeout", "rp2040.kicad_sch", "rp2040"),  # the third blind sheet
    ("royalblue54L_feather", "sch/Debugger.kicad_sch", "Debugger"),  # the fourth blind sheet (third form only)
]


def cmd_s4(args: argparse.Namespace) -> int:
    """Files for the lead's blind marking (decision line D5). The parts list says nothing about groups. The
    rule's answer goes to its own file and is never printed."""
    work = Path(args.work).resolve()
    out = Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    for project, sheet_file, name in S4_SHEETS:
        sheet = Sheet(work / "projects" / project / sheet_file)
        netlist = Netlist(work / "netlists" / (project + ".net"))
        res, detail = measure(sheet, netlist, want_detail=True)
        parts = detail["parts"]

        def pin_text(ref: str) -> str:
            rows = []
            for number in sorted(parts[ref]["sheet_pin_nets"], key=lambda n: (len(n), n)):
                func = netlist.func_of.get((ref, number), "")
                rows.append(f"{number}{' (' + func + ')' if func and func != '~' else ''}: {parts[ref]['sheet_pin_nets'][number]}")
            return "; ".join(rows)

        lines = [f"# {name}: anchors and small parts", "",
                 "Anchor: a part with 5 or more pins, or a connector (J or P and digits). Small part: at most 4 pins.",
                 "Nets are KiCad's own names from its netlist (a path prefix such as /Sheet/ is the sheet it is local to).", "",
                 "## Anchors", "", "| Reference | Value |", "|---|---|"]
        lines += [f"| {r} | {parts[r]['value']} |" for r in detail["anchors"]]
        lines += ["", "## Small parts", "", "| Reference | Value | Pins: number (function): net |", "|---|---|---|"]
        lines += [f"| {r} | {parts[r]['value']} | {pin_text(r)} |" for r in detail["small"]]
        (out / f"{name}-parts.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
        if name in ("recovery_usb", "nRF54L15"):  # the first form's answer exists for the first two sheets only
            answer = {r: {"group_anchor": detail["group"][r], "rule": detail["rule_used"].get(r)} for r in detail["small"]}
            (out / f"{name}-rule-answer.json").write_text(json.dumps(answer, indent=1, sort_keys=True) + "\n", encoding="utf-8")
        answer3 = {
            r: {"group": sorted(detail["group_v3"][r] or [], key=ref_key), "rule": detail["rule_used_v3"].get(r)}
            for r in detail["small"]
        }
        (out / f"{name}-rule-answer-v3.json").write_text(json.dumps(answer3, indent=1, sort_keys=True) + "\n", encoding="utf-8")
        if name == "Debugger":
            continue  # the fourth sheet has the third form's answer only
        g2 = detail["group_v2"]
        answer2 = {}
        for r in detail["small"]:
            grp = detail["group_v2"][r]
            if grp is None:
                value = None
            elif detail["is_set_v2"][r]:
                value = sorted(grp, key=ref_key)  # a set: a list of anchors
            else:
                value = next(iter(grp))
            answer2[r] = {"group": value, "rule": detail["rule_used_v2"].get(r)}
        (out / f"{name}-rule-answer-v2.json").write_text(json.dumps(answer2, indent=1, sort_keys=True) + "\n", encoding="utf-8")
        print(f"{name}: {len(detail['anchors'])} anchors, {len(detail['small'])} small parts written")
    return 0


def _f(v, nd=3):
    return "-" if v is None else f"{v:.{nd}f}"


def cmd_table(args: argparse.Namespace) -> int:
    """Markdown tables of results.json, for the note."""
    doc = json.loads(Path(args.results).read_text(encoding="utf-8"))
    rows = doc["sheets"] + doc["extra"]
    o = ["| Project | Sheet | Parts | R1 | R2 | R3 | R4 (%) |", "|---|---|---|---|---|---|---|"]
    for r in rows:
        o.append(f"| {r['project']} | {r['sheet']} | {r['parts']} | {_f(r['R1'])} | {_f(r['R2'])} | {_f(r['R3'])} | {_f(r['R4'], 1)} |")
    o += ["", "| Sheet | Signal nets | Labels (local / global / hier) | Crossings | Wire (m) | Wired pieces | Wire in pieces (mm) | HPWL sum (mm) | Anchors | Small | With group | In group | No group |", "|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for r in rows:
        o.append(f"| {r['sheet']} | {r['signal_nets']} | {r['labels']} ({r['labels_local']} / {r['labels_global']} / {r['labels_hier']}) | {r['crossings']} | {r['wire_len_mm'] / 1000:.2f} | {r['wired_pieces']} | {r['wire_in_pieces_mm']:.1f} | {r['hpwl_sum_mm']:.1f} | {r['anchors']} | {r['small_parts']} | {r['parts_with_group']} | {r['parts_in_group']} | {r['parts_no_group']} |")
    o += ["", "| Sheet | Junctions | Bends per wired piece | Power symbols per power pin | Wired share | Area (mm) | Parts with no group | R3 without zero-box pieces |", "|---|---|---|---|---|---|---|---|"]
    for r in rows:
        o.append(f"| {r['sheet']} | {r['junctions']} | {_f(r['bends_per_piece'], 2)} | {_f(r['power_symbols_per_power_pin'], 2)} | {_f(r['wired_share'], 2)} | {r.get('area_w_mm', '-')} x {r.get('area_h_mm', '-')} | {r['parts_no_group']} | {_f(r['R3_without_zero_box'])} |")
    o += ["", "| Metric | n | Q1 | Median | Q3 | Min | Max | Bar (D3) |", "|---|---|---|---|---|---|---|---|"]
    for k in ("R1", "R2", "R3", "R4"):
        st = doc["d2"][k]
        o.append(f"| {k} | {st['n']} | {_f(st['q1'])} | {_f(st['median'])} | {_f(st['q3'])} | {_f(st['min'])} | {_f(st['max'])} | {_f(doc['d3_bar'][k])} |")
    o += ["", "| Sheet | Small parts | R4 first form (%) | R4 second form (%) | R4 third form (%) | Third form: with group / in group / no group |", "|---|---|---|---|---|---|"]
    for r in rows:
        o.append(f"| {r['sheet']} | {r['small_parts']} | {_f(r['R4'], 1)} | {_f(r['R4_v2'], 1)} | {_f(r['R4_v3'], 1)} | {r['parts_with_group_v3']} / {r['parts_in_group_v3']} / {r['parts_no_group_v3']} |")
    o += ["", "| R4 | n | Q1 | Median | Q3 | Min | Max | Bar |", "|---|---|---|---|---|---|---|---|"]
    for label, key, bar in (("first form", "d2", None), ("second form", "d2_R4_second_form", "d3_bar_R4_second_form"), ("third form", "d2_R4_third_form", "d3_bar_R4_third_form")):
        st = doc["d2"]["R4"] if key == "d2" else doc[key]
        b = doc["d3_bar"]["R4"] if bar is None else doc[bar]
        o.append(f"| {label} | {st['n']} | {_f(st['q1'], 2)} | {_f(st['median'], 2)} | {_f(st['q3'], 2)} | {_f(st['min'], 2)} | {_f(st['max'], 2)} | {_f(b, 2)} |")
    print("\n".join(o))
    return 0


def cmd_one(args: argparse.Namespace) -> int:
    res, detail = measure(Sheet(Path(args.sheet)), Netlist(Path(args.netlist)), want_detail=True)
    print(json.dumps(res, indent=1, sort_keys=True))
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("all")
    a.add_argument("--demos", default=str(REPO / "third_party" / "kicad" / "demos"))
    a.add_argument("--generated", default=str(Path(__file__).parent.parent / "schematic-layout-spike" / "generated-recovery-usb.kicad_sch"))
    a.add_argument("--out", required=True)
    a.add_argument("--work", required=True)
    a.set_defaults(fn=cmd_all)
    f = sub.add_parser("s4")
    f.add_argument("--work", required=True)
    f.add_argument("--out", required=True)
    f.set_defaults(fn=cmd_s4)
    t = sub.add_parser("table")
    t.add_argument("results")
    t.set_defaults(fn=cmd_table)
    o = sub.add_parser("one")
    o.add_argument("sheet")
    o.add_argument("netlist")
    o.set_defaults(fn=cmd_one)
    ns = ap.parse_args()
    return ns.fn(ns)


if __name__ == "__main__":
    sys.exit(main())
