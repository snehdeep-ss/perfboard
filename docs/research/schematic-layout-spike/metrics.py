"""Readability numbers for a .kicad_sch: wires, total wire length, wire crossings (two wires crossing where
neither ends), labels, power symbols, junctions, bends, and the area the drawing covers.
Usage: python3 metrics.py <a.kicad_sch> [<b.kicad_sch> ...]"""
import re, sys, itertools
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))

def stats(path):
    s = Path(path).read_text(encoding="utf-8")
    segs = [tuple(map(float, m)) for m in re.findall(r'\(wire\s*\(pts\s*\(xy ([-\d.]+) ([-\d.]+)\)\s*\(xy ([-\d.]+) ([-\d.]+)\)', s)]
    length = sum(abs(a-c)+abs(b-d) for a,b,c,d in segs)
    def inside(v, lo, hi): return min(lo,hi) + 1e-6 < v < max(lo,hi) - 1e-6
    cross = 0
    for (a,b,c,d),(e,f,g,h) in itertools.combinations(segs, 2):
        if b == d and e == g:   # horizontal x vertical
            if inside(e, a, c) and inside(b, f, h): cross += 1
        elif a == c and f == h:
            if inside(a, e, g) and inside(f, b, d): cross += 1
    syms = re.findall(r'\n\t\(symbol\n\t\t\(lib_id "([^"]+)"', s)
    pts = [(float(x), float(y)) for x, y in re.findall(r'\n\t\t\(at ([-\d.]+) ([-\d.]+)', s)]
    xs = [p[0] for p in pts]; ys = [p[1] for p in pts]
    # wire ends that meet 3 or more wire ends = T or + joints
    ends = {}
    for a,b,c,d in segs:
        for p in ((a,b),(c,d)): ends[p] = ends.get(p, 0) + 1
    return {
        "wires": len(segs), "wire_m": round(length/1000, 2), "crossings": cross,
        "labels": len(re.findall(r'\n\t\((?:label|global_label|hierarchical_label) ', s)),
        "power_symbols": sum(1 for x in syms if x.split(":")[0].lower().endswith("power")),
        "junctions": len(re.findall(r'\n\t\(junction', s)),
        "no_connects": len(re.findall(r'\n\t\(no_connect', s)),
        "parts": sum(1 for x in syms if not x.split(":")[0].lower().endswith("power")),
        "area_mm": f"{max(xs)-min(xs):.0f} x {max(ys)-min(ys):.0f}",
    }

for p in sys.argv[1:]:
    print(Path(p).name, stats(p))
