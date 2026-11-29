#!/usr/bin/env bash
# The return-path check's known answers (M5-T16, M5 exit check 22): `perfboard-engine hello --no-drc` on the
# planted board tests/boards/return-path (its fills KiCad's own; every case in its README), whose `return_path`
# block (src/perfboard/analysis/ReturnPath.hpp) must give exactly the planted findings:
#   1. the board loads with its 3 pours filled and its copper equal to KiCad's (copper_mismatches 0);
#   2. exactly 2 gaps and 1 layer change;
#   3. the slot: one `void` on SIG1, its length the slot's width, 0.5 mm, to 1 um; In2.Cu's GND under it named
#      as its far plane, 1.3475 mm from F.Cu (named, not judged);
#   4. the split: one `split` on SIG3, GND to +3V3;
#   5. the layer change: SIG5, In1.Cu GND to In2.Cu GND, the nearest GND via 20.100 mm away (to 1 um);
#   6. nothing for the controls SIG2, SIG4, SIG6 and SIG7;
#   7. the same `return_path` block (times apart) from a second process.
# Usage: scripts/return-path.sh [--engine PATH] [--label NAME]
# Output: build/return-path/<label>/ (the two hello outputs, report.txt). Exit 1 if a check fails, 2 on bad
# usage. Needs scripts/build.sh first (so it runs on the build machine; about 2 s).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
engine="$ROOT/build/Release/bin/perfboard-engine"
label="latest"
while (($#)); do
  case "$1" in
    --engine)
      [[ $# -ge 2 ]] || { echo "return-path: --engine needs a value" >&2; exit 2; }
      engine="$(realpath -m -- "$2")"; shift 2 ;;
    --label)
      [[ $# -ge 2 ]] || { echo "return-path: --label needs a value" >&2; exit 2; }
      label="$2"; shift 2 ;;
    *) echo "return-path: unknown argument $1" >&2; exit 2 ;;
  esac
done
[[ "$label" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "return-path: a label is letters, digits, . _ -" >&2; exit 2; }
[[ -x "$engine" ]] || { echo "return-path: no engine at $engine (scripts/build.sh)" >&2; exit 1; }
OUT="$ROOT/build/return-path/$label"
rm -rf "$OUT"
mkdir -p "$OUT"
BOARD="$ROOT/tests/boards/return-path/return-path.kicad_pcb"
for run in 1 2; do
  "$engine" hello "$BOARD" --no-drc > "$OUT/hello-$run.json" 2> "$OUT/hello-$run.err" \
    || { echo "return-path: hello failed (see $OUT/hello-$run.err)" >&2; exit 1; }
done
python3 -I - "$OUT/hello-1.json" "$OUT/hello-2.json" <<'PY' | tee "$OUT/report.txt"
import json
import sys

first, second = (json.load(open(path)) for path in sys.argv[1:3])
rp, copper = first["return_path"], first["copper"]
gaps, changes = rp["gaps"], rp["layer_changes"]
failed = []


def check(name, passed, detail):
    print(f"{'pass' if passed else 'FAIL'}: {name}: {detail}")
    if not passed:
        failed.append(name)


check("1 the board loads with KiCad's fills",
      copper["copper_mismatches"] == 0 and first["counts"]["filled_pours"] == 3 and rp["plane_zones_unfilled"] == 0,
      f"copper_mismatches {copper['copper_mismatches']}, filled pours {first['counts']['filled_pours']} of "
      f"{first['counts']['pours']}, plane zones unfilled {rp['plane_zones_unfilled']}")
check("2 exactly 2 gaps and 1 layer change", rp["gap_count"] == 2 and rp["layer_change_count"] == 1,
      f"gaps {rp['gap_count']}, layer changes {rp['layer_change_count']}")
slot = [g for g in gaps if g["net"] == "SIG1"]
check("3 the slot: a void, its length the slot width 0.5 mm +- 1 um, In2.Cu's GND named under it, 1.3475 mm away",
      len(slot) == 1 and slot[0]["kind"] == "void" and abs(slot[0]["length_mm"] - 0.5) <= 0.001
      and slot[0]["far_plane"] == {"layer": "In2.Cu", "net": "GND", "height_mm": 1.3475},
      slot[0]["why"] if slot else "none")
split = [g for g in gaps if g["net"] == "SIG3"]
check("4 the split: GND to +3V3",
      len(split) == 1 and split[0]["kind"] == "split" and set(split[0]["plane_nets"]) == {"GND", "+3V3"},
      split[0]["why"] if split else "none")
sig5 = [c for c in changes if c["net"] == "SIG5"]
check("5 the layer change: SIG5, In1.Cu GND to In2.Cu GND, nearest return 20.100 mm +- 1 um",
      len(sig5) == 1 and sig5[0]["planes"] == ["In1.Cu", "GND", "In2.Cu", "GND"]
      and sig5[0]["nearest_return_mm"] is not None and abs(sig5[0]["nearest_return_mm"] - 20.099751) <= 0.001,
      sig5[0]["why"] if sig5 else "none")
noisy = [f["net"] for f in gaps + changes if f["net"] in {"SIG2", "SIG4", "SIG6", "SIG7"}]
check("6 nothing for the controls", not noisy, f"findings on controls: {noisy}")
strip = lambda block: {k: v for k, v in block.items() if k != "ms"}
check("7 the same block from a second process", strip(rp) == strip(second["return_path"]),
      f"check {rp['ms']:.3f} ms and {second['return_path']['ms']:.3f} ms")
print("return-path: all checks pass" if not failed else f"return-path: {len(failed)} check(s) failed")
sys.exit(1 if failed else 0)
PY
