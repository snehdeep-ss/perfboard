"""Layout spike: draw one Jetson schematic sheet from its netlist, with automatic placement.

Inputs: the original sheet (for the real symbols and each part's fields, NOT its placement or wiring) and
the reference netlist from the board (refnet.py JSON). Output: a standalone .kicad_sch.
Usage: python3 schgen.py <original.kicad_sch> <refnet.json> <sheetfile name> <out.kicad_sch>
Spike code (2026-10-15), not maintained: see docs/research/schematic-layout-spike.md.
"""
import json
import math
import re
import sys
import uuid as uuidlib
from collections import defaultdict
from pathlib import Path

GRID = 2.54


# ---------------------------------------------------------------- s-expressions
def parse(text):
    tokens = re.findall(r'"(?:[^"\\]|\\.)*"|\(|\)|[^\s()]+', text)
    stack = [[]]
    for t in tokens:
        if t == "(":
            stack.append([])
        elif t == ")":
            node = stack.pop()
            stack[-1].append(node)
        else:
            stack[-1].append(t)
    return stack[0][0]


def dump(node, depth=0):
    if not isinstance(node, list):
        return node
    if all(not isinstance(x, list) for x in node):
        return "(" + " ".join(node) + ")"
    pad = "\t" * (depth + 1)
    head = [x for x in node if not isinstance(x, list)]
    out = "(" + " ".join(head)
    for x in node:
        if isinstance(x, list):
            out += "\n" + pad + dump(x, depth + 1)
    return out + "\n" + "\t" * depth + ")"


