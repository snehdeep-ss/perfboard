#!/usr/bin/env bash
# The power loops (M5-T14, M5 exit checks 19 and 20): `perfboard-engine hello --no-drc` on each board, whose
# `power_loops` block measures every hot loop, switch node and decoupling loop from pad centres (an estimate
# from geometry, not a field solver: docs/design/physics-estimates.md), then the checks:
#   1. known answers: tests/boards/power-loops gives each planted loop's hand-worked numbers (its README), to
#      1 um and 0.001 mm2;
#   2. the property test: on the core and extended boards no capacitor moved 5 mm straight away from its pins
#      makes its loop shorter (0 exceptions); the other boards' counts are printed;
#   3. the same `power_loops` block from two processes (tests/boards/power-loops and One-Air-Max);
#   4. the real boards: U2, U5 (both loops) and U6 on One-Air-Max, U702 on cm5, U2 on RoyalBlue and Jetson's 8
#      found, each loop closed by a capacitor;
#   5. decision D5's second clause: the engineer's One-Air-Max hot-loop total at or below every saved run's.
#      The saved runs: every <dir>/*/routed.kicad_pcb (default build/head-to-head/sk-t10c); none found fails it.
# Usage: scripts/power-loops.sh [--engine PATH] [--label NAME] [--saved DIR] [--no-jetson]
# --no-jetson leaves out Jetson (85 MB, the slowest to open); check 4 then fails for it.
# Output: build/power-loops/<label>/ (one JSON per board, table.md). Exit 1 if a check fails, 2 on bad usage.
# Needs scripts/build.sh first.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
engine="$ROOT/build/Release/bin/perfboard-engine"
label="latest"
saved="$ROOT/build/head-to-head/sk-t10c"
withJetson=1
while (($#)); do
  case "$1" in
    --engine)
      [[ $# -ge 2 ]] || { echo "power-loops: --engine needs a value" >&2; exit 2; }
      engine="$(realpath -m -- "$2")"; shift 2 ;;
    --label)
      [[ $# -ge 2 ]] || { echo "power-loops: --label needs a value" >&2; exit 2; }
      label="$2"; shift 2 ;;
    --saved)
      [[ $# -ge 2 ]] || { echo "power-loops: --saved needs a value" >&2; exit 2; }
      saved="$(realpath -m -- "$2")"; shift 2 ;;
    --no-jetson) withJetson=0; shift ;;
    *) echo "power-loops: unknown argument $1" >&2; exit 2 ;;
  esac
done
[[ "$label" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "power-loops: a label is letters, digits, . _ -" >&2; exit 2; }
[[ -x "$engine" ]] || { echo "power-loops: no engine at $engine (scripts/build.sh)" >&2; exit 1; }
out="$ROOT/build/power-loops/$label"
rm -rf "$out"
mkdir -p "$out"

LIST="$("$ROOT/scripts/corpus-boards.sh" core extended)"   # fails here if the list is broken
mapfile -t checked <<< "$LIST"
known="$ROOT/tests/boards/power-loops/power-loops.kicad_pcb"
jetson="$ROOT/third_party/kicad/demos/jetson-agx-thor-baseboard/jetson-agx-thor-baseboard.kicad_pcb"
others=("$known")
((withJetson)) && others+=("$jetson")

run_hello() { # board, output name
  "$engine" hello "$1" --no-drc > "$out/$2.json" 2> "$out/$2.err" \
    || { echo "power-loops: hello failed on $1 (see $out/$2.err)" >&2; exit 1; }
}
: > "$out/boards.txt"
for board in "${checked[@]}"; do
  name="$(basename "$board" .kicad_pcb)"
  echo "== $name"
  run_hello "$board" "$name"
  echo "checked $name" >> "$out/boards.txt"
done
for board in "${others[@]}"; do
  name="$(basename "$board" .kicad_pcb)"
  echo "== $name"
  run_hello "$board" "$name"
  echo "other $name" >> "$out/boards.txt"
done
shopt -s nullglob
for board in "$saved"/*/routed.kicad_pcb; do
  name="saved-$(basename "$(dirname "$board")")"
  echo "== $name"
  run_hello "$board" "$name"
  echo "saved $name" >> "$out/boards.txt"
done
shopt -u nullglob
# Check 3: a second process on two boards.
run_hello "$known" "again-power-loops"
run_hello "$ROOT/third_party/kicad/demos/openair-max/One-Air-Max.kicad_pcb" "again-One-Air-Max"

python3 -I - "$out" <<'PY'
import json, os, sys

out = sys.argv[1]
boards = [line.split() for line in open(os.path.join(out, "boards.txt"))]
data = {name: json.load(open(os.path.join(out, name + ".json")))["power_loops"] for _, name in boards}
problems = []
lines = []

def say(text=""):
    print(text)
    lines.append(text)

def hot_text(loop):
    if "loop" not in loop:
        return f'{loop["ic"]} {loop["switch_net"]}: {loop["kind"]}, no loop'
    return f'{loop["ic"]} {loop["switch_net"]}: {loop["loop"]["capacitor"]} {loop["loop"]["length_mm"]:.3f}'

say("# Power loops (M5-T14)")
say()
say("An estimate from pad centres and straight lines where the parts stand, not a field solver. Lengths in mm,")
say("areas in mm2 (half the length x the capacitor's pad gap, as if no plane were under the loop).")
say()

# Check 1: the known answers (tests/boards/power-loops/README.md): (IC, switch net, kind, capacitor, length mm,
# area mm2, switch node mm). A boost, an inverting converter and a controller: no loop (None).
expected = [("U1", "SW", "buck", "C1", 6.000000, 3.000000, 5.0),
            ("U2", "SW1", "buck-boost", "C3", 7.123106, 3.561553, 4.0),
            ("U2", "SW2", "buck-boost", "C4", 10.303088, 5.151544, 4.0),
            ("U5", "BSW", "boost", None, None, None, 2.0),
            ("U6", "ISW", "inverting", None, None, None, 2.0),
            ("U7", "CSW", "controller", None, None, None, 3.0)]
known = data["power-loops"]
got = [(h["ic"], h["switch_net"], h["kind"], h.get("loop", {}).get("capacitor"), h.get("loop", {}).get("length_mm"),
        h.get("loop", {}).get("area_no_plane_mm2"), h["switch_node_mm"]) for h in known["hot_loops"]]
def near(a, b):
    return a is None and b is None or a is not None and b is not None and abs(a - b) <= 0.001
ok = len(got) == len(expected) and all(
    g[:4] == e[:4] and all(near(x, y) for x, y in zip(g[4:], e[4:])) for g, e in zip(got, expected))
decoupling = [(d["capacitor"], d["length_mm"]) for d in known["decoupling_loops"]]
ok = ok and len(decoupling) == 1 and decoupling[0][0] == "C5" and abs(decoupling[0][1] - 8.062258) <= 0.001
ok = ok and abs(known["hot_loop_total_mm"] - 23.426194) <= 0.001
say(f"## Check 1, known answers: {'pass' if ok else 'FAIL'}")
for g in got:
    say(f"- {g[0]} {g[1]} ({g[2]}): {g[3]}, {g[4]} mm, {g[5]} mm2 (no plane), switch node {g[6]} mm")
say(f"- decoupling: {decoupling}; hot-loop total {known['hot_loop_total_mm']} mm (expected 23.426194)")
if not ok:
    problems.append("known answers differ (check 1)")
say()

# Check 2: the property test.
say("## Check 2, property test (each capacitor 5 mm straight away from its pins)")
say("| Board | Set | Moves | Exceptions |")
say("|---|---|---|---|")
for kind, name in boards:
    check = data[name]["move_away_check"]
    say(f"| {name} | {kind} | {check['moves']} | {len(check['exceptions'])} |")
    for exception in check["exceptions"][:5]:
        say(f"|  | | | {exception} |")
    if kind == "checked" and check["exceptions"]:
        problems.append(f"{name}: {len(check['exceptions'])} property exceptions (check 2)")
say()

# Check 3: two processes.
same = all(data[name] == json.load(open(os.path.join(out, "again-" + name + ".json")))["power_loops"]
           for name in ("power-loops", "One-Air-Max"))
say(f"## Check 3, two processes give the same block: {'pass' if same else 'FAIL'}")
if not same:
    problems.append("two processes differ (check 3)")
say()

# Check 4: the real boards' regulators.
wanted = {"One-Air-Max": ["U2", "U5", "U5", "U6"], "CM5_MINIMA_3": ["U702"], "RoyalBlue54L-Feather": ["U2"],
          "jetson-agx-thor-baseboard": ["U7", "U8", "U11", "U12", "U13", "U65", "U69", "U75"]}
say("## Check 4, the real boards' hot loops")
say("| Board | Found (IC, switch net: capacitor, loop mm) | Switch nodes mm | Total mm | Wanted |")
say("|---|---|---|---|---|")
for kind, name in boards:
    hot = data[name]["hot_loops"]
    if not hot and name not in wanted:
        continue
    closed = sorted(h["ic"] for h in hot if "loop" in h)
    want = sorted(wanted.get(name, []))
    verdict = "" if name not in wanted else ("all closed" if closed == want else f"FAIL: wanted {want}")
    if name in wanted and closed != want:
        problems.append(f"{name}: closed hot loops {closed}, wanted {want} (check 4)")
    nodes = ", ".join(f"{h['switch_node_mm']:.1f}" for h in hot)
    say(f"| {name} | {'; '.join(hot_text(h) for h in hot)} | {nodes} | {data[name]['hot_loop_total_mm']:.1f} | {verdict} |")
for name in wanted:
    if name not in data:
        problems.append(f"{name}: not run (check 4)")
say()
for kind, name in boards:
    for h in data[name]["hot_loops"]:
        say(f"- {name} {h['ic']} ({h['ic_value']}): {h['why']}")
say()

# Check 5: decision D5's second clause.
say("## Check 5, D5: the engineer's One-Air-Max at or below every saved run")
saved = [name for kind, name in boards if kind == "saved"]
rows = [("the engineer's", data["One-Air-Max"])] + [(name, data[name]) for name in saved]
say("| Board | U5 PMID side | U5 SYS side | U2 | U6 | Hot-loop total | Switch nodes (straight) | U5 PMID area mm2, no plane |")
say("|---|---|---|---|---|---|---|---|")
def loop_of(block, ic, side):
    for h in block["hot_loops"]:
        if h["ic"] == ic and (side is None or side in h.get("loop", {}).get("ic_pin", "")):
            return h.get("loop")
    return None
for name, block in rows:
    cells = []
    for ic, side in (("U5", "PMID"), ("U5", "SYS"), ("U2", None), ("U6", None)):
        loop = loop_of(block, ic, side)
        cells.append(f"{loop['capacitor']} {loop['length_mm']:.1f}" if loop else "-")
    pmid = loop_of(block, "U5", "PMID")
    area = f"{pmid['area_no_plane_mm2']:.2f}" if pmid else "-"
    say(f"| {name} | {' | '.join(cells)} | **{block['hot_loop_total_mm']:.1f}** | "
        f"{block['switch_node_total_mm']:.1f} | {area} |")
engineer = data["One-Air-Max"]["hot_loop_total_mm"]
if not saved:
    say("no saved runs found: D5's second clause can't be judged")
    problems.append("no saved runs (check 5)")
else:
    worse = [name for name in saved if data[name]["hot_loop_total_mm"] < engineer]
    say(f"engineer {engineer:.3f} mm; saved runs {min(data[n]['hot_loop_total_mm'] for n in saved):.3f} to "
        f"{max(data[n]['hot_loop_total_mm'] for n in saved):.3f} mm: "
        + ("at or below every saved run" if not worse else f"ABOVE {', '.join(worse)}"))
    if worse:
        problems.append(f"the engineer's total is above {', '.join(worse)} (check 5, D5)")
say()
say("## Result: " + ("all checks pass" if not problems else "FAIL: " + "; ".join(problems)))
open(os.path.join(out, "table.md"), "w").write("\n".join(lines) + "\n")
sys.exit(1 if problems else 0)
PY
