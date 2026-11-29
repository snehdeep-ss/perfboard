#!/usr/bin/env bash
# KiCad upgrade speed check (docs/plan/ROADMAP.md, "Keep KiCad up to date"): interleaved A/B timing of
# perfboard-bench built on the OLD KiCad pin (build/Release-old) against the NEW one (build/Release), the
# same perfboard code. Each round runs old then new, the next round new then old, so a machine that gets
# hotter or busier hurts both sides alike. Prints, per board and step, the median over the rounds of each
# run's median and p99 (p99 = the time 99 % of runs beat), and the difference in %.
# Usage: scripts/upgrade-ab.sh <out-dir> <rounds> <board.kicad_pcb> [...]   (boards relative to the repo root)
# Example: scripts/upgrade-ab.sh build/upgrade-ab 6 third_party/kicad/demos/ecc83/ecc83-pp.kicad_pcb
# How to make build/Release-old: the ROADMAP routine, step 4.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
[ "$#" -ge 3 ] || { echo "usage: scripts/upgrade-ab.sh <out-dir> <rounds> <board> [...]" >&2; exit 2; }
[ -x "$ROOT/build/Release-old/bin/perfboard-bench" ] || { echo "no build/Release-old: see the ROADMAP routine" >&2; exit 1; }
OUT="$1"; ROUNDS="$2"; shift 2
mkdir -p "$OUT"
for board in "$@"; do
  name="$(basename "$board" .kicad_pcb)"
  for r in $(seq 1 "$ROUNDS"); do
    if (( r % 2 )); then order=(old new); else order=(new old); fi
    for side in "${order[@]}"; do
      bin="$ROOT/build/Release/bin/perfboard-bench"
      [[ "$side" == old ]] && bin="$ROOT/build/Release-old/bin/perfboard-bench"
      "$bin" "$ROOT/$board" --runs 10 --warmup 2 --edits 1000 > "$OUT/$name.$side.$r.json"
    done
  done
done
python3 -I - "$OUT" "$@" <<'EOF_PY'
import glob, json, os, statistics as st, sys
out, boards = sys.argv[1], sys.argv[2:]
steps = ("board_load", "ratsnest", "drc_full", "edit_apply_1op", "edit_undo_1op")
for board in boards:
    name = os.path.basename(board)[: -len(".kicad_pcb")]
    print(name)
    for step in steps:
        row = {}
        for side in ("old", "new"):
            runs = [json.load(open(p))["steps"][step] for p in sorted(glob.glob(f"{out}/{name}.{side}.*.json"))]
            row[side] = (st.median(r["median_ms"] for r in runs), st.median(r["p99_ms"] for r in runs))
        (om, op), (nm, np_) = row["old"], row["new"]
        print(f"  {step:15} median old {om:8.2f} new {nm:8.2f} ({(nm / om - 1) * 100:+5.1f} %)   "
              f"p99 old {op:8.2f} new {np_:8.2f} ({(np_ / op - 1) * 100:+5.1f} %)")
EOF_PY
