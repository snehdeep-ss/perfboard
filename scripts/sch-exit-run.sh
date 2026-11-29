#!/usr/bin/env bash
# M8b2-T9: the exit run's own measuring (docs/plan/milestones/M8b2-readable-drawing.md, "Exit checks" 1 to 3
# and 6) and the review pack's pictures. The work is scripts/sch-exit-run.py's (its header says what each step
# measures); this script gives it its folders. It builds nothing: it runs what is in build/Release.
#
#   scripts/sch-exit-run.sh designs --label x   checks 1 to 3 from the worker's runs of the 3 review designs and
#                                               the 10 designs of check 1's second half; needs the same label's
#                                               `scripts/sch-readability.sh layout --unnamed` and `reference
#                                               --unnamed` first (their layout.jsonl and summary.json)
#   scripts/sch-exit-run.sh pack --label x      the review pack's pictures by KiCad's plotter (after `designs`)
#   scripts/sch-exit-run.sh quiet --label x     exit check 6's same bytes: processes A (alone) and B (beside 8
#                                               busy loops), a replay in process C, the undo across a re-layout
#
# Output: build/sch-exit-run/<label>/<step>/ (refused if it exists), with summary.md and summary.json; the
# pack's in build/review-pack/<label>/. Exit 0 when the step ran to its end (the checks' verdicts are the
# lead's), 1 when a run or a compare failed, 2 on a bad command line or a missing input.
# No `set -e`: each step's own exit code is kept and given back after its summary is printed.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
STEP="${1:-}"
shift || true
LABEL=""
if [ "${1:-}" = "--label" ] && [ -n "${2:-}" ]; then
  LABEL="$2"
  shift 2
fi
case "$STEP" in designs|pack|quiet) ;; *) LABEL="" ;; esac
if [ -z "$LABEL" ] || [ "$#" -ne 0 ]; then
  echo "usage: scripts/sch-exit-run.sh designs|pack|quiet --label NAME" >&2
  exit 2
fi
[[ "$LABEL" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "sch-exit-run: --label is letters, digits, . _ -" >&2; exit 2; }
BUILD="$ROOT/build/Release"
WORKER="$BUILD/bin/perfboard-schematic"
CLI="$BUILD/kicad/kicad-cli"
WORK="$ROOT/build/sch-readability/work"
SCORES="$ROOT/build/sch-readability/$LABEL"
OUT="$ROOT/build/sch-exit-run/$LABEL/$STEP"
PY=(python3 -I "$ROOT/scripts/sch-exit-run.py")
for program in "$WORKER" "$CLI"; do
  [ -x "$program" ] || { echo "sch-exit-run: no $program: build first (scripts/build.sh)" >&2; exit 2; }
done
[ -d "$WORK/designs" ] || { echo "sch-exit-run: no $WORK/designs (scripts/sch-readability.sh layout --unnamed first)" >&2; exit 2; }
[ ! -e "$OUT" ] || { echo "sch-exit-run: $OUT exists already: give another --label" >&2; exit 2; }

case "$STEP" in
  designs)
    for input in "$SCORES/layout/layout.jsonl" "$SCORES/reference/summary.json"; do
      [ -f "$input" ] || { echo "sch-exit-run: no $input (scripts/sch-readability.sh layout and reference --unnamed --label $LABEL first)" >&2; exit 2; }
    done
    "${PY[@]}" designs --work "$WORK" --worker "$WORKER" --layout "$SCORES/layout/layout.jsonl" \
      --reference "$SCORES/reference/summary.json" --out "$OUT"
    code=$?
    cat "$OUT/summary.md"
    exit "$code" ;;
  pack)
    RUNS="$ROOT/build/sch-exit-run/$LABEL/designs"
    [ -f "$RUNS/summary.json" ] || { echo "sch-exit-run: no $RUNS/summary.json (the designs step first)" >&2; exit 2; }
    PACK="$ROOT/build/review-pack/$LABEL"
    mkdir -p "$OUT"
    "${PY[@]}" pack --work "$WORK" --runs "$RUNS" --kicad-cli "$CLI" --dpi 150 --out "$PACK" > "$OUT/pack.log" 2>&1
    code=$?
    cat "$OUT/pack.log"
    cp "$PACK/summary.md" "$OUT/summary.md" || exit 1
    cat "$OUT/summary.md"
    echo "pack: $PACK ($(du -sh "$PACK" | cut -f1))"
    exit "$code" ;;
esac

# quiet: process A alone, then process B beside 8 busy loops, then C: A's journal replayed.
mkdir -p "$OUT"
"${PY[@]}" quiet --work "$WORK" --worker "$WORKER" --tag A --out "$OUT"
CODE_A=$?
BUSY=()
for _ in 1 2 3 4 5 6 7 8; do
  bash -c 'while :; do :; done' &
  BUSY+=("$!")
done
"${PY[@]}" quiet --work "$WORK" --worker "$WORKER" --tag B --out "$OUT"
CODE_B=$?
kill "${BUSY[@]}" 2>/dev/null
wait "${BUSY[@]}" 2>/dev/null
FAILED=0
judge() { # judge <what> <command...>: PASS or FAIL
  local what="$1"
  shift
  if "$@" > /dev/null 2>&1; then echo "PASS  $what"; else echo "FAIL  $what"; FAILED=1; fi
}
{
  echo "# exit check 6, same bytes ($LABEL)"
  echo
  echo "- process A (alone) exit $CODE_A; process B (beside 8 busy loops) exit $CODE_B"
  for design in beacon-like recovery_usb rp2040; do
    D="$OUT/$design"
    export PERFBOARD_ENGINE_DATA="$OUT/engine-data-C"
    "$WORKER" replay "$D/A/full/journal" --journal "$D/C.journal" --save-copy "$D/C" > "$D/C.log" 2>&1
    echo "- $design: replay: $(head -n 1 "$D/C.log")"
    judge "$design: A and B give the same journal" cmp "$D/A/full/journal" "$D/B/full/journal"
    judge "$design: A and B give the same saved files" diff -r -q "$D/A/full/saved" "$D/B/full/saved"
    judge "$design: the replay in C gives A's journal" cmp "$D/A/full/journal" "$D/C.journal"
    judge "$design: the replay in C gives A's saved files" diff -r -q "$D/A/full/saved" "$D/C"
    judge "$design: an undo to the re-layout gives its exact files" diff -r -q "$D/A/full/saved" "$D/A/to-layout/saved"
    judge "$design: an undo to before the re-layout gives the files before it" diff -r -q "$D/A/undo-before/saved" "$D/A/plain/saved"
    judge "$design: the re-layout changed the files (the compare above means something)" bash -c "! diff -r -q '$D/A/to-layout/saved' '$D/A/plain/saved'"
  done
} > "$OUT/summary.md"
cat "$OUT/summary.md"
[ "$CODE_A" -eq 0 ] && [ "$CODE_B" -eq 0 ] && [ "$FAILED" -eq 0 ] || FAILED=1
exit "$FAILED"
