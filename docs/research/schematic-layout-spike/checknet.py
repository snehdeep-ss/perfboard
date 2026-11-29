"""Is the drawing right? Compare the netlist KiCad exports from a drawing (kicad-cli sch export netlist,
kicadsexpr format) with the reference netlist (refnet.py JSON) for the same sheet, by connectivity: each net
is the set of REF.pin it joins; names are ignored; single-pin nets are ignored on both sides.
Usage: python3 checknet.py <drawing.net> <refnet.json> <sheetfile>"""
import json, re, sys, collections
net_text = open(sys.argv[1], encoding="utf-8").read()
ref = [p for p in json.load(open(sys.argv[2])) if p["sheet"] == sys.argv[3] and p["ref"] and p["pads"]]
refs = {p["ref"] for p in ref}
want = collections.defaultdict(set)
for p in ref:
    for pad, ns in p["pads"].items():
        for n in ns:
            if n and not n.startswith("unconnected-"):
                want[n].add(f'{p["ref"]}.{pad}')
want = {frozenset(m) for m in want.values() if len(m) > 1}
def parse(text):
    tokens = re.findall(r'"(?:[^"\\]|\\.)*"|\(|\)|[^\s()]+', text)
    stack = [[]]
    for t in tokens:
        if t == "(": stack.append([])
        elif t == ")": node = stack.pop(); stack[-1].append(node)
        else: stack[-1].append(t.strip('"'))
    return stack[0][0]
def kids(node, name): return [x for x in node if isinstance(x, list) and x and x[0] == name]
got = set()
for nets in kids(parse(net_text), "nets"):
    for net in kids(nets, "net"):
        m = frozenset(f"{kids(n, 'ref')[0][1]}.{kids(n, 'pin')[0][1]}" for n in kids(net, "node")
                      if kids(n, "ref")[0][1] in refs)
        if len(m) > 1:
            got.add(m)
print(f"nets: reference {len(want)}, drawing {len(got)}, identical {len(want & got)}")
print(f"pins: reference {sum(map(len, want))}, drawing {sum(map(len, got))}")
for m in sorted(want - got, key=len)[:8]: print("  missing or different:", sorted(m))
for m in sorted(got - want, key=len)[:8]: print("  extra:", sorted(m))
sys.exit(0 if want == got else 1)
