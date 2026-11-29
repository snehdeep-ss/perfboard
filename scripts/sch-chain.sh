#!/usr/bin/env bash
# The schematic line's chain (M8b-2; B592 item 5): every step a commit of this line runs on a build machine,
# in order, so no step is typed by hand. Run it in a checkout of its own on that machine:
#   scripts/sch-chain.sh --label NAME
#
# The steps:
#   1. scripts/build.sh                                 the engine, the worker and the tests (Release)
#   2. scripts/test.sh                                  every test but the long ones
#   3. scripts/test.sh --long Release -R 'DesignScore|UndoReplay|StepDrawingProperty|RelayoutCure'
#                                                       the long tests of this line (the beacon-like design only;
#                                                       RelayoutCure since M8b2-T8: the re-layout's measuring mode)
#   4. scripts/lint.sh                                  clang-format and clang-tidy, the whole tree
#   5. scripts/sch-readability.sh layout --unnamed --label NAME
#                                                       the KiCad-free runner (DesignScoreTest) on every reference
#                                                       design: it sets PERFBOARD_SCH_DESIGNS to the design folders
#                                                       it makes, so the review designs and the known misses are
#                                                       judged too (the plan's M8b2-T6a-1 notes, decision 4)
#   6. scripts/sch-tidy-check.sh --label NAME          M8b2-T6b: the readable drawing put into KiCad on every
#                                                       design of step 5's folders, twice in two processes
# Every step runs even when one before it failed (a chain is one trip to the machine); each step's exit code is
# printed at the end. Exit 0 only when all six pass. Output of step 5: build/sch-readability/NAME/layout/; of
# step 6: build/sch-tidy-check/NAME/.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LABEL=""
if [ "${1:-}" = "--label" ] && [ -n "${2:-}" ]; then
  LABEL="$2"
  shift 2
fi
if [ -z "$LABEL" ] || [ "$#" -ne 0 ]; then
  echo "usage: scripts/sch-chain.sh --label NAME" >&2
  exit 2
fi
[[ "$LABEL" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "sch-chain: --label is letters, digits, . _ -" >&2; exit 2; }

cd "$ROOT" || exit 2
NAMES=()
CODES=()
step() { # step <name> <command...>: runs one step and keeps its exit code
  local name="$1"
  shift
  echo "==== sch-chain: $name: $*"
  "$@"
  local code=$?
  NAMES+=("$name")
  CODES+=("$code")
  echo "==== sch-chain: $name: exit $code"
}

step build scripts/build.sh
step test scripts/test.sh
step long scripts/test.sh --long Release -R 'DesignScore|UndoReplay|StepDrawingProperty|RelayoutCure'
step lint scripts/lint.sh
step layout scripts/sch-readability.sh layout --unnamed --label "$LABEL"
step tidy scripts/sch-tidy-check.sh --label "$LABEL"

FAILED=0
echo "==== sch-chain: summary (label $LABEL)"
for index in "${!NAMES[@]}"; do
  echo "${NAMES[$index]}: exit ${CODES[$index]}"
  [ "${CODES[$index]}" -eq 0 ] || FAILED=1
done
exit "$FAILED"
