"""Reference netlist from a .kicad_pcb: parts (ref, value, mpn, footprint, sheet) and pad -> net.
Usage: python3 refnet.py <board.kicad_pcb> <out.json>
"""
import json, re, sys
path, out = sys.argv[1], sys.argv[2]
parts = []
cur = None
pad = None
prop = re.compile(r'^\t\t\(property "([^"]+)" "([^"]*)"')
for line in open(path, encoding="utf-8"):
    if line.startswith("\t(footprint "):
        cur = {"lib": line.split('"')[1], "pads": {}, "props": {}}
        parts.append(cur); pad = None; continue
    if cur is None: continue
    if line.startswith("\t(") and not line.startswith("\t(footprint"):
        cur = None; continue
    m = prop.match(line)
    if m: cur["props"][m.group(1)] = m.group(2); continue
    if line.startswith("\t\t(sheetfile "): cur["sheetfile"] = line.split('"')[1]; continue
    if line.startswith("\t\t(sheetname "): cur["sheetname"] = line.split('"')[1]; continue
    if line.startswith("\t\t(pad "): pad = line.split('"')[1]; continue
    if pad is not None and line.startswith("\t\t\t(net "):
        name = line.rstrip().rstrip(")").split('"')[-2] if '"' in line else ""
        cur["pads"].setdefault(pad, set()).add(name)
res = []
for p in parts:
    res.append({"ref": p["props"].get("Reference",""), "value": p["props"].get("Value",""),
                "mpn": p["props"].get("MPN",""), "lib": p["lib"], "sheet": p.get("sheetfile",""),
                "sheetname": p.get("sheetname",""),
                "pads": {k: sorted(v) for k, v in p["pads"].items()}})
json.dump(res, open(out, "w"), indent=0)
print(len(res), "parts")
