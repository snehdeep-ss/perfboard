#!/usr/bin/env bash
# The board round trip (L1-T3): each untouched board, opened by our engine and written back for the KiCad
# release of its own file with no edit (KiCad's own downgrade, through Export's kicad_target), compared with
# the original as text. Prints, per board, every kind of line that differs (added, removed, changed, and the
# order), with counts and one example each, so each kind can be judged once: harmless, or a loss.
#   scripts/roundtrip-check.sh [--engine PATH] [--label NAME] [BOARD ...]
# Default boards: every board in tests/boards/corpus.txt whose file KiCad 9.0 or 10.0 reads (20260206 or older).
# Output: build/roundtrip-check/<label>/ (table.md, diff.json, and each copy as <board>.<release>.kicad_pcb).
# The engine runs with a data folder of its own (a fresh HOME), so it never meets another engine's.
# --engine: a kept copy of the engine (it must sit under build/Release/, where KiCad finds its settings files).
# A board KiCad refuses for a loss shows KiCad's report and is then compared as written with the loss accepted
# (KiCad's --force, for this check only; save_board never accepts a loss). Exit 1 if a board was not written
# back even so (blocked, or an engine error). Needs scripts/build.sh (or --engine) and scripts/mcp-setup.sh first.
# Details: adapters/mcp/src/d1demo/roundtrip.py.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MCP="$ROOT/adapters/mcp"
[[ -x "$MCP/.venv/bin/python" ]] || { echo "roundtrip-check: run scripts/mcp-setup.sh first" >&2; exit 1; }
engine="$ROOT/build/Release/bin/perfboard-engine"
label="latest"
boards=()
while (($#)); do
  case "$1" in
    --engine)
      [[ $# -ge 2 ]] || { echo "roundtrip-check: --engine needs a value" >&2; exit 2; }
      engine="$(realpath -m -- "$2")"; shift 2 ;;
    --label)
      [[ $# -ge 2 ]] || { echo "roundtrip-check: --label needs a value" >&2; exit 2; }
      label="$2"; shift 2 ;;
    *) boards+=("$(realpath -m -- "$1")"); shift ;;
  esac
done
[[ "$label" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "roundtrip-check: a label is letters, digits, . _ -" >&2; exit 2; }
[[ -x "$engine" ]] || { echo "roundtrip-check: no engine at $engine (scripts/build.sh)" >&2; exit 1; }
[[ "$engine" == "$(realpath -m -- "$ROOT/build/Release")"/* ]] \
  || { echo "roundtrip-check: the engine must sit under build/Release/" >&2; exit 2; }
out="$ROOT/build/roundtrip-check/$label"
rm -rf "$out"
mkdir -p "$out"
data="$(mktemp -d "${TMPDIR:-/tmp}/perfboard-roundtrip-XXXXXX")"
trap 'rm -rf "$data"' EXIT
cd "$MCP"
HOME="$data" PERFBOARD_ENGINE="$engine" PYTHONPATH="$MCP/build/gen:$MCP/src" \
  "$MCP/.venv/bin/python" -m d1demo.roundtrip --out "$out" ${boards[@]+"${boards[@]}"}
