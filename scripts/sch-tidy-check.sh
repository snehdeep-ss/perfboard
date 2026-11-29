#!/usr/bin/env bash
# M8b2-T6b (T2.10 of docs/plan/milestones/M8b2-readable-drawing.md): the readable drawing's KiCad half on every
# reference design. Runs the kicad_sch integration tests TidyDrawingTest.* (the beacon-like design and, the long
# one, every design folder) twice, in two processes: each design's transactions through the worker's runner,
# every page laid out and put into KiCad with both guards and the proof, then KiCad's pins, boxes and H1 set
# beside the layout's, both fills of the saved copy, ERC. Each run writes one JSON line a design (the notes'
# numbers) and each design's saved tidy copy; the two runs' copies must be the same bytes (T2.5 rule 3).
#
# Needs the design folders that `scripts/sch-readability.sh layout --unnamed` makes (the chain's step before
# this one, scripts/sch-chain.sh) in build/sch-readability/work/designs, and a configured build.
#
# Usage: scripts/sch-tidy-check.sh --label NAME      (build machine)
# Output: build/sch-tidy-check/NAME/ (refused if it exists): A.jsonl, B.jsonl, A.log, B.log, A/ and B/ (the
# saved copies), summary.md. Exit 0 when both runs pass, each ran both tests (none skipped) and reported every
# design folder and the beacon-like design once, each drawn and accepted, and their copies are the same bytes;
# 1 otherwise; 2 on a bad command line, missing design folders or a failed build.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LABEL=""
if [ "${1:-}" = "--label" ] && [ -n "${2:-}" ]; then
  LABEL="$2"
  shift 2
fi
if [ -z "$LABEL" ] || [ "$#" -ne 0 ]; then
  echo "usage: scripts/sch-tidy-check.sh --label NAME" >&2
  exit 2
fi
[[ "$LABEL" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "sch-tidy-check: --label is letters, digits, . _ -" >&2; exit 2; }
BUILD="$ROOT/build/Release"
DESIGNS="$ROOT/build/sch-readability/work/designs"
OUT="$ROOT/build/sch-tidy-check/$LABEL"
[ -d "$DESIGNS" ] || { echo "sch-tidy-check: no design folders in $DESIGNS (run scripts/sch-readability.sh layout --unnamed first)" >&2; exit 2; }
[ ! -e "$OUT" ] || { echo "sch-tidy-check: $OUT exists already: give another --label" >&2; exit 2; }
cmake --build "$BUILD" --target perfboard-kicad-sch-integration-test perfboard-schematic -j "${JOBS:-$(nproc)}" \
  > /dev/null || { echo "sch-tidy-check: the build failed" >&2; exit 2; }
TEST="$(find "$BUILD" -name perfboard-kicad-sch-integration-test -type f -perm -u+x | head -1)"
[ -x "$TEST" ] || { echo "sch-tidy-check: no test program" >&2; exit 2; }
mkdir -p "$OUT/A" "$OUT/B"

# The designs the runs must report: every design folder (but its own beacon-like copy) and the repo's
# beacon-like design, as TidyDrawingTest's Designs() takes them.
EXPECTED="$OUT/expected.txt"
{
  echo "beacon-like"
  find "$DESIGNS" -mindepth 2 -maxdepth 2 -name transactions.jsonl -printf '%h\n' | xargs -r -d '\n' -n1 basename |
    grep -vx 'beacon-like'
} | sort > "$EXPECTED"
FOLDERS=$(($(wc -l < "$EXPECTED") - 1))
[ "$FOLDERS" -gt 0 ] || { echo "sch-tidy-check: no design folder with transactions.jsonl in $DESIGNS" >&2; exit 2; }

run_once() { # run_once <A|B>: one process of the tests; its exit code
  PERFBOARD_SCH_DESIGNS="$DESIGNS" PERFBOARD_SCH_TIDY_OUT="$OUT/$1" PERFBOARD_SCH_TIDY_REPORT="$OUT/$1.jsonl" \
    "$TEST" --gtest_filter='TidyDrawingTest.*' > "$OUT/$1.log" 2>&1
}

# check_run <A|B>: a run counts only when both tests ran (none skipped: a filter that matches nothing, or a
# long test that skipped, passes in gtest) and its report holds exactly one line for each expected design, each
# with "accepted":true. Prints what is wrong; its exit code.
check_run() {
  local ran
  ran="$(sed -n 's/^\[==========\] \([0-9]*\) tests\? from .* ran\..*/\1/p' "$OUT/$1.log")"
  if [ "$ran" != "2" ]; then
    echo "run $1: ${ran:-no} tests ran, 2 expected"
    return 1
  fi
  if grep -q '^\[  SKIPPED \]' "$OUT/$1.log"; then
    echo "run $1: a test was skipped"
    return 1
  fi
  python3 - "$OUT/$1.jsonl" "$EXPECTED" "$1" << 'EOF_PY'
import json, sys
report, expected, run = sys.argv[1], sys.argv[2], sys.argv[3]
want = sorted(open(expected, encoding="utf-8").read().split("\n")[:-1])
try:
    lines = [json.loads(line) for line in open(report, encoding="utf-8") if line.strip()]
except (OSError, ValueError) as error:
    print(f"run {run}: no readable report: {error}")
    sys.exit(1)
got = sorted(line.get("design") for line in lines)
bad = sorted(line.get("design") for line in lines if line.get("accepted") is not True)
problems = []
if got != want:
    problems.append(f"designs reported {got}, expected {want}")
if bad:
    problems.append(f"not accepted: {bad}")
for problem in problems:
    print(f"run {run}: {problem}")
sys.exit(1 if problems else 0)
EOF_PY
}

run_once A
CODE_A=$?
run_once B
CODE_B=$?
CHECK_A="$(check_run A)"
OK_A=$?
CHECK_B="$(check_run B)"
OK_B=$?
SAME=0
diff -r -q "$OUT/A" "$OUT/B" > "$OUT/diff.txt" 2>&1 || SAME=1
[ "$(find "$OUT/A" -type f | wc -l)" -gt 0 ] || SAME=1
{
  echo "# sch-tidy-check $LABEL"
  echo
  echo "- expected: $FOLDERS design folders and the beacon-like design"
  echo "- run A: exit $CODE_A ($(grep -c '"design"' "$OUT/A.jsonl" 2>/dev/null || echo 0) designs)${CHECK_A:+; $CHECK_A}"
  echo "- run B: exit $CODE_B ($(grep -c '"design"' "$OUT/B.jsonl" 2>/dev/null || echo 0) designs)${CHECK_B:+; $CHECK_B}"
  if [ "$SAME" -eq 0 ]; then
    echo "- the two processes' saved copies: the same bytes ($(find "$OUT/A" -type f | wc -l) files)"
  else
    echo "- the two processes' saved copies DIFFER or are missing: see diff.txt"
  fi
} > "$OUT/summary.md"
cat "$OUT/summary.md"
[ "$CODE_A" -eq 0 ] && [ "$CODE_B" -eq 0 ] && [ "$OK_A" -eq 0 ] && [ "$OK_B" -eq 0 ] && [ "$SAME" -eq 0 ]
