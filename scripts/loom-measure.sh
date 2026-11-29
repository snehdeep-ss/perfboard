#!/usr/bin/env bash
# The measured run (M7b-T15): the one run that judges Loom's stage 1. It makes the tables; the verdict on exit
# checks 1 to 8 is the lead's. The rule is "The measured run (T15), its rule" in
# docs/plan/milestones/M7b-loom-stage1.md, and the steps are T15's, in its order:
#   (before anything slow) the checks below: the engine is the pick's, the tree is clean, the label is new,
#       and no other run folder holds runs (a second measured run needs the user's word).
#   (quiet check) the 1-minute load under 1.0 for 5 minutes, and none of scripts/timing-rule.py's busy
#       programs. It waits up to 90 minutes, then gives up (exit 3).
#   1. scripts/smoke.sh (the engine in build/Release/bin/; it is the same file as the kept copy below).
#   (quiet check again: smoke leaves the machine busy)
#   2. multichannel: 5 quiet runs per placement, one at a time, no cross-check, in a timing-rule window.
#   3. The route bar's work with Loom on all three boards: each of the 12 placements once, one at a time, no
#      cross-check, one timing-rule window per board. The three held-out placements (kit-dev-coldfire's
#      seeds) are routed here first.
#   (The plan's 13 placements and the lead's step 3b, a Freerouting route, held one more board, no longer used
#   since 2026-11: BACKLOG B947.)
#   4. The busy runs: 10 per multichannel placement and 2 per other placement, one at a time beside 8 busy
#      loops, with the cross-check on.
#   5. The tables: build/loom-measure/<label>/tables.md.
# Nothing else may run on this machine meanwhile (the user's other sessions paused). Run scripts/build.sh and
# scripts/test.sh first, so smoke builds nothing. A guess at the length: 3 to 4 hours, most of it
# kit-dev-coldfire.
#   scripts/loom-measure.sh --label <name>           the run
#   scripts/loom-measure.sh --label <name> --check   only the checks before it, then stop
# The engine: build/Release/bin/perfboard-engine, copied to build/Release/kept/m7b-t15-<name>/ so a build
# beside the run can't swap the program under it (it must sit under build/Release/, where KiCad finds its
# settings files). It must be built from the commit of the tuning round's pick: no C++, proto, cmake, patch or
# KiCad-pointer change since, and its journals must name HEAD's commit.
# Output in build/loom-measure/<name>/: run.log (all of the run's words), runs.jsonl (every run),
# made-<block>.json, timing-<window>.json (the timing rule's state), smoke.log and smoke.json, engine.sha256,
# tables.md.
# Exit: 0 all went through; 1 smoke failed or a run failed (the tables are made all the same); 2 a check
# before the run refused; 3 the machine never went quiet; 130 stopped.
# Needs scripts/build.sh, scripts/get-freerouting.sh (for step 1, smoke) and scripts/mcp-setup.sh first.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MCP="$ROOT/adapters/mcp"
RELEASE="$ROOT/build/Release"
OUT_ROOT="$ROOT/build/loom-measure"
# The commit of the tuning round's pick (M7b-T14). Only docs, scripts and the adapter may have changed since.
PICK_COMMIT="561a4d3"
# The last count sheet (gate G3's): exit check 6 compares the hashes with it.
LAST_SHEET="loom-2.0-t14"

LABEL=""
CHECK_ONLY=0
while (($#)); do
  case "$1" in
    --label) LABEL="${2:-}"; shift 2 ;;
    --label=*) LABEL="${1#--label=}"; shift ;;
    --check) CHECK_ONLY=1; shift ;;
    *) echo "usage: scripts/loom-measure.sh --label <name> [--check]" >&2; exit 2 ;;
  esac
done
refuse() { echo "loom-measure: $*" >&2; exit 2; }
[[ "$LABEL" =~ ^[A-Za-z0-9_-]+$ ]] || refuse "--label <name> is needed: letters, digits, - and _"
FOLDER="$OUT_ROOT/$LABEL"
[[ ! -e "$FOLDER" ]] || refuse "$FOLDER already exists: pick another label (a second measured run needs the user's word)"

