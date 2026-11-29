#!/usr/bin/env bash
# The scoped DRC's check (M5-T7b, B5; docs/plan/milestones/M5-fast-checks.md): perfboard-scoped-drc-check
# (bench/ScopedDrcCheck.cpp) on a set of boards, a short table, and the boards that showed a problem.
#
# Usage:
#   scripts/scoped-drc-check.sh judged      [--label NAME] [--jobs N] <set>...
#   scripts/scoped-drc-check.sh incremental [--label NAME] [--jobs N] <set>...
#   scripts/scoped-drc-check.sh proof       [--label NAME] [--jobs N] [<set>...]   (default set: all)
#   scripts/scoped-drc-check.sh ai-runs     [--label NAME] [--jobs N] [<run>...]   (default: every saved run)
#   scripts/scoped-drc-check.sh --mutate    [--label NAME] [<break>...]            (default: every break)
#   scripts/scoped-drc-check.sh speed       [--label NAME] [--pools 1,2,4] <set>...
# Sets: `six` (T3's six boards: ecc83, One-Air-Max, cm5, multichannel, kit-dev, tinytapeout), `stress` (vme-wren
# and Jetson), `rules` (the two small boards with rule files: custom-rules and layer-rules, M5-T8a), `all` (every
# core, extended, rules and stress board, and M5-T10's unused-layers), or a board's file name without `.kicad_pcb`
# from tests/boards/corpus.txt.
#
# judged: on each board 100 one-op and 10 five-part edits (vme-wren 20 and 2, Jetson 10 and 1), each followed by
#   a scoped check and a full DRC that judges it, then the chain: 60 scoped checks from the board as loaded,
#   every 5th judged (vme-wren 10, Jetson 5). Before the seeded edits, each part that carries a board edge, then
#   each that carries a keepout (up to 2 of each), is moved once and that move undone: the table shows these, the
#   edits whose outline types were not checked for it, how many findings of those types the full DRC had there,
#   and the edits judged on a place view (M5-T8a). Since M5-T10, 2 refills of every pour between the seeded edits
#   (vme-wren and Jetson 1), the second undone and redone, each judged (B614: the kept findings reset; their own
#   table). Up to N boards at a time (default 3); these are counts, not timings, so any machine will do.
# proof (M5-T11, exit checks 3, 4 and 9): judged, plus 30 hostile edits on each core board and on tinytapeout
#   (each must make the kinds the first proof made there, or it is a problem)
#   (the one board with a net-tie part): onto a part, across and past the board edge, into a keepout, a pad on a
#   via of another net, odd angles, a flip at an odd angle, a net-tie part (HostileEdits.hpp). Each board's
#   board is saved after its last judged edit (copies/<board>/), and scripts/drc-crosscheck.sh --items then
#   compares our full DRC of each copy with kicad-cli's (the label's -copies folder). Adds the "not empty"
#   table: per checked type, how many of its findings about an edit appeared or went away, over all the
#   boards; a type with fewer than 20 (and fewer than 3 on a board that plants cases: custom-rules,
#   layer-rules, unused-layers) is listed as not shown, for the plan's "full DRC only" (the lead decides).
# ai-runs (M5-T11, exit check 7): the edits AIs made in saved head-to-head runs (tests/integration/kernel/
#   ai-runs/*.jsonl, made by scripts/ai-run-edits.py; each file names its board and start), each made again
#   and judged as the AI made it; the board saved after the last one and cross-checked as in proof.
# --mutate (M5-T11, exit check 5): each deliberate break of the scoped DRC (tests/integration/kicad/mutations/
#   *.diff: a small diff, a "# Break:" line saying what it breaks and a "# Catch:" line naming what must catch
#   it) applied in turn to a clean tree, the program or test it names built, run (judged: 30 one-op, 3
#   five-part edits, 6 undos, 1 refill and 10 hostile edits on each board named; test: the CTest names
#   matched), and taken back. A break is caught when the judged run finds a problem (exit 3) or the test named
#   fails; a run that stops any other way is this script's failure, not a catch. The tree must hold no change
#   to the files the breaks touch; every board a break names is looked up before the first break goes in; a
#   break that can't be taken back stops the script. The clean program is built again at the end. Exit 2 if
#   a break is not caught, 1 if a run failed.
# speed: needs the machine to itself (a `quiet` marker on the build machine). On each board, one at a time: the
#   judged run's edits made without checks, then 110 seeded edits each with a scoped check, at each pool size
#   (KiCad's thread pool for the scoped check; default 1,2,4), the first 10 of each untimed. The whole run sits
#   inside scripts/timing-rule.py start and end, so the table names the machine, the yardsticks and the quiet
#   or disturbed mark.
#
# Output: build/scoped-drc-check/<label>/ (default label: the mode; `mutate` for --mutate): <board>.json, <board>.log, table.md,
# summary.json (and timing.json for speed). Prints the table and "Boards with differences: none", or names
# them. Exit 2 when a board has a problem (a difference, a scoped finding outside the edit that the full DRC
# hasn't, a miss, an unconnected mismatch, an answer whose own claims are wrong, an empty pass, an edge part
# that couldn't be planted, a changed fingerprint, an answer that differs between pool sizes), 4 when a speed
# run was disturbed (its times can't be used), 1 when a build or a run fails.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/Release"
CHECK="$BUILD/bin/perfboard-scoped-drc-check"
SPEED_EDITS=110

