"""Turn (part of) a KiCad board into an atopile project: one atomic part per (footprint, MPN, value),
real footprints taken from the board, a generated symbol (one pin per pad), and every multi-pin net as an
ato signal. For the atopile spike (2026-10-15) only.
Usage: python3 gen_ato.py <board.kicad_pcb> <refnet.json> <out_dir> [<sheet.kicad_sch>,...|ALL]
then: cd <out_dir> && ato --non-interactive build
"""
import json, re, sys, collections
from pathlib import Path

board, refjson, outdir = sys.argv[1], sys.argv[2], Path(sys.argv[3])
sheets = set(sys.argv[4].split(",")) if len(sys.argv) > 4 and sys.argv[4] != "ALL" else None
ref = json.load(open(refjson))
parts = [p for p in ref if p["ref"] and p["pads"] and (sheets is None or p["sheet"] in sheets)]

# Footprint blocks from the board, by reference (prefer front-side copies as the library shape).
blocks = {}
cur, ref_of = None, None
for line in open(board, encoding="utf-8"):
    if line.startswith("\t(footprint "):
        cur = [line]; ref_of = None; continue
    if cur is None: continue
    if line.startswith("\t)"):
        cur.append(line)
        if ref_of: blocks[ref_of] = cur
        cur = None; continue
    m = re.match(r'^\t\t\(property "Reference" "([^"]+)"', line)
    if m: ref_of = m.group(1)
    cur.append(line)

def sanitize(s):
    s = re.sub(r"[^A-Za-z0-9_]", "_", s)
    return ("_" + s) if not s or s[0].isdigit() else s

def lib_footprint(lines, name):
    out = [f'(footprint "{name}"\n', '\t(version 20241229)\n', '\t(generator "pcbnew")\n']
    drop = None  # (lines of a silkscreen circle or polygon being collected, depth): atopile 0.15.9 crashes on them
    for l in lines[1:-1]:
        s = l.strip()
        if drop is not None:
            drop[0].append(l); drop[1] += l.count("(") - l.count(")")
            if drop[1] <= 0:
                if not any('"F.SilkS"' in x or '"B.SilkS"' in x for x in drop[0]):
                    out.extend(x[1:] if x.startswith("\t") else x for x in drop[0])
                drop = None
            continue
        if l.startswith("\t\t(fp_circle") or l.startswith("\t\t(fp_poly") or l.startswith("\t\t(fp_arc"):
            drop = [[l], l.count("(") - l.count(")")]
            if drop[1] <= 0:
                if not any('"F.SilkS"' in x or '"B.SilkS"' in x for x in drop[0]):
                    out.append(l[1:])
                drop = None
            continue
        if l.startswith("\t\t(at ") or l.startswith("\t\t(uuid ") or s.startswith("(net ") or l.startswith("\t\t(path ") \
           or l.startswith("\t\t(sheetname ") or l.startswith("\t\t(sheetfile ") or s.startswith("(uuid "):
            continue
        out.append(l[1:] if l.startswith("\t") else l)
    out.append(")\n")
    return "".join(out)

def symbol(name, pins):
    body = [f'(kicad_symbol_lib\n\t(version 20241209)\n\t(generator "spike")\n\t(symbol "{name}"\n',
            '\t\t(property "Reference" "U" (at 0 2.54 0) (effects (font (size 1.27 1.27))))\n',
            f'\t\t(property "Value" "{name}" (at 0 -2.54 0) (effects (font (size 1.27 1.27))))\n',
            '\t\t(property "Footprint" "" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))\n',
            f'\t\t(symbol "{name}_1_1"\n']
    for i, p in enumerate(pins):
        body.append(f'\t\t\t(pin passive line (at -7.62 {-2.54*i} 0) (length 2.54) (name "{p}" (effects (font (size 1.27 1.27)))) (number "{p}" (effects (font (size 1.27 1.27)))))\n')
    body.append("\t\t)\n\t)\n)\n")
    return "".join(body)

outdir.mkdir(parents=True, exist_ok=True)
(outdir / "layouts").mkdir(exist_ok=True)
(outdir / "parts").mkdir(exist_ok=True)
types = {}
for p in parts:
    key = (p["lib"], p["mpn"] or p["value"])
    types.setdefault(key, p)
type_name = {}
imports = []
for key, p in types.items():
    tname = sanitize((p["mpn"] or p["value"]) + "_" + p["lib"].split(":")[-1])[:60]
    while tname in type_name.values(): tname += "_"
    type_name[key] = tname
    d = outdir / "parts" / tname; d.mkdir(exist_ok=True)
    pins = sorted(p["pads"].keys() | set(), key=lambda x: (len(x), x)) if p["pads"] else []
    lines = blocks[p["ref"]]
    fpname = tname
    (d / f"{fpname}.kicad_mod").write_text(lib_footprint(lines, fpname))
    (d / f"{tname}.kicad_sym").write_text(symbol(tname, [x for x in pins if x]))
    prefix = re.match(r"[A-Za-z]+", p["ref"]).group(0) if re.match(r"[A-Za-z]+", p["ref"]) else "U"
    ato = [f'#pragma experiment("TRAITS")\nimport is_atomic_part\nimport has_designator_prefix\n\n',
           f'component {tname}:\n',
           f'    trait is_atomic_part<manufacturer="{p["mpn"] and "spike" or "spike"}", partnumber="{(p["mpn"] or p["value"]).replace(chr(34), "")}", footprint="{fpname}.kicad_mod", symbol="{tname}.kicad_sym">\n',
           f'    trait has_designator_prefix<prefix="{prefix}">\n']
    for x in pins:
        if x: ato.append(f'    signal p{sanitize(x)} ~ pin {x}\n')
    (d / f"{tname}.ato").write_text("".join(ato))
    imports.append(f'from "parts/{tname}/{tname}.ato" import {tname}\n')

nets = collections.defaultdict(list)
for p in parts:
    for pad, ns in p["pads"].items():
        for n in ns:
            if n and not n.startswith("unconnected-"):
                nets[n].append((p["ref"], pad))
main = ['#pragma experiment("TRAITS")\nimport has_designator\n', "".join(sorted(set(imports))), "\nmodule App:\n"]
for p in sorted(parts, key=lambda p: p["ref"]):
    main.append(f'    {sanitize(p["ref"])} = new {type_name[(p["lib"], p["mpn"] or p["value"])]}\n')
    main.append(f'    trait {sanitize(p["ref"])} has_designator<designator="{p["ref"]}">\n')
for i, (n, members) in enumerate(sorted(nets.items())):
    if len(members) < 2: continue
    sig = f"n{i}_" + sanitize(n)[:40]
    main.append(f'    signal {sig}\n')
    for r, pad in members:
        main.append(f'    {sig} ~ {sanitize(r)}.p{sanitize(pad)}\n')
(outdir / "main.ato").write_text("".join(main))
(outdir / "ato.yaml").write_text('requires-atopile: "^0.15.0"\npaths:\n  src: ./\n  layout: ./layouts\nbuilds:\n  default:\n    entry: main.ato:App\n')
print(f"{len(parts)} parts, {len(types)} part types, {sum(1 for m in nets.values() if len(m)>1)} nets")
