#!/usr/bin/env bash
# M8b2-T9: the exit run's `count` chain (docs/plan/milestones/M8b2-readable-drawing.md, "Exit checks" 1 to 5,
# 7, 9 and 10; check 6 is scripts/sch-quiet-chain.sh's, on a quiet machine). Every step in order, so no step is
# typed by hand. Run it in a checkout of its own on a build machine:
#   scripts/sch-exit-chain.sh --label NAME --proto-base REF
#
# The steps (each runs even when one before it failed; each step's exit code is printed at the end):
#    1. scripts/mcp-setup.sh                          the adapter's venv, so test, lint and smoke cover it
#    2. scripts/build.sh                              check 10
#    3. scripts/test.sh                               checks 3, 7, 9 (main's tests: this tree is main's and more)
#    4. scripts/test.sh --long Release -V             checks 4 and 10: every long test, with its printed numbers
#    5. scripts/lint.sh                               checks 7 (buf lint, ruff, mypy) and 10
#    6. scripts/sch-readability.sh layout --unnamed   check 1: the KiCad-free runner on every design folder
#    7. scripts/sch-tidy-check.sh                     check 2: the tidy drawing in KiCad, two processes
#    8. scripts/sch-readability.sh reference --unnamed  check 1: the engineers' sheets measured again
#    9. scripts/sch-exit-run.sh designs               checks 1 to 3 from the worker's runs
#   10. scripts/sch-exit-run.sh pack                  the review pack's pictures
#   11. scripts/sch-session-check.sh                  part 1's replay checks on this build
#   12. buf breaking against REF                      check 7 (REF: the commit before M8b-2's first proto change,
#                                                     `git log -- proto/`: cd1de31^ = f8a1aef)
#   13. the engine's build steps                      check 9: scripts/sch-check9.sh engine on ninja's command list
#   14. scripts/smoke.sh                              check 10
#   15. scripts/loom-count.sh, then sch-check9.sh hashes  check 9: the nine Loom track-list hashes, each against
#                                                     today's expected hash of main (scripts/sch-check9.sh says
#                                                     where each comes from); exit 1 when one differs
# Output: each step's own folder; this chain's notes in build/sch-exit-run/NAME/chain/. Exit 0 only when every
# step passes.
# No `set -e`: every step runs even when one before it failed, and its exit code is kept for the summary.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LABEL=""
PROTO_BASE=""
while [ "$#" -gt 0 ]; do
  case "$1" in
    --label) LABEL="${2:-}"; shift 2 || break ;;
    --proto-base) PROTO_BASE="${2:-}"; shift 2 || break ;;
    *) echo "sch-exit-chain: unknown option $1" >&2; exit 2 ;;
  esac
done
if [ -z "$LABEL" ] || [ -z "$PROTO_BASE" ]; then
  echo "usage: scripts/sch-exit-chain.sh --label NAME --proto-base REF" >&2
  exit 2
fi
[[ "$LABEL" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "sch-exit-chain: --label is letters, digits, . _ -" >&2; exit 2; }
cd "$ROOT" || exit 2
NOTES="$ROOT/build/sch-exit-run/$LABEL/chain"
[ ! -e "$NOTES" ] || { echo "sch-exit-chain: $NOTES exists already: give another --label" >&2; exit 2; }
mkdir -p "$NOTES"
NAMES=()
CODES=()
step() { # step <name> <command...>: runs one step and keeps its exit code
  local name="$1"
  shift
  echo "==== sch-exit-chain: $name: $* ($(date -u +%H:%M:%S) UTC)"
  "$@"
  local code=$?
  NAMES+=("$name")
  CODES+=("$code")
  echo "==== sch-exit-chain: $name: exit $code ($(date -u +%H:%M:%S) UTC)"
}

# Check 9: what building perfboard-engine runs (ninja's own list of its commands), whether any of them is the
# schematic's (scripts/sch-check9.sh engine: the checkout's root taken out first), and the program's bytes.
engine_steps() {
  local build="$ROOT/build/Release" code
  ninja -C "$build" -t commands perfboard-engine > "$NOTES/engine-commands.txt" || return 1
  scripts/sch-check9.sh engine "$NOTES/engine-commands.txt" "$ROOT" > "$NOTES/engine.txt"
  code=$?
  {
    echo "perfboard-engine bytes: $(stat -c %s "$build/bin/perfboard-engine")"
    echo "linked libraries from the main checkout ~/perfboard/: $(ldd "$build/bin/perfboard-engine" | grep -c "$HOME/perfboard/" || true)"
  } >> "$NOTES/engine.txt"
  cat "$NOTES/engine.txt"
  return "$code"
}

# Check 9: the nine track-list hashes, with a kept copy of this build's engine; the sheet shows `cloud-proof`'s
# left and vias beside them, and scripts/sch-check9.sh hashes judges each hash against today's expected one.
loom_hashes() {
  local rows="$HOME/perfboard/build/loom-count/cloud-proof"
  [ -d "$rows" ] || { echo "no $rows on this machine"; return 1; }
  mkdir -p "$ROOT/build/loom-count" "$ROOT/build/Release/kept/$LABEL"
  [ -e "$ROOT/build/loom-count/cloud-proof" ] || cp -a "$rows" "$ROOT/build/loom-count/cloud-proof"
  cp "$ROOT/build/Release/bin/perfboard-engine" "$ROOT/build/Release/kept/$LABEL/perfboard-engine"
  scripts/loom-count.sh --label "$LABEL-loom" --engine "build/Release/kept/$LABEL/perfboard-engine" --jobs 12 \
    --compare cloud-proof || return 1
  scripts/sch-check9.sh hashes "build/loom-count/$LABEL-loom/sheet.md" | tee "$NOTES/hashes.txt"
}

step mcp-setup scripts/mcp-setup.sh
step build scripts/build.sh
step test scripts/test.sh
step long scripts/test.sh --long Release -V
step lint scripts/lint.sh
step layout scripts/sch-readability.sh layout --unnamed --label "$LABEL"
step tidy scripts/sch-tidy-check.sh --label "$LABEL"
step reference scripts/sch-readability.sh reference --unnamed --label "$LABEL"
step designs scripts/sch-exit-run.sh designs --label "$LABEL"
step pack scripts/sch-exit-run.sh pack --label "$LABEL"
step session scripts/sch-session-check.sh --label "$LABEL"
# buf needs the full commit id: a short one fails its clone.
step buf-breaking "$(scripts/get-buf.sh)" breaking --against ".git#ref=$(git rev-parse "$PROTO_BASE")"
step engine engine_steps
step smoke scripts/smoke.sh
step loom loom_hashes

FAILED=0
{
  echo "sch-exit-chain: summary (label $LABEL, commit $(git rev-parse --short HEAD), proto base $PROTO_BASE)"
  for index in "${!NAMES[@]}"; do
    echo "${NAMES[$index]}: exit ${CODES[$index]}"
    [ "${CODES[$index]}" -eq 0 ] || FAILED=1
  done
} > "$NOTES/summary.txt"
cat "$NOTES/summary.txt"
exit "$FAILED"