usage() { sed -n '5,11p' "$0" >&2; exit 1; }
[[ $# -ge 1 ]] || usage
MODE="$1"; shift
[[ "$MODE" == --mutate ]] && MODE=mutate
case "$MODE" in judged | incremental | proof | ai-runs | mutate | speed) ;; *) usage ;; esac
LABEL="$MODE"
JOBS_AT_ONCE=3
POOLS=1,2,4
while [[ "${1:-}" == --* ]]; do
  case "$1" in
    --label) LABEL="$2"; shift 2 ;;
    --jobs) JOBS_AT_ONCE="$2"; shift 2 ;;
    --pools) POOLS="$2"; shift 2 ;;
    *) echo "scoped-drc-check: unknown option $1" >&2; exit 1 ;;
  esac
done
if [[ $# -eq 0 ]]; then
  case "$MODE" in
    proof) set -- all ;;
    ai-runs | mutate) ;;
    *) usage ;;
  esac
fi
[[ "$JOBS_AT_ONCE" =~ ^[1-9][0-9]*$ ]] || { echo "scoped-drc-check: --jobs is a whole number, at least 1" >&2; exit 1; }
[[ "$LABEL" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "scoped-drc-check: a label is letters, digits, '.', '_' or '-'" >&2; exit 1; }

mapfile -t CORPUS < <("$ROOT/scripts/corpus-boards.sh" core extended stress edge)
# A board's path from the corpus list, by its file name without `.kicad_pcb`.
board_path() {
  local path
  for path in "${CORPUS[@]}"; do
    [[ "$(basename "$path" .kicad_pcb)" == "$1" ]] && { echo "$path"; return 0; }
  done
  echo "scoped-drc-check: no board '$1' in tests/boards/corpus.txt" >&2
  return 1
}
CORE=(ecc83-pp One-Air-Max CM5_MINIMA_3 multichannel_mixer-unrouted)
HOSTILE_STEMS=("${CORE[@]}" tinytapeout-demo)   # tinytapeout: the one board with a net-tie part
AI_RUNS="$ROOT/tests/integration/kernel/ai-runs"
MUTATIONS="$ROOT/tests/integration/kicad/mutations"

# What each run is: NAMES[i] is judged on BOARDS[i] with RUN_ARGS[i] more arguments.
NAMES=()
BOARDS=()
RUN_ARGS=()
if [[ "$MODE" == ai-runs ]]; then
  [[ $# -gt 0 ]] || set -- $(cd "$AI_RUNS" && ls -- *.jsonl | sed 's/\.jsonl$//')
  for run in "$@"; do
    file="$AI_RUNS/$run.jsonl"
    [[ -f "$file" ]] || { echo "scoped-drc-check: no saved AI run $file" >&2; exit 1; }
    stem="$(sed -n 's/^# board: //p' "$file")"
    start="$(sed -n 's/^# start: //p' "$file")"
    [[ -n "$stem" && -n "$start" ]] || { echo "scoped-drc-check: $file names no board or no start" >&2; exit 1; }
    NAMES+=("$run")
    BOARDS+=("$(board_path "$stem")")
    RUN_ARGS+=("--recorded $file --start $ROOT/$start")
  done
elif [[ "$MODE" != mutate ]]; then
  STEMS=()
  for set in "$@"; do
    case "$set" in
      six) STEMS+=(ecc83-pp One-Air-Max CM5_MINIMA_3 multichannel_mixer-unrouted kit-dev-coldfire-xilinx_5213 tinytapeout-demo) ;;
      stress) STEMS+=(vme-wren jetson-agx-thor-baseboard) ;;
      rules) STEMS+=(custom-rules layer-rules) ;;
      all) STEMS+=(ecc83-pp One-Air-Max CM5_MINIMA_3 multichannel_mixer-unrouted kit-dev-coldfire-xilinx_5213
                   tinytapeout-demo RoyalBlue54L-Feather pic_programmer custom-rules layer-rules unused-layers
                   vme-wren jetson-agx-thor-baseboard) ;;
      *) STEMS+=("$set") ;;
    esac
  done
  for stem in "${STEMS[@]}"; do
    NAMES+=("$stem")
    BOARDS+=("$(board_path "$stem")")
    args=""
    [[ "$MODE" == incremental ]] && args="--chain-edits 0"   # the last --chain-edits wins
    if [[ "$MODE" == proof ]] && [[ " ${HOSTILE_STEMS[*]} " == *" $stem "* ]]; then
      args="--hostile-edits 30"
    fi
    RUN_ARGS+=("$args")
  done
