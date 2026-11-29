"""Compare two netlists (refnet.py JSON) as connectivity: each net = the set of REF.pad it joins (net names
ignored, single-pin nets ignored). Only parts in `refs` (the generated ones) are compared.
Usage: python3 cmpnet.py <reference.json> <generated.json> [<sheet.kicad_sch>,...|ALL]
(generated.json: refnet.py run on <out_dir>/layouts/default/default.kicad_pcb)
"""
import json, sys, collections
a = json.load(open(sys.argv[1])); b = json.load(open(sys.argv[2]))
sheets = set(sys.argv[3].split(",")) if len(sys.argv) > 3 and sys.argv[3] != "ALL" else None
a = [p for p in a if p["ref"] and (sheets is None or p["sheet"] in sheets)]
refs = {p["ref"] for p in a}
def groups(parts, drop_unconnected):
    nets = collections.defaultdict(set)
    for p in parts:
        if p["ref"] not in refs: continue
        for pad, ns in p["pads"].items():
            for n in ns:
                if n and not (drop_unconnected and n.startswith("unconnected-")):
                    nets[n].add(f'{p["ref"]}.{pad}')
    return {frozenset(m) for m in nets.values() if len(m) > 1}, nets
ga, na = groups(a, True); gb, nb = groups(b, True)
bparts = {p["ref"]: p for p in b}
print(f"parts: reference {len(refs)}, generated {len([r for r in refs if r in bparts])} of them present, generated total {len(b)}")
print(f"multi-pin nets: reference {len(ga)}, generated {len(gb)}, identical {len(ga & gb)}")
for m in sorted(ga - gb, key=len)[:10]: print("  only in reference:", sorted(m)[:6], "..." if len(m)>6 else "")
for m in sorted(gb - ga, key=len)[:10]: print("  only in generated:", sorted(m)[:6], "..." if len(m)>6 else "")
pads_ref = sum(len(m) for m in ga); 
print(f"pins on multi-pin nets: reference {pads_ref}, generated {sum(len(m) for m in gb)}")
# per-part footprint pad count
bad = [r for r in refs if r in bparts and set(bparts[r]["pads"]) != set(next(p for p in a if p["ref"]==r)["pads"])]
print(f"parts whose pad set differs: {len(bad)} {sorted(bad)[:8]}")