def q(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def uq(s):
    return s[1:-1].replace('\\"', '"').replace("\\\\", "\\") if s.startswith('"') else s


def find(node, name):
    return [x for x in node if isinstance(x, list) and x and x[0] == name]


def first(node, name):
    r = find(node, name)
    return r[0] if r else None


def new_uuid():
    return q(str(uuidlib.uuid4()))


def snap(v):
    return round(v / 1.27) * 1.27


def fmt(v):
    v = round(v, 4)
    return str(int(v)) if v == int(v) else f"{v:.4f}".rstrip("0")


# ---------------------------------------------------------------- inputs
orig_path, ref_path, sheetfile, out_path = sys.argv[1:5]
orig = parse(Path(orig_path).read_text(encoding="utf-8"))
lib_symbols = first(orig, "lib_symbols")
libs = {uq(s[1]): s for s in find(lib_symbols, "symbol")}

instances = {}  # ref -> original instance node (parts only; power symbols are made anew)
power_templates = {}
for s in find(orig, "symbol"):
    lib_id = uq(first(s, "lib_id")[1])
    ref = next(uq(p[2]) for p in find(s, "property") if uq(p[1]) == "Reference")
    if ref.startswith("#"):
        power_templates.setdefault(lib_id, s)
        continue
    instances[ref] = s

ref = [p for p in json.load(open(ref_path)) if p["sheet"] == sheetfile and p["ref"]]
pad_net = {p["ref"]: {pad: (ns[0] if ns else "") for pad, ns in p["pads"].items()} for p in ref}
net_members = defaultdict(list)
for r, pads in pad_net.items():
    for pad, n in pads.items():
        if n and not n.startswith("unconnected-"):
            net_members[n].append((r, pad))

POWER = {"GND": "antmicropower:GND", "+5V": "antmicropower:+5V", "+3V3": "antmicropower:+3V3"}


def is_power(net):
    return net in POWER


def label_name(net):
    n = net.split("/")[-1] if net.startswith("/") else net
    if n.startswith("Net-("):
        n = "N_" + re.sub(r"[^A-Za-z0-9]+", "_", n[5:-1]).strip("_")
    return n


# ---------------------------------------------------------------- symbol geometry
def lib_pins(lib_id, unit):
    """Pins of one unit: {number: (x, y, angle)} in library coordinates (y up)."""
    sym = libs[lib_id]
    name = uq(sym[1]).split(":")[-1]
    pins = {}
    for sub in find(sym, "symbol"):
        m = re.match(r'"?' + re.escape(name) + r"_(\d+)_(\d+)", sub[1])
        if not m or int(m.group(1)) not in (0, unit):
            continue
        for p in find(sub, "pin"):
            at = first(p, "at")
            num = uq(first(p, "number")[1])
            pins[num] = (float(at[1]), float(at[2]), float(at[3]))
    return pins


def rot(vx, vy, deg):
    """Library vector -> screen vector for a symbol turned by `deg` (KiCad: counter-clockwise on screen)."""
    sx, sy = vx, -vy
    c, s = round(math.cos(math.radians(deg))), round(math.sin(math.radians(deg)))
    return sx * c + sy * s, -sx * s + sy * c


def pin_world(lib_id, unit, at, deg):
    out = {}
    for num, (px, py, ang) in lib_pins(lib_id, unit).items():
        ox, oy = rot(px, py, deg)
        dx, dy = rot(math.cos(math.radians(ang)), math.sin(math.radians(ang)), deg)
        out[num] = ((at[0] + ox, at[1] + oy), (-round(dx), -round(dy)))  # end point, outward direction
    return out


def body_box(lib_id, unit, deg):
    """Box around a symbol's pins and graphics, relative to its origin (screen coordinates)."""
    pts = []
    for num, (px, py, ang) in lib_pins(lib_id, unit).items():
        pts.append(rot(px, py, deg))
    sym = libs[lib_id]
    for sub in find(sym, "symbol"):
        for kind in ("rectangle",):
            for r in find(sub, kind):
                for key in ("start", "end"):
                    p = first(r, key)
                    pts.append(rot(float(p[1]), float(p[2]), deg))
    xs = [p[0] for p in pts] or [0]
    ys = [p[1] for p in pts] or [0]
    return min(xs), min(ys), max(xs), max(ys)


# ---------------------------------------------------------------- layout
parts = {}
for r, node in instances.items():
    if r not in pad_net:
        continue
    lib_id = uq(first(node, "lib_id")[1])
    unit = int(first(node, "unit")[1])
    parts[r] = {"lib": lib_id, "unit": unit, "node": node, "npins": len(lib_pins(lib_id, unit))}

big = [r for r, p in parts.items() if p["npins"] >= 5]
small = [r for r in parts if r not in big]


def shared(a, b):
    na = {n for n in pad_net[a].values() if n and not is_power(n) and not n.startswith("unconnected-")}
    nb = {n for n in pad_net[b].values() if n and not is_power(n)}
    return na & nb


# Order the big parts by signal flow: start at the connector, then the most strongly connected next.
start = next((r for r in big if r.startswith("J")), big[0])
order = [start]
while len(order) < len(big):
    rest = [r for r in big if r not in order]
    order.append(max(rest, key=lambda r: (sum(len(shared(r, o)) for o in order), -big.index(r))))

# Each small part's host: the big part (and pin) it shares a signal net with.
host = {}
for s in small:
    best = None
    for b in order:
        common = shared(s, b)
        if common and (best is None or len(common) > best[1]):
            best = (b, len(common), sorted(common)[0])
    if best:
        host[s] = (best[0], best[2])

items = []  # emitted s-expressions
occupied = []  # boxes (x0, y0, x1, y1) already used
placed = {}  # ref -> (at, deg)
wired = set()  # (ref, pad) whose end already has a wire / label / flag
pwr_count = [0]


def overlaps(box):
    return any(not (box[2] <= o[0] or box[0] >= o[2] or box[3] <= o[1] or box[1] >= o[3]) for o in occupied)


def wire(a, b):
    items.append(["wire", ["pts", ["xy", fmt(a[0]), fmt(a[1])], ["xy", fmt(b[0]), fmt(b[1])]],
                  ["stroke", ["width", "0"], ["type", "default"]], ["uuid", new_uuid()]])


def label(name, at, direction):
    ang = {(1, 0): 0, (-1, 0): 180, (0, -1): 90, (0, 1): 270}[direction]
    just = "left" if ang in (0, 90) else "right"
    items.append(["label", q(name), ["at", fmt(at[0]), fmt(at[1]), str(ang)],
                  ["effects", ["font", ["size", "1.27", "1.27"]], ["justify", just, "bottom"]], ["uuid", new_uuid()]])
    w = 1.0 * len(name) + 1
    dx, dy = direction
    x1, y1 = at[0] + dx * w, at[1] + dy * w
    occupied.append((min(at[0], x1) - 0.6, min(at[1], y1) - 0.8, max(at[0], x1) + 0.6, max(at[1], y1) + 0.8))


def power_symbol(net, at, direction):
    lib_id = POWER[net]
    tmpl = power_templates.get(lib_id)
    default = (0, 1) if net == "GND" else (0, -1)
    deg = next(d for d in (0, 90, 180, 270) if tuple(round(v) for v in rot(default[0], -default[1], d)) == direction)
    pwr_count[0] += 1
    node = [x for x in tmpl if not (isinstance(x, list) and x[0] in ("at", "uuid", "instances", "pin", "mirror"))]
    node = [list(x) if isinstance(x, list) else x for x in node]
    node.insert(2, ["at", fmt(at[0]), fmt(at[1]), str(deg)])
    node.append(["uuid", new_uuid()])
    for p in find(node, "property"):
        p[3:4] = [["at", fmt(at[0]), fmt(at[1]), "0"]] if first(p, "at") else []
        p[:] = [x for x in p if not (isinstance(x, list) and x[0] == "at")]
        p.insert(3, ["at", fmt(at[0]), fmt(at[1]), "0"])
        if uq(p[1]) == "Reference":
            p[2] = q(f"#PWR{pwr_count[0]:04d}")
    node.append(["pin", '"1"', ["uuid", new_uuid()]])
    node.append(["instances", ["project", q(PROJECT), ["path", q("/" + ROOT), ["reference", q(f"#PWR{pwr_count[0]:04d}")], ["unit", "1"]]]])
    items.append(node)


def place_symbol(r, at, deg):
    p = parts[r]
    node = [x for x in p["node"] if not (isinstance(x, list) and x[0] in ("at", "mirror", "instances"))]
    node.insert(2, ["at", fmt(at[0]), fmt(at[1]), str(deg)])
    ox, oy = float(first(p["node"], "at")[1]), float(first(p["node"], "at")[2])
    for prop in find(node, "property"):
        a = first(prop, "at")
        if a:
            # keep each field where it was relative to the symbol, then put Reference/Value just above
            a[1], a[2], a[3] = fmt(at[0] + float(a[1]) - ox), fmt(at[1] + float(a[2]) - oy), "0"
    bx = body_box(p["lib"], p["unit"], deg)
    vis = [x for x in find(node, "property") if uq(x[1]) in ("Reference", "Value", "MPN") and not any(
        isinstance(e, list) and e[0] == "effects" and first(e, "hide") for e in x)]
    for i, prop in enumerate(reversed(vis)):
        a = first(prop, "at")
        a[1], a[2] = fmt(at[0] + bx[0]), fmt(at[1] + bx[1] - 1.27 - 2.54 * i)
        for e in find(prop, "effects"):
            e[:] = [x for x in e if not (isinstance(x, list) and x[0] == "justify")] + [["justify", "left", "bottom"]]
    if vis:
        occupied.append((at[0] + bx[0] - 0.5, at[1] + bx[1] - 1.27 - 2.54 * len(vis) - 0.5,
                         at[0] + bx[0] + 1.3 * max(len(uq(v[2])) for v in vis), at[1] + bx[1]))
    node.append(["instances", ["project", q(PROJECT), ["path", q("/" + ROOT), ["reference", q(r)], ["unit", str(p["unit"])]]]])
    items.append(node)
    placed[r] = (at, deg)
    occupied.append((at[0] + bx[0] - 1.27, at[1] + bx[1] - 1.27, at[0] + bx[2] + 1.27, at[1] + bx[3] + 1.27))


def end_connect(r, pad, end, out):
    """Finish a pin end that has no direct wire: label, power symbol or no-connect flag."""
    net = pad_net[r].get(pad, "")
    if (r, pad) in wired:
        return
    wired.add((r, pad))
    if not net or net.startswith("unconnected-"):
        items.append(["no_connect", ["at", fmt(end[0]), fmt(end[1])], ["uuid", new_uuid()]])
        return
    stub = (end[0] + out[0] * GRID, end[1] + out[1] * GRID)
    wire(end, stub)
    if is_power(net):
        power_symbol(net, stub, out)
    else:
        label(label_name(net), stub, out)


PROJECT = Path(out_path).stem
ROOT = str(uuidlib.uuid4())

# 1. big parts in one row, wide gaps for their small parts and labels
ROW_WIDTH = float(__import__("os").environ.get("ROW_WIDTH", "400"))
x, row_y, row_h = 25.4, 25.4, 0.0
for r in order:
    p = parts[r]
    bx = body_box(p["lib"], p["unit"], 0)
    margin = 45.72
    w = (bx[2] - bx[0]) + 2 * margin
    if x > 25.4 and x + w > ROW_WIDTH:  # wrap to the next row
        x, row_y, row_h = 25.4, row_y + row_h, 0.0
    h = (bx[3] - bx[1]) + 2 * 30.48
    at = (snap(x + margin - bx[0]), snap(row_y + 30.48 - bx[1]))
    place_symbol(r, at, 0)
    x += w
    row_h = max(row_h, h)

# reserve the stub in front of every big-part pin, so no small part, wire or label lands on it
stub_box = {}
for b in order:
    at, deg = placed[b]
    for pad, (end, out) in pin_world(parts[b]["lib"], parts[b]["unit"], at, deg).items():
        x1, y1 = end[0] + out[0] * 2 * GRID, end[1] + out[1] * 2 * GRID
        stub_box[(b, pad)] = (min(end[0], x1) - 0.5, min(end[1], y1) - 0.5, max(end[0], x1) + 0.5, max(end[1], y1) + 0.5)
occupied.extend(stub_box.values())

# 2. small parts: inline on their host pin when the spot is free, else in a free spot near the host
def try_inline(s, b, net):
    hb_at, hb_deg = placed[b]
    pins = pin_world(parts[b]["lib"], parts[b]["unit"], hb_at, hb_deg)
    for pad, (end, out) in sorted(pins.items()):
        if pad_net[b].get(pad) != net or (b, pad) in wired:
            continue
        spins = lib_pins(parts[s]["lib"], parts[s]["unit"])
        near = next(pd for pd in spins if pad_net[s].get(pd) == net)
        for deg in (0, 90, 180, 270):
            for gap in (5.08, 10.16, 15.24):
                trial = pin_world(parts[s]["lib"], parts[s]["unit"], (0, 0), deg)
                ne, _ = trial[near]
                at = (snap(end[0] + out[0] * gap - ne[0]), snap(end[1] + out[1] * gap - ne[1]))
                w = pin_world(parts[s]["lib"], parts[s]["unit"], at, deg)
                far = [pd for pd in w if pd != near]
                # the far pin(s) must point further outward than the near pin
                if any((w[pd][0][0] - w[near][0][0]) * out[0] + (w[pd][0][1] - w[near][0][1]) * out[1] <= 0 for pd in far):
                    continue
                bx = body_box(parts[s]["lib"], parts[s]["unit"], deg)
                box = (at[0] + bx[0] - 1.27, at[1] + bx[1] - 1.27, at[0] + bx[2] + 1.27, at[1] + bx[3] + 1.27)
                own = stub_box[(b, pad)]
                path = (min(end[0], w[near][0][0]) - 0.5, min(end[1], w[near][0][1]) - 0.5,
                        max(end[0], w[near][0][0]) + 0.5, max(end[1], w[near][0][1]) + 0.5)
                occupied.remove(own)
                hit = overlaps(box) or overlaps(path)
                occupied.append(own)
                if hit:
                    continue
                place_symbol(s, at, deg)
                occupied.append(path)
                if len(net_members[net]) > 2 or is_power(net):
                    # the net goes on beyond this pair: name it on the wire, so the rest joins it
                    mid = (snap(end[0] + out[0] * GRID), snap(end[1] + out[1] * GRID))
                    wire(end, mid)
                    wire(mid, w[near][0])
                    if is_power(net):
                        power_symbol(net, mid, (out[1], -out[0]) if out[0] else (1, 0))
                    else:
                        label(label_name(net), mid, (1, 0) if out[1] else out)
                else:
                    wire(end, w[near][0])
                wired.add((b, pad))
                wired.add((s, near))
                return True
    return False


def place_free(s, near_xy):
    for radius in range(1, 60):
        for dx in range(-radius, radius + 1):
            for dy in (-radius, radius):
                for deg in (0, 90):
                    at = (snap(near_xy[0] + dx * 5.08), snap(near_xy[1] + dy * 5.08))
                    bx = body_box(parts[s]["lib"], parts[s]["unit"], deg)
                    # room for labels on both ends
                    box = (at[0] + bx[0] - 12, at[1] + bx[1] - 4, at[0] + bx[2] + 12, at[1] + bx[3] + 4)
                    if not overlaps(box):
                        place_symbol(s, at, deg)
                        occupied.append(box)
                        return


for s in sorted(small, key=lambda s: (s not in host, s)):
    if s in host and try_inline(s, *host[s]):
        continue
    anchor = placed[host[s][0]][0] if s in host else (50.8, 200)
    place_free(s, (anchor[0], anchor[1]))

# 3. every remaining pin end: label, power symbol or no-connect flag
for r, (at, deg) in placed.items():
    for pad, (end, out) in pin_world(parts[r]["lib"], parts[r]["unit"], at, deg).items():
        end_connect(r, pad, end, out)

# ---------------------------------------------------------------- write
xs = [b[0] for b in occupied] + [b[2] for b in occupied]
ys = [b[1] for b in occupied] + [b[3] for b in occupied]
shift = (snap(25.4 - min(xs)), snap(25.4 - min(ys)))


def move(node):
    for x in node:
        if isinstance(x, list):
            if x and x[0] in ("at", "xy") and len(x) >= 3:
                x[1], x[2] = fmt(float(x[1]) + shift[0]), fmt(float(x[2]) + shift[1])
            else:
                move(x)


for it in items:
    move(it)
xs = [v + shift[0] for v in xs]
ys = [v + shift[1] for v in ys]
doc = ["kicad_sch", ["version", "20250114"], ["generator", '"eeschema"'], ["generator_version", '"9.0"'],
       ["uuid", q(ROOT)], ["paper", '"User"', fmt(max(xs) + 30), fmt(max(ys) + 30)], lib_symbols]
doc += items
doc.append(["sheet_instances", ["path", '"/"', ["page", '"1"']]])
doc.append(["embedded_fonts", "no"])
Path(out_path).write_text(dump(doc) + "\n", encoding="utf-8")
print(f"{len(parts)} parts ({len(big)} big, {len(small)} small, {sum(1 for s in small if s in host)} with a host); "
      f"{sum(1 for i in items if i[0]=='wire')} wires, {sum(1 for i in items if i[0]=='label')} labels, "
      f"{pwr_count[0]} power symbols, {sum(1 for i in items if i[0]=='no_connect')} no-connects; "
      f"sheet {max(xs):.0f} x {max(ys):.0f} mm")
