#!/usr/bin/env bash
# M8b-T7: the M8b plan's exit checks 4 and 5 from the command line, with the schematic worker
# (perfboard-schematic run and replay; kicad_sch/SchematicSession.hpp):
#   - exit check 4: the beacon-like design (tests/schematics/beacon-like/) drawn from nothing by `run new`: every
#     transaction accepted, and the session proves each before it stays, so "accepted" is "the proof equal" (it
#     must be all of them); ERC on the saved copy, errors by type: shown, not judged (B529);
#   - exit check 5's replay half: the beacon's journal, and the request file with undos
#     (tests/integration/requests/schematic/small-undo.jsonl), replayed by `replay` in a new process: the same
#     journal, byte for byte, and the same saved files.
# Exit check 5's 200 seeded transactions and 50 undos are a long test (tests/integration/kicad_sch/
# UndoReplayTest.cpp: scripts/test.sh --long Release -R UndoReplay).
#
# Usage: scripts/sch-session-check.sh [--label NAME]     (build machine; needs a configured build: scripts/build.sh)
# Output: build/sch-session-check/<label>/ (a new folder: refused if it exists). Exit 0 when every judged line
# passes, 1 otherwise.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LABEL="run"
if [ "${1:-}" = "--label" ]; then
  LABEL="${2:?--label needs a name}"
  shift 2
fi
[ "$#" -eq 0 ] || { echo "usage: scripts/sch-session-check.sh [--label NAME]" >&2; exit 2; }
BUILD="$ROOT/build/Release"
OUT="$ROOT/build/sch-session-check/$LABEL"
if [ -e "$OUT" ]; then
  echo "$OUT exists already: give another --label" >&2
  exit 2
fi
cmake --build "$BUILD" --target perfboard-schematic -j "${JOBS:-$(nproc)}" > /dev/null
WORKER="$BUILD/bin/perfboard-schematic"
mkdir -p "$OUT"
# The worker's KiCad settings in a folder of this run's own (never the user's engine data folder).
export PERFBOARD_ENGINE_DATA="$OUT/engine-data"
FAILED=0

judge() { # judge <name> <command...>: runs the check, prints PASS or FAIL
  local name="$1"
  shift
  if "$@"; then
    echo "PASS  $name"
  else
    echo "FAIL  $name"
    FAILED=1
  fi
}

# run, then replay of its journal: the same journal and saved files. $1: name, $2: requests file.
run_and_replay() {
  local name="$1" requests="$2"
  "$WORKER" run new "$requests" --journal "$OUT/$name.journal" --save-copy "$OUT/$name-A" > "$OUT/$name-run.out"
  if "$WORKER" replay "$OUT/$name.journal" --journal "$OUT/$name-replay.journal" --save-copy "$OUT/$name-B" \
      > "$OUT/$name-replay.out" 2>&1; then
    echo "      $(head -n 1 "$OUT/$name-replay.out")"
  else
    cat "$OUT/$name-replay.out"
  fi
  judge "$name: the replay in a new process gives the same journal" cmp -s "$OUT/$name.journal" "$OUT/$name-replay.journal"
  judge "$name: the replay's saved files are the run's" diff -r -q "$OUT/$name-A" "$OUT/$name-B"
}

BEACON="$ROOT/tests/schematics/beacon-like/transactions.jsonl"
echo "== exit check 4: the beacon-like design from nothing, by run =="
run_and_replay beacon "$BEACON"
python3 - "$BEACON" "$OUT/beacon-run.out" <<'PY' || FAILED=1
import json, sys
transactions = [l for l in open(sys.argv[1]) if l.strip() and not l.startswith("#")]
answers = [json.loads(l) for l in open(sys.argv[2]) if l.startswith("{")]
proved = sum(1 for a in answers if a.get("accepted"))
print(f"      {len(transactions)} transactions, {len(answers)} answers, the proof equal after {proved} of them "
      f"({100 * proved // max(len(transactions), 1)} %)")
ok = proved == len(answers) == len(transactions)
print(("PASS" if ok else "FAIL") + "  beacon: the proof equal after every transaction")
sys.exit(0 if ok else 1)
PY
"$WORKER" erc "$OUT/beacon-A/perfboard.kicad_sch" --out "$OUT/beacon-erc.json"
python3 - "$OUT/beacon-erc.json" <<'PY'
import json, sys
erc = json.load(open(sys.argv[1]))
print(f"SHOWN beacon: ERC on the saved copy: {erc['errors']} errors, {erc['warnings']} warnings (not judged here, B529)")
for count in erc["counts"]:
    if count["errors"]:
        print(f"      {count['type']}: {count['errors']} errors")
for skipped in erc["engine_skipped_rules"]:
    print(f"      skipped by the engine: {skipped['type']}")
PY

echo "== exit check 5, the replay half: a request file with undos =="
run_and_replay small-undo "$ROOT/tests/integration/requests/schematic/small-undo.jsonl"

echo "output: $OUT"
exit "$FAILED"