fi

[[ -f "$BUILD/build.ninja" ]] || { echo "no build in $BUILD: run scripts/build.sh first" >&2; exit 1; }
TARGETS=(perfboard-scoped-drc-check)
[[ "$MODE" == speed ]] && TARGETS+=(perfboard-bench)   # the timing rule's yardsticks
cmake --build "$BUILD" --target "${TARGETS[@]}" -j "${JOBS:-$(nproc)}"

OUT="$ROOT/build/scoped-drc-check/$LABEL"
rm -rf "$OUT"
mkdir -p "$OUT"

# The edits for one board: one-op, five-part, chain. The stress boards' full DRC takes 30 s or more. An AI
# run's edits are its own.
edit_args() {
  case "$1" in
    ai-runs) echo "--edits 0 --five-part-edits 0 --undos 0 --refills 0 --chain-edits 0" ;;
    vme-wren) echo "--edits 20 --five-part-edits 2 --undos 2 --refills 1 --chain-edits 10" ;;
    jetson-agx-thor-baseboard) echo "--edits 10 --five-part-edits 1 --undos 1 --refills 1 --chain-edits 5" ;;
    *) echo "--edits 100 --five-part-edits 10 --undos 20 --refills 2 --chain-edits 60" ;;
  esac
}

# Runs the check of NAMES[i]; its exit code goes to <name>.exit (0 clean, 3 a problem, else a failure). In
# proof and ai-runs the board after the last judged edit is saved under copies/<name>/.
run_board() {
  local i="$1" more="$2" name="${NAMES[$1]}" kind
  kind="$(basename "${BOARDS[$i]}" .kicad_pcb)"
  [[ "$MODE" == ai-runs ]] && kind=ai-runs
  if [[ "$MODE" == proof || "$MODE" == ai-runs ]]; then
    mkdir -p "$OUT/copies/$name"
    more="$more --save-copy $OUT/copies/$name/$name.kicad_pcb"
  fi
  local code=0
  # shellcheck disable=SC2086 # the arguments are words on purpose
  "$CHECK" "${BOARDS[$i]}" $(edit_args "$kind") ${RUN_ARGS[$i]} $more > "$OUT/$name.json" 2> "$OUT/$name.log" || code=$?
  echo "$code" > "$OUT/$name.exit"
  echo "== $name: exit $code"
}

