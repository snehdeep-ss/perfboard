#!/usr/bin/env bash
# The readability score's runs (M8b2-T3; T2.6 rules 7 and 10 of docs/plan/milestones/M8b2-readable-drawing.md).
# The work is scripts/sch-readability.py's (its header says what each step compares); this script builds what it
# needs and gives it its folders.
#
#   scripts/sch-readability.sh reference --label x   the worker's counts of the 19 reference pages against the
#                                                    spike's Python (results.json), its groups (T4) against the
#                                                    Python third form's part for part, and T2.2's two tables
#   scripts/sch-readability.sh layout --label x      the KiCad-free runner (DesignScoreTest) on every design
#                                                    folder: the tidy sheet's counts and verdicts (B584)
#   scripts/sch-readability.sh ours --label x        each design through the worker and a saved copy, measured by
#                                                    the worker with Q98's list, against the runner's counts (runs
#                                                    `layout` first)
# Options: --unnamed (the design folders leave unnamed what the engineer left unnamed, Q99: T4's op rule, a
# Connect with an empty name), --demos DIR (KiCad's demos; default the submodule's).
#
# Each step first makes the design folders and KiCad's netlists in build/sch-readability/work/ (kicad-cli from
# our pin, on copies; the demos are never touched). Output: build/sch-readability/<label>/<step>/ with
# summary.md and summary.json. Exits 0 only if every compare of the step is equal; 1 if one differs; 2 on a bad
# command line or a failed build.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/Release"
STEP="${1:-}"
LABEL=""
PREPARE=(--demos "$ROOT/third_party/kicad/demos")
shift || true
while [[ $# -gt 0 ]]; do
  case "$1" in
    --label) [[ $# -ge 2 ]] || { echo "sch-readability: --label needs a name" >&2; exit 2; }; LABEL="$2"; shift 2 ;;
    --unnamed) PREPARE+=(--unnamed); shift ;;
    --demos) [[ $# -ge 2 ]] || { echo "sch-readability: --demos needs a folder" >&2; exit 2; }; PREPARE+=(--demos "$2"); shift 2 ;;
    *) echo "sch-readability: unknown option $1" >&2; exit 2 ;;
  esac
done
case "$STEP" in reference|layout|ours) ;; *) echo "usage: scripts/sch-readability.sh reference|layout|ours --label x [--unnamed] [--demos DIR]" >&2; exit 2 ;; esac
[[ "$LABEL" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "sch-readability: --label is letters, digits, . _ -" >&2; exit 2; }

cmake --build "$BUILD" --target perfboard-schematic perfboard-schematic-test kicad-cli eeschema_kiface \
  -j "${JOBS:-$(nproc)}" > /dev/null || { echo "sch-readability: the build failed" >&2; exit 2; }
WORK="$ROOT/build/sch-readability/work"
OUT="$ROOT/build/sch-readability/$LABEL"
PY=(python3 "$ROOT/scripts/sch-readability.py")
TEST="$BUILD/bin/perfboard-schematic-test"
[[ -x "$TEST" ]] || TEST="$(find "$BUILD" -name perfboard-schematic-test -type f -perm -u+x | head -1)"

mkdir -p "$OUT"
"${PY[@]}" prepare --work "$WORK" --kicad-cli "$BUILD/kicad/kicad-cli" "${PREPARE[@]}" > "$OUT/prepare.log" 2>&1 || {
  echo "sch-readability: prepare failed (a netlist export or whole_sheet.py; see $OUT/prepare.log)" >&2; exit 1; }
case "$STEP" in
  reference) "${PY[@]}" reference --work "$WORK" --worker "$BUILD/bin/perfboard-schematic" --out "$OUT/reference" ;;
  layout) "${PY[@]}" layout --work "$WORK" --test "$TEST" --out "$OUT/layout" ;;
  ours)
    status=0
    "${PY[@]}" layout --work "$WORK" --test "$TEST" --out "$OUT/layout" || status=1
    "${PY[@]}" ours --work "$WORK" --worker "$BUILD/bin/perfboard-schematic" --layout "$OUT/layout/layout.jsonl" \
      --out "$OUT/ours" || status=1
    exit "$status" ;;
esac
