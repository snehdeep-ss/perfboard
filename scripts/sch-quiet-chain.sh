#!/usr/bin/env bash
# M8b2-T9: the exit run's `quiet` chain, exit check 6 (docs/plan/milestones/M8b2-readable-drawing.md): run on
# the machine alone (a `quiet` marker), after scripts/sch-exit-chain.sh built this commit. It builds nothing.
#   scripts/sch-quiet-chain.sh --label NAME
#
# The steps, in this order (the busy loops last, so they never touch a time):
#   1. the machine's state: its load and its busiest processes, as found
#   2. three runs of UndoReplayTest.LongMeasureOneStepBackFromRevision200AndTheHeapOver50Undos: one op with the
#      proof p99 (bar 150 ms) and one undo after 200 transactions (bar 3 s), as part 1 timed them
#   3. SessionRelayoutTest.AReLayoutIsOneProvedJournalEntryAndOneUndoGivesBackTheExactBytes five times: one
#      re-layout of every sheet of the beacon-like design (bar 2 s), its undo exact each time
#   4. scripts/sch-exit-run.sh quiet: the same files from two processes, one beside 8 busy loops; a replay;
#      the undo across a re-layout
#   5. the clock: what in the schematic's code reads a clock (a result must not), and any date in the saved files
# Output: build/sch-exit-run/NAME/quiet-chain/ (refused if it exists): each step's log and summary.txt with the
# numbers. Exit 0 means every step ran, each timing test printed all its lines (3 `measure:` lines a run, 5 `one
# tidy` lines) and every byte compare passed. The speed limits (p99 150 ms, re-layout 2 s, undo 3 s) are printed,
# not judged here: the lead judges them from summary.txt.
# No `set -e`: every step runs even when one before it failed, and its exit code is kept for the summary.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LABEL=""
if [ "${1:-}" = "--label" ] && [ -n "${2:-}" ]; then
  LABEL="$2"
  shift 2
fi
if [ -z "$LABEL" ] || [ "$#" -ne 0 ]; then
  echo "usage: scripts/sch-quiet-chain.sh --label NAME" >&2
  exit 2
fi
[[ "$LABEL" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "sch-quiet-chain: --label is letters, digits, . _ -" >&2; exit 2; }
cd "$ROOT" || exit 2
OUT="$ROOT/build/sch-exit-run/$LABEL/quiet-chain"
[ ! -e "$OUT" ] || { echo "sch-quiet-chain: $OUT exists already: give another --label" >&2; exit 2; }
TEST="$(find "$ROOT/build/Release" -name perfboard-kicad-sch-integration-test -type f -perm -u+x | head -1)"
[ -x "$TEST" ] || { echo "sch-quiet-chain: no test program: run scripts/sch-exit-chain.sh first" >&2; exit 2; }
mkdir -p "$OUT"
NAMES=()
CODES=()
step() { # step <name> <command...>: runs one step and keeps its exit code
  local name="$1"
  shift
  echo "==== sch-quiet-chain: $name ($(date -u +%H:%M:%S) UTC)"
  "$@"
  local code=$?
  NAMES+=("$name")
  CODES+=("$code")
  echo "==== sch-quiet-chain: $name: exit $code"
}
state() {
  { uptime; nproc; ps -eo pcpu,etime,comm --sort=-pcpu | head -12; } | tee "$OUT/state.txt"
}
measure() { # measure <n>
  PERFBOARD_ENGINE_DATA="$OUT/engine-data-$1" "$TEST" \
    --gtest_filter='UndoReplayTest.LongMeasureOneStepBackFromRevision200AndTheHeapOver50Undos' > "$OUT/measure-$1.log" 2>&1
  local code=$? lines
  grep -E 'measure:' "$OUT/measure-$1.log"
  # A filter that matches no test passes in gtest: the run counts only with its 3 printed lines.
  lines="$(grep -c -E 'measure:' "$OUT/measure-$1.log")"
  [ "$lines" -eq 3 ] || { echo "measure $1: $lines measure: lines, 3 expected"; return 1; }
  return "$code"
}
relayout() {
  PERFBOARD_ENGINE_DATA="$OUT/engine-data-relayout" "$TEST" \
    --gtest_filter='SessionRelayoutTest.AReLayoutIsOneProvedJournalEntryAndOneUndoGivesBackTheExactBytes' \
    --gtest_repeat=5 > "$OUT/relayout.log" 2>&1
  local code=$? lines
  grep -E 'one tidy' "$OUT/relayout.log"
  lines="$(grep -c -E 'one tidy' "$OUT/relayout.log")"
  [ "$lines" -eq 5 ] || { echo "relayout: $lines one tidy lines, 5 expected"; return 1; }
  return "$code"
}
clock() {
  # Code that reads a clock in the schematic's libraries and worker (a time that is only printed is shown, not
  # a result), then any date-like text in the files the quiet runs saved.
  grep -rn -E 'system_clock|steady_clock|high_resolution_clock|std::time\(|localtime|gmtime|wxDateTime' \
    src/perfboard/schematic src/perfboard/kicad_sch apps/schematic > "$OUT/clock-code.txt"
  echo "lines that read a clock in src/perfboard/schematic, src/perfboard/kicad_sch, apps/schematic: $(wc -l < "$OUT/clock-code.txt")"
  local saved="$ROOT/build/sch-exit-run/$LABEL/quiet"
  grep -rn -E '20[0-9]{2}-[01][0-9]-[0-3][0-9]|[0-2][0-9]:[0-5][0-9]:[0-5][0-9]' "$saved" --include='*.kicad_sch' \
    --include='*.kicad_pro' --include=journal > "$OUT/clock-files.txt"
  local dates
  dates="$(wc -l < "$OUT/clock-files.txt")"
  echo "date or time texts in the saved files and journals: $dates"
  [ "$dates" -eq 0 ]
}

step state state
step measure-1 measure 1
step measure-2 measure 2
step measure-3 measure 3
step relayout relayout
step same-bytes scripts/sch-exit-run.sh quiet --label "$LABEL"
step clock clock

FAILED=0
{
  echo "sch-quiet-chain: summary (label $LABEL, commit $(git rev-parse --short HEAD))"
  for index in "${!NAMES[@]}"; do
    echo "${NAMES[$index]}: exit ${CODES[$index]}"
    [ "${CODES[$index]}" -eq 0 ] || FAILED=1
  done
  grep -h -E 'measure:' "$OUT"/measure-*.log
  grep -h -E 'one tidy' "$OUT/relayout.log"
} > "$OUT/summary.txt"
cat "$OUT/summary.txt"
exit "$FAILED"