# --mutate: each break applied, built, run and taken back (the rules are at the top of this file).
APPLIED=""
take_back() {
  if [[ -n "$APPLIED" ]]; then
    git -C "$ROOT" apply -R "$APPLIED" ||
      { echo "scoped-drc-check: could NOT take back $(basename "$APPLIED"): the tree still holds that break" >&2; exit 1; }
    echo "scoped-drc-check: took back $(basename "$APPLIED")" >&2
    APPLIED=""
  fi
}
run_mutations() {
  local breaks=("$@") diff name catch kind targets result code row
  local MUTATE_ARGS="--edits 30 --five-part-edits 3 --undos 6 --refills 1 --chain-edits 0 --hostile-edits 10"
  [[ ${#breaks[@]} -gt 0 ]] || mapfile -t breaks < <(cd "$MUTATIONS" && ls -- *.diff | sed 's/\.diff$//')
  local touched=()
  for name in "${breaks[@]}"; do
    diff="$MUTATIONS/$name.diff"
    [[ -f "$diff" ]] || { echo "scoped-drc-check: no break $diff" >&2; exit 1; }
    mapfile -t -O "${#touched[@]}" touched < <(git -C "$ROOT" apply --numstat "$diff" | cut -f3)
  done
  git -C "$ROOT" diff --quiet HEAD -- "${touched[@]}" ||
    { echo "scoped-drc-check: --mutate needs the files the breaks touch unchanged: ${touched[*]}" >&2; exit 1; }
  # Every board a break names must be known before the first break goes in.
  local stems=() tests=() stem
  for name in "${breaks[@]}"; do
    catch="$(sed -n 's/^# Catch: //p' "$MUTATIONS/$name.diff")"
    if [[ "${catch%% *}" == judged ]]; then
      for stem in ${catch#judged }; do
        board_path "$stem" > /dev/null || exit 1
        [[ " ${stems[*]} " == *" $stem "* ]] || stems+=("$stem")
      done
    else
      tests+=("$name")
    fi
  done
  # The base line: each board a break names, and each test, on the clean build with the same settings, must
  # pass, so that a break's problem is the break's.
  local base=()
  cmake --build "$BUILD" --target perfboard-scoped-drc-check perfboard-kernel-integration-test -j "${JOBS:-$(nproc)}" \
    > "$OUT/base.build.log" 2>&1 || { echo "scoped-drc-check: the clean build failed (base.build.log)" >&2; exit 1; }
  for stem in "${stems[@]}"; do
    code=0
    # shellcheck disable=SC2086 # the arguments are words on purpose
    "$CHECK" "$(board_path "$stem")" $MUTATE_ARGS > "$OUT/base.$stem.json" 2> "$OUT/base.$stem.log" || code=$?
    [[ "$code" == 0 ]] || { echo "scoped-drc-check: the clean run on $stem gave exit $code, not 0 (base.$stem.log)" >&2; exit 1; }
    base+=("$stem 0")
  done
  for name in "${tests[@]}"; do
    catch="$(sed -n 's/^# Catch: //p' "$MUTATIONS/$name.diff")"
    ctest --test-dir "$BUILD" -R "${catch#test }" --output-on-failure > "$OUT/base.$name.test.log" 2>&1 ||
      { echo "scoped-drc-check: break $name's tests fail on the clean build (base.$name.test.log)" >&2; exit 1; }
    base+=("$name's tests pass")
  done
  trap take_back EXIT
  trap 'take_back; exit 130' INT TERM HUP
  local rows=() missed=() failedRuns=()
  for name in "${breaks[@]}"; do
    diff="$MUTATIONS/$name.diff"
    catch="$(sed -n 's/^# Catch: //p' "$diff")"
    kind="${catch%% *}"
    echo "== break $name: $catch"
    git -C "$ROOT" apply "$diff"
    APPLIED="$diff"
    targets="perfboard-scoped-drc-check"
    [[ "$kind" == test ]] && targets="$(sed -n 's/^# Build: //p' "$diff")"
    # shellcheck disable=SC2086 # the targets are words on purpose
    if ! cmake --build "$BUILD" --target $targets -j "${JOBS:-$(nproc)}" > "$OUT/$name.build.log" 2>&1; then
      result="**not built** (see $name.build.log)"
    elif [[ "$kind" == judged ]]; then
      local caughtOn=() crashedOn=() cleanOn=() stem more
      for stem in ${catch#judged }; do
        code=0
        # shellcheck disable=SC2086 # the arguments are words on purpose
        "$CHECK" "$(board_path "$stem")" $MUTATE_ARGS > "$OUT/$name.$stem.json" 2> "$OUT/$name.$stem.log" || code=$?
        case "$code" in 0) cleanOn+=("$stem") ;; 3) caughtOn+=("$stem") ;; *) crashedOn+=("$stem (exit $code)") ;; esac
      done
      # Caught only where the judged run found a problem (exit 3); a run that stopped is this script's
      # failure, not a catch.
      result=""
      [[ ${#caughtOn[@]} -gt 0 ]] && result="caught on ${caughtOn[*]}"
      [[ ${#cleanOn[@]} -gt 0 ]] && result="${result:+$result; }0 problems on ${cleanOn[*]}"
      if [[ ${#crashedOn[@]} -gt 0 ]]; then
        result="${result:+$result; }**the run FAILED** on ${crashedOn[*]}"
        failedRuns+=("$name")
      fi
      [[ ${#caughtOn[@]} -gt 0 ]] || { result="**NOT CAUGHT**: $result"; missed+=("$name"); }
    else
      code=0
      ctest --test-dir "$BUILD" -R "${catch#test }" --output-on-failure > "$OUT/$name.test.log" 2>&1 || code=$?
      if [[ "$code" != 0 ]] && grep -q "tests failed out of" "$OUT/$name.test.log"; then
        result="caught: $(grep -o '[0-9]* tests failed out of [0-9]*' "$OUT/$name.test.log")"
      elif grep -q "No tests were found" "$OUT/$name.test.log"; then
        result="**no test matched**"; missed+=("$name")
      else
        result="**NOT CAUGHT**: $(grep -o '[0-9]*% tests passed.*' "$OUT/$name.test.log" || echo "ctest exit $code")"
        missed+=("$name")
      fi
    fi
    [[ "$result" == "**not built**"* ]] && missed+=("$name")
    take_back
    row="| \`$name\` | $(sed -n 's/^# Break: //p' "$diff") | ${catch//|/\\|} | $result |"
    rows+=("$row")
    echo "$row"
  done
  trap - EXIT
  cmake --build "$BUILD" --target perfboard-scoped-drc-check perfboard-kernel-integration-test -j "${JOBS:-$(nproc)}" > "$OUT/clean.build.log" 2>&1
  {
    echo "| break | what it changes | what must catch it | result |"
    echo "|---|---|---|---|"
    printf '%s\n' "${rows[@]}"
    echo
    echo "Base line on the clean build (each must be 0 problems, or its tests pass): ${base[*]/%/;}"
    echo
    echo "Breaks not caught: ${missed[*]:-none} (of ${#breaks[@]})."
    echo "Breaks whose run failed (not a catch): ${failedRuns[*]:-none}."
  } > "$OUT/table.md"
  cat "$OUT/table.md"
  [[ ${#failedRuns[@]} -eq 0 ]] || exit 1
  [[ ${#missed[@]} -eq 0 ]] || exit 2
  exit 0
}

if [[ "$MODE" == mutate ]]; then
  run_mutations "$@"
elif [[ "$MODE" != speed ]]; then
  for i in "${!NAMES[@]}"; do
    while [[ "$(jobs -rp | wc -l)" -ge "$JOBS_AT_ONCE" ]]; do wait -n || true; done
    run_board "$i" "" &
  done
  wait
else
  python3 -I "$ROOT/scripts/timing-rule.py" start "$BUILD/bin/perfboard-bench" "$OUT/timing.json"
  for i in "${!NAMES[@]}"; do
    run_board "$i" "--speed-only --chain-edits 0 --speed-edits $SPEED_EDITS --pools $POOLS"
  done
  python3 -I "$ROOT/scripts/timing-rule.py" end "$OUT/timing.json"
fi

# proof and ai-runs: kicad-cli's second look at each saved copy (exit check 9), item by item.
COPIES_CODE=0
if [[ "$MODE" == proof || "$MODE" == ai-runs ]]; then
  mapfile -t COPIES < <(find "$OUT/copies" -name '*.kicad_pcb' | sort)
  if [[ ${#COPIES[@]} -gt 0 ]]; then
    "$ROOT/scripts/drc-crosscheck.sh" --items --label "$LABEL-copies" "${COPIES[@]}" > "$OUT/copies.log" 2>&1 || COPIES_CODE=$?
    echo "kicad-cli's second look at ${#COPIES[@]} saved copies: exit $COPIES_CODE (build/drc-crosscheck/pinned-$LABEL-copies/items.md)"
  fi
fi

python3 -I - "$OUT" "$MODE" "$COPIES_CODE" "${NAMES[@]}" <<'PY'
import json, os, sys

out, run_mode, copies_code, names = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4:]
mode = "speed" if run_mode == "speed" else "judged"
# M5-T11 (exit check 4): the boards built to plant cases, where 3 findings of a type are enough.
PLANTING = {"custom-rules", "layer-rules", "unused-layers"}
# M5-T11: the hostile kinds each board must make in `proof` (from the first proof's table): a kind it no longer
# makes leaves that case unjudged, so it is a problem.
BASE_KINDS = {"onto_part", "across_edge", "off_board", "odd_angle", "flip_odd_angle"}
REQUIRED_KINDS = {
    "ecc83-pp": BASE_KINDS,
    "One-Air-Max": BASE_KINDS | {"into_keepout", "pad_on_via"},
    "CM5_MINIMA_3": BASE_KINDS | {"into_keepout", "pad_on_via"},
    "multichannel_mixer-unrouted": BASE_KINDS | {"pad_on_via"},
    "tinytapeout-demo": BASE_KINDS | {"pad_on_via", "net_tie"},
}
kinds_missing = []
lines, summary, problem_boards, failed = [], [], [], []


def share(judged):
    board = judged.get("place_board_items", 0)
    return f"{100.0 * judged.get('place_pair_view_items', 0) / board:.0f} %" if board else "-"


def times(block, key):
    t = (block or {}).get(key)
    return f"{t['p50']:.1f} / {t['p99']:.1f}" if t else "-"


for name in names:
    code = int(open(os.path.join(out, f"{name}.exit")).read())
    if code not in (0, 3):
        failed.append(name)
        summary.append({"board": name, "exit": code})
        continue
    report = json.load(open(os.path.join(out, f"{name}.json")))
    summary.append({"board": name, "exit": code, "report": report})
    if report["problems"] != 0:
        problem_boards.append(name)

if mode == "judged":
    lines.append("| board | one-op | five-part | edge parts | planted edge edits | edits with edge types not checked | "
                 "their findings in the full DRC | their changes in the full DRC (what the rule hid) | keepout parts | "
                 "planted keepout edits | edits on a place view (items named) | their pair view, share of the board's items | "
                 "findings compared | "
                 "differences | scoped findings outside the edit (not in the full DRC) | misses | untouched nets changed | "
                 "unconnected per-net counts compared (touched / all) | unconnected mismatches (touched / all) | wrong claims | "
                 "chain checks | chain compared | chain differences | chain unconnected (all nets) | "
                 "fingerprint / unrouted changes | problems |")
    lines.append("|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|---:|---:|---:|---|---:|---:|---|---|---:|---:|---:|---:|---:|---|---:|")
    for entry in summary:
        if "report" not in entry:
            lines.append(f"| {entry['board']} | **failed (exit {entry['exit']})** |" + "|" * 24)
            continue
        # An AI run's report has no seeded or planted edits: those columns read 0 (M5-T11).
        j, c = entry["report"]["judged"], entry["report"].get("chain", {})
        lines.append(
            f"| {entry['board']} | {j.get('one_op_edits', 0)} | {j.get('five_part_edits', 0)} | {j.get('edge_parts', 0)} | "
            f"{j.get('planted_edge_edits', 0)}{' **(none planted)**' if j.get('edge_parts_not_planted') else ''} | "
            f"{j['edge_moved_edits']} | {j['edge_type_findings_not_checked']} | {j['edge_type_changes_not_checked']} | "
            f"{j.get('keepout_parts', 0)} | "
            f"{j.get('planted_keepout_edits', 0)}{' **(none planted)**' if j.get('keepout_parts_not_planted') else ''} | "
            f"{j['place_edits']} ({j['place_items']}) | "
            f"{share(j)} | "
            f"{j['findings_compared']}{' **(empty)**' if j['is_empty'] else ''} | {j['differences']} | "
            f"{j['outside_edit_compared']} ({j['outside_edit_not_in_full']}) | {j['misses']} | "
            f"{j['untouched_nets_count_changed']} | "
            f"{j['unconnected_net_counts_compared_touched']} / {j['unconnected_net_counts_compared_all']} | "
            f"{j['unconnected_mismatches_touched_nets']} / {j['unconnected_mismatches_all_nets']} | "
            f"{j['wrong_claims'] + c.get('wrong_claims', 0)} | "
            f"{c.get('checks', 0)} | {c.get('findings_compared', 0)}{' **(empty)**' if c.get('is_empty') else ''} | "
            f"{c.get('differences', 0) + c.get('outside_edit_not_in_full', 0)} | "
            f"{c.get('unconnected_mismatches_all_nets', 0)} | {c.get('fingerprint_changes', 0)} / "
            f"{c.get('unrouted_changes', 0)} | {entry['report']['problems']} |")
    lines.append("")
    # M5-T9: the edits' new, changed and resolved findings and the kept findings (kept), and RunDrc by items
    # (parts, B499).
    lines.append("| board | extra undos | kept compared | new / changed / resolved (excluded) | unconnected changes | "
                 "not known before / found again / made stale | half-covered changes judged | drift (findings / nets) | "
                 "sum problems | list problems | parts scopes (shared refdes; special parts without refdes) | "
                 "parts rounds / checks | parts compared | parts outside compared | parts problems |")
    lines.append("|---|---:|---:|---|---:|---|---:|---|---:|---:|---|---|---:|---:|---:|")
    for entry in summary:
        if "report" not in entry or "kept" not in entry["report"]["judged"]:
            continue
        j = entry["report"]["judged"]
        k, p = j["kept"], j["parts"]
        lines.append(
            f"| {entry['board']} | {j.get('extra_undos', 0)} | {k['kept_compared']} | "
            f"{k['new']} / {k['changed']} / {k['resolved']} ({k['excluded_among_them']}) | {k['unconnected_changes']} | "
            f"{k['not_known_before']} / {k.get('refreshed', 0)} / {k['made_stale']} | {k.get('half_covered_compared', 0)} | "
            f"{k['drift']} / {k['net_drift']} | {k['sum_problems']} | "
            f"{k['list_problems']} | {p['scopes']} ({p['shared_refdes'] or '-'}; "
            f"{p.get('edge_or_keepout_parts_without_refdes', 0)}) | {p['rounds']} / {p['checks']} | "
            f"{p['findings_compared']} | {p['outside_compared']} | {p['problems']} |")
    lines.append("")
    # M5-T10 (B614): the refills between the edits.
    lines.append("| board | refills (undone and redone) | zone layers changed | full DRC changes across them (findings / "
                 "unconnected nets) | kept findings left with a base | their drift | refill problems |")
    lines.append("|---|---|---:|---|---:|---:|---:|")
    for entry in summary:
        if "report" not in entry or "refills" not in entry["report"]["judged"]:
            continue
        r = entry["report"]["judged"]["refills"]
        lines.append(
            f"| {entry['board']} | {r['refills']} ({r['undone_and_redone']}) | {r['zone_layers_changed']} | "
            f"{r['full_drc_changes']} / {r['unconnected_nets_changed']} | {r['kept_with_base']} | {r['drift']} | "
            f"{r['problems']} |")
    lines.append("")
    for entry in summary:
        if "report" not in entry:
            continue
        j = entry["report"]["judged"]
        for sample in j.get("refills", {}).get("samples", []):
            lines.append(f"  refill {sample['refill']}: {sample['problem']}")
        for sample in j.get("kept", {}).get("samples", []):
            lines.append(f"  kept ({sample['edit']}): {sample['problem']}")
        for sample in j.get("parts", {}).get("samples", []):
            lines.append(f"  parts ({sample['when']}, {sample['part']}): {sample['problem']}")
    lines.append("")
    for entry in summary:
        if "report" not in entry:
            continue
        j = entry["report"]["judged"]
        compared = ", ".join(f"`{t}` {n}" for t, n in sorted(j["compared_by_type"].items()))
        lines.append(f"**{entry['board']}**, compared by type: {compared or 'none'}")
        if j["differences_by_type"]:
            lines.append("  differences by type: " + ", ".join(f"`{t}` {n}" for t, n in sorted(j["differences_by_type"].items())))
        changed = {t: sum(v.values()) for t, v in j["changes_by_type"].items()}
        lines.append("  changed in the full DRC, by type: " + (", ".join(f"`{t}` {n}" for t, n in sorted(changed.items())) or "none"))
        for sample in j["claim_samples"]:
            lines.append(f"  wrong claim ({sample['edit']}): {sample['problem']}")
        lines.append("")
    reports = [(entry["board"], entry["report"]["judged"]) for entry in summary if "report" in entry]
    # M5-T11: the hostile edits (proof).
    hostile = [(name, j["hostile"]) for name, j in reports if j.get("hostile", {}).get("asked")]
    if hostile:
        lines.append("| board | hostile edits asked / made | made, by kind | kinds passed over (times) | vias | "
                     "keepouts (forbid only pours) | anchors outside the area's outline | required kinds missing |")
        lines.append("|---|---|---|---|---|---|---:|---|")
        for name, h in hostile:
            made = ", ".join(f"{k} {n}" for k, n in sorted(h["made_by_kind"].items())) or "none"
            over = ", ".join(f"{k} {n}" for k, n in sorted(h["passed_over_by_kind"].items())) or "none"
            missing = sorted(REQUIRED_KINDS.get(name, set()) - set(h["made_by_kind"])) if run_mode == "proof" else []
            if missing:
                kinds_missing.append(name)
            vias = "not readable" if h.get("vias_unreadable") else str(h.get("vias", "?"))
            lines.append(f"| {name} | {h['asked']} / {h['made']}{' **(none made)**' if h['none_made'] else ''} | "
                         f"{made} | {over} | {vias} | {h.get('keepouts', '?')} ({h.get('pour_only_keepouts', '?')}) | "
                         f"{h.get('keepout_anchors_outside', 0)} | {', '.join(missing) or '-'} |")
        lines.append("")
        if kinds_missing:
            lines.append("Boards that no longer make a required hostile kind: " + ", ".join(kinds_missing))
            lines.append("")
    # M5-T11 (exit check 7): an AI's recorded edits (ai-runs).
    recorded = [(name, j) for name, j in reports if "recorded" in j]
    if recorded:
        lines.append("| AI run | lines | applies made | undos made | refused or empty | findings compared | differences | "
                     "misses | kept compared | drift (findings / nets) | parts compared | problems |")
        lines.append("|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---:|---:|")
        for name, j in recorded:
            r, k = j["recorded"], j["kept"]
            lines.append(f"| {name} | {r['lines']} | {r['applies']}{' **(none)**' if r['none_made'] else ''} | {r['undos']} | "
                         f"{r['refused_or_empty']} | {j['findings_compared']} | {j['differences']} | {j['misses']} | "
                         f"{k['kept_compared']} | {k['drift']} / {k['net_drift']} | {j['parts']['findings_compared']} | "
                         f"{j['problems']} |")
        lines.append("")
    if reports:
        lines.append("First full DRC after the board opened (B609's price; a shared machine's time, not a result): "
                     + ", ".join(f"{name} {j.get('first_full_drc_ms', 0.0):.0f} ms" for name, j in reports) + ".")
        lines.append("")
    # M5-T11 (exit check 4): not empty. Per checked type, the findings about an edit that appeared or went away.
    if run_mode == "proof":
        checked, total, planted = set(), {}, {}
        for name, j in reports:
            checked |= set(j.get("checked_types", []))
            for kind, count in j.get("appeared_or_gone_by_type", {}).items():
                total[kind] = total.get(kind, 0) + count
                if name in PLANTING:
                    planted[kind] = planted.get(kind, 0) + count
        lines.append("| checked type | appeared or went away, about an edit (all boards) | of them on boards that plant "
                     "cases | shown not empty |")
        lines.append("|---|---:|---:|---|")
        not_shown = []
        for kind in sorted(checked):
            shown = total.get(kind, 0) >= 20 or planted.get(kind, 0) >= 3
            if not shown:
                not_shown.append(kind)
            lines.append(f"| `{kind}` | {total.get(kind, 0)} | {planted.get(kind, 0)} | "
                         f"{'yes' if shown else ('**never seen**' if not total.get(kind) else '**too few**')} |")
        lines.append("")
        lines.append("Checked types this proof did not show (proposed for the plan's 'full DRC only'; the lead decides): "
                     + (", ".join(f"`{k}`" for k in not_shown) or "none") + ".")
        lines.append("")
    if run_mode in ("proof", "ai-runs"):
        lines.append("kicad-cli's second look at the saved copies (exit check 9): "
                     + ("every finding equal" if copies_code == 0 else f"**differences, or a failure (exit {copies_code})**")
                     + " (build/drc-crosscheck/pinned-<label>-copies/items.md).")
else:
    timing = json.load(open(os.path.join(out, "timing.json")))
    quiet = timing["quiet"]
    sticks = timing["yardsticks"]
    mark = "quiet" if not quiet["disturbed"] else "DISTURBED: " + "; ".join(quiet["why"])
    lines.append(f"Machine: {timing['machine']['cpu']}, {timing['machine']['threads']} threads, kernel "
                 f"{timing['machine']['kernel']}. Mark: **{mark}**.")
    lines.append(f"Yardsticks (start / end): cm5 one-part scores a second {sticks['start']['cm5_one_part_scores_per_s']:.0f} / "
                 f"{sticks['end']['cm5_one_part_scores_per_s']:.0f}; One-Air-Max full DRC "
                 f"{sticks['start']['one_air_max_full_drc_ms']:.1f} / {sticks['end']['one_air_max_full_drc_ms']:.1f} ms."
                 if sticks.get("start") and sticks.get("end") else "Yardsticks: failed.")
    lines.append("")
    lines.append("p50 / p99 in ms. Apply: the edit's commit. Scoped: the whole RunScopedDrc call. Whole: both, what an AI "
                 "waits for less gRPC.")
    lines.append("")
    lines.append("| board | pool | Apply | scoped | of it: select | caches | providers | whole |")
    lines.append("|---|---:|---|---|---|---|---|---|")
    for entry in summary:
        if "report" not in entry:
            lines.append(f"| {entry['board']} | **failed (exit {entry['exit']})** |||||||")
            continue
        speed = entry["report"]["speed"]
        for pool, block in speed["pools"].items():
            lines.append(f"| {entry['board']} | {pool} | {times(block, 'apply_ms')} | {times(block, 'scoped_ms')} | "
                         f"{times(block, 'select_ms')} | {times(block, 'caches_ms')} | {times(block, 'providers_ms')} | "
                         f"{times(block, 'whole_ms')} |")
    lines.append("")
    for entry in summary:
        if "report" in entry:
            lines.append(f"{entry['board']}: answers that differ between pool sizes: "
                         f"{entry['report']['speed']['answers_differing']} of {entry['report']['speed']['edits']} edits")

disturbed = mode == "speed" and timing["quiet"]["disturbed"]
lines.append("")
lines.append("Boards with differences: " + (", ".join(problem_boards) if problem_boards else "none"))
if kinds_missing:
    lines.append("Boards missing a required hostile kind: " + ", ".join(kinds_missing))
if disturbed:
    lines.append("The machine was DISTURBED: these timings can't be used (see timing.json).")
if failed:
    lines.append("Boards that failed to run: " + ", ".join(failed) + " (see their .log)")
open(os.path.join(out, "table.md"), "w").write("\n".join(lines) + "\n")
json.dump({"mode": run_mode, "copies_exit": copies_code, "boards": summary, "with_differences": problem_boards, "failed": failed,
           "disturbed": disturbed}, open(os.path.join(out, "summary.json"), "w"), indent=1)
print("\n".join(lines))
sys.exit(1 if failed else 2 if problem_boards or copies_code != 0 or kinds_missing else 4 if disturbed else 0)
PY
