#!/usr/bin/env bash
# Exit check 4 of the M8b plan (M8b-T10; docs/plan/milestones/M8b-schematic-engine.md, "Exit checks", its ERC part
# as the user's Q71 a set it): the beacon-like design (tests/schematics/beacon-like/) built from nothing.
#
# It builds nothing: it runs what is in the build folder (perfboard-schematic, and kicad-cli with the modules it
# loads). Every process runs with the display variables unset and its own fresh, empty KiCad config, cache,
# documents and engine data folders (as scripts/sch-crosscheck.sh):
#   1. `perfboard-schematic run new transactions.jsonl --journal <out>/journal.jsonl --save-copy <out>/saved`;
#   2. the saved project copied twice (A, B): `perfboard-schematic erc` on A, `kicad-cli sch erc --format json
#      --severity-all` on B;
#   3. scripts/sch-exit-check4.py judges (it says how, part by part): (a) every transaction accepted and proved;
#      (b) our ERC errors exactly the 7 of BACKLOG B529, each matched by its part.pin, or by its net for a power
#      symbol, a PWR_FLAG and power_pin_not_driven, and no other error; (c) kicad-cli's counts equal ours by type,
#      errors and warnings, a skipped check's warnings excepted.
#
# Usage: scripts/sch-exit-check4.sh [--build <folder>]     (default build/Release; build machine)
# Output: build/sch-exit-check4/ (emptied first): each step's .log and .exit, the reports, verdict.txt and
# verdict.json. Exits 0 only if (a), (b) and (c) pass; 1 if one misses; 2 if the setup fails.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/Release"
while [[ $# -gt 0 ]]; do
  case "$1" in
    --build) [[ $# -ge 2 ]] || { echo "sch-exit-check4: --build needs a folder" >&2; exit 2; }
             BUILD="$(realpath -m -- "$2")"; shift 2 ;;
    *) echo "sch-exit-check4: unknown option $1 (usage: $0 [--build <folder>])" >&2; exit 2 ;;
  esac
done
WORKER="$BUILD/bin/perfboard-schematic"
CLI="$BUILD/kicad/kicad-cli"
DESIGN="$ROOT/tests/schematics/beacon-like"
for program in "$WORKER" "$CLI"; do
  [[ -x "$program" ]] || { echo "sch-exit-check4: no $program: build first (scripts/build.sh)" >&2; exit 2; }
done
[[ -f "$DESIGN/transactions.jsonl" ]] || { echo "sch-exit-check4: no $DESIGN/transactions.jsonl" >&2; exit 2; }

OUT="$ROOT/build/sch-exit-check4"
rm -rf "$OUT"
mkdir -p "$OUT/cfg"

# Runs one command with no display and a fresh, empty KiCad config; output into <log>.log, exit code into
# <log>.exit. $1: the log's path without extension; the rest: the command.
run() {
  local log="$1"
  shift
  local cfg
  cfg="$(mktemp -d "$OUT/cfg/run.XXXXXX")"
  mkdir -p "$cfg/config" "$cfg/cache" "$cfg/docs" "$cfg/engine"
  local code=0
  env -u DISPLAY -u WAYLAND_DISPLAY KICAD_RUN_FROM_BUILD_DIR=1 KICAD_CONFIG_HOME="$cfg/config" \
    KICAD_CACHE_HOME="$cfg/cache" KICAD_DOCUMENTS_HOME="$cfg/docs" PERFBOARD_ENGINE_DATA="$cfg/engine" \
    timeout 1800 "$@" > "$log.log" 2>&1 || code=$?
  echo "$code" > "$log.exit"
  rm -rf "$cfg"
}

run "$OUT/run" "$WORKER" run new "$DESIGN/transactions.jsonl" --journal "$OUT/journal.jsonl" --save-copy "$OUT/saved"
echo "   run: exit $(cat "$OUT/run.exit")"

# The saved project's root: the .kicad_sch named like its .kicad_pro.
root=""
if [[ -d "$OUT/saved" ]]; then
  pro="$(find "$OUT/saved" -maxdepth 1 -name '*.kicad_pro' -print -quit)"
  [[ -n "$pro" && -f "${pro%.kicad_pro}.kicad_sch" ]] && root="$(basename "${pro%.kicad_pro}.kicad_sch")"
fi
if [[ -n "$root" ]]; then
  cp -a "$OUT/saved" "$OUT/A"
  cp -a "$OUT/saved" "$OUT/B"
  run "$OUT/erc" "$WORKER" erc "$OUT/A/$root" --out "$OUT/erc.json"
  run "$OUT/kicad-cli" "$CLI" sch erc --format json --severity-all --units mm -o "$OUT/kicad-cli.json" "$OUT/B/$root"
  echo "   erc: exit $(cat "$OUT/erc.exit"); kicad-cli: exit $(cat "$OUT/kicad-cli.exit")"
else
  echo "   no saved project in $OUT/saved: ERC not run" | tee "$OUT/erc.log"
  echo 2 > "$OUT/erc.exit"
  echo 2 > "$OUT/kicad-cli.exit"
fi
rmdir "$OUT/cfg" 2>/dev/null || true

python3 -I "$ROOT/scripts/sch-exit-check4.py" "$OUT" "$DESIGN"