# --- the checks before the run ---
[[ -x "$MCP/.venv/bin/python" ]] || refuse "run scripts/mcp-setup.sh first"
ENGINE="$RELEASE/bin/perfboard-engine"
BENCH="$RELEASE/bin/perfboard-bench"
[[ -x "$ENGINE" && -x "$BENCH" ]] || refuse "no engine or bench in $RELEASE/bin/: run scripts/build.sh first"
# (B393's check for Freerouting beside the kept engine went with step 3b, B947: the kept engine runs Loom only.)
[[ -s "$ROOT/build/loom-count/$LAST_SHEET/runs.jsonl" ]] \
  || refuse "the last count sheet build/loom-count/$LAST_SHEET/ is missing: the hashes could not be compared"
# The held-out rows may be routed once: another run folder with runs in it is a second measured run.
for earlier in "$OUT_ROOT"/*/runs.jsonl; do
  [[ ! -s "$earlier" ]] || refuse "another measured run has runs already ($earlier): a second one needs the user's word (if the user says yes, move that folder out of $OUT_ROOT)"
done
git -C "$ROOT" rev-parse --verify --quiet "$PICK_COMMIT^{commit}" > /dev/null \
  || refuse "the pick's commit $PICK_COMMIT is not in this repository"
DIRTY="$(git -C "$ROOT" status --porcelain --ignore-submodules=all -- src apps bench proto cmake patches scripts adapters tests)"
[[ -z "$DIRTY" ]] || refuse "changes not committed in code or scripts (commit them first; the script is committed before the run):
$DIRTY"
CHANGED="$(git -C "$ROOT" diff --name-only "$PICK_COMMIT" HEAD -- src apps bench proto cmake patches CMakeLists.txt third_party/kicad)"
[[ -z "$CHANGED" ]] || refuse "the engine's files differ from the pick's commit $PICK_COMMIT, so this binary is not the pick's:
$CHANGED"
# The engine writes the commit it was built at into its journals: it must be HEAD's.
HEAD_SHORT="$(git -C "$ROOT" rev-parse --short HEAD)"
ENGINE_COMMIT="$( (cd "$MCP" && env -u PERFBOARD_ENGINE PYTHONPATH="$MCP/build/gen:$MCP/src" \
  "$MCP/.venv/bin/python" -m d1demo.loommeasure engine-commit) )" || refuse "could not read the engine's commit"
HEAD_FULL="$(git -C "$ROOT" rev-parse HEAD)"
# An engine built from a tree with changes names its commit with "-dirty" after it (B825): it is not HEAD's code.
[[ "$ENGINE_COMMIT" != *-dirty ]] \
  || refuse "the engine names commit '$ENGINE_COMMIT': it was built from a tree with changes. Commit them, then run scripts/build.sh"
[[ -n "$ENGINE_COMMIT" && "$HEAD_FULL" == "$ENGINE_COMMIT"* ]] \
  || refuse "the engine names commit '$ENGINE_COMMIT', HEAD is '$HEAD_SHORT': run scripts/build.sh so its journals name this commit"
echo "loom-measure: checks passed. Label $LABEL, HEAD $HEAD_SHORT (the engine's too), the pick $PICK_COMMIT."
if ((CHECK_ONLY)); then
  exit 0
fi

mkdir -p "$FOLDER"
# tee ignores INT and TERM, so a Ctrl-C leaves it alive to take the stop message.
exec > >(trap '' INT TERM; exec tee -a "$FOLDER/run.log") 2>&1
echo "loom-measure: started $(date -u '+%F %T UTC'), HEAD $HEAD_SHORT, label $LABEL"

KEPT="$RELEASE/kept/m7b-t15-$LABEL"
mkdir -p "$KEPT"
cp "$ENGINE" "$KEPT/perfboard-engine"
SUM="$(sha256sum "$ENGINE" | cut -d' ' -f1)"
[[ "$(sha256sum "$KEPT/perfboard-engine" | cut -d' ' -f1)" == "$SUM" ]] || refuse "the kept copy of the engine differs from the build"
echo "$SUM  perfboard-engine" > "$FOLDER/engine.sha256"
echo "loom-measure: engine copied to $KEPT (sha256 $SUM)"

STATUS=0
# Every step runs in its own process group, so a stop (INT, TERM) can end it and everything it started
# (engines, busy loops); bash runs a trap only when the foreground command ends, so each step is waited for.
CHILD=0
run_step() {
  setsid -w "$@" &
  CHILD=$!
  local code=0
  wait "$CHILD" || code=$?
  CHILD=0
  return "$code"
}
# py <step> [args]: the Python steps, from adapters/mcp, with the kept engine.
py() {
  run_step env PERFBOARD_ENGINE="$KEPT/perfboard-engine" PYTHONPATH="$MCP/build/gen:$MCP/src" \
    "$MCP/.venv/bin/python" -m d1demo.loommeasure "$@"
}
make_tables() { py tables "$FOLDER" || true; }
stop() {
  trap '' INT TERM PIPE
  # First end the step and everything it started; only then say anything.
  if ((CHILD)); then
    kill -TERM -- "-$CHILD" 2> /dev/null || true
    sleep 3
  fi
  echo "loom-measure: stopped $(date -u '+%F %T UTC')" || true
  make_tables
  exit 130
}
trap stop INT TERM

step() { echo; echo "=== $1 ($(date -u '+%F %T UTC')) ==="; }
quiet_or_stop() {
  # Wait for a quiet machine. If it never comes, make the tables from what there is and stop.
  local code=0
  py gate || code=$?
  if ((code != 0)); then
    echo "loom-measure: the quiet check ended with code $code: stopping here"
    make_tables
    exit $((code == 3 ? 3 : 1))
  fi
}
# A timing-rule window: its start and end must be run by this shell (the rule watches what is not ours).
# Each window starts after a short quiet check: the last window's end yardsticks and refill leave the load high.
timing_start() {
  py gate --quiet-s 90 || { echo "loom-measure: no quiet before window $1: stopping here"; make_tables; exit 3; }
  python3 -I "$ROOT/scripts/timing-rule.py" start "$BENCH" "$FOLDER/timing-$1.json" || STATUS=1
}
timing_end() { python3 -I "$ROOT/scripts/timing-rule.py" end "$FOLDER/timing-$1.json" | tee "$FOLDER/timing-$1.txt" || STATUS=1; }

step "quiet check"
quiet_or_stop

step "1. smoke"
SMOKE_START="$(date +%s)"
SMOKE_EXIT=0
run_step "$ROOT/scripts/smoke.sh" > "$FOLDER/smoke.log" 2>&1 || SMOKE_EXIT=$?
SMOKE_SECONDS=$(($(date +%s) - SMOKE_START))
ENGINE_CHANGED=false
cmp -s "$ENGINE" "$KEPT/perfboard-engine" || ENGINE_CHANGED=true
echo "{\"exit\": $SMOKE_EXIT, \"seconds\": $SMOKE_SECONDS, \"engine_changed\": $ENGINE_CHANGED}" > "$FOLDER/smoke.json"
echo "loom-measure: smoke exit $SMOKE_EXIT after $SMOKE_SECONDS s (log: $FOLDER/smoke.log); build/Release/bin engine changed: $ENGINE_CHANGED"
((SMOKE_EXIT == 0)) || STATUS=1

step "quiet check"
quiet_or_stop

step "2. multichannel: 5 quiet runs per placement"
timing_start loom-quiet
py quiet "$FOLDER" || STATUS=1
timing_end loom-quiet

step "3. the 12 placements, one route each, a timing window per board"
for BOARD in multichannel one-air-max kit-dev-coldfire; do
  echo "--- $BOARD"
  timing_start "bar-$BOARD"
  py bar "$FOLDER" --board "$BOARD" || STATUS=1
  timing_end "bar-$BOARD"
done

step "4. busy runs beside 8 busy loops, cross-check on"
py busy "$FOLDER" || STATUS=1

step "5. the tables"
make_tables
echo "loom-measure: finished $(date -u '+%F %T UTC'), status $STATUS. Tables: $FOLDER/tables.md"
exit "$STATUS"
