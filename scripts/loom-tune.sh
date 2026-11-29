#!/usr/bin/env bash
# The one tuning round (M7b-T14): Loom's five prices, the plan's 16 settings, each once on the six tuning
# placements (multichannel's and One-Air-Max's seeds 1 to 3), counts only; one table and the frame's pick.
# The frame, the grid and "T14 rule" are in docs/plan/milestones/M7b-loom-stage1.md (the grid is read from
# that file's table).
#   scripts/loom-tune.sh --label <name> --engine <kept label> [--jobs N] [--settings 1,2,...]
# --engine: a kept copy, build/Release/kept/<label>/perfboard-engine (it must sit under build/Release/, where
# KiCad finds its settings files; give the label). --settings: only some grid numbers, to try the script out;
# it makes no pick. Output in build/loom-tune/<label>/ (runs.jsonl, made.json, table.md, requests/, raw/).
# Details: adapters/mcp/src/d1demo/loomtune.py. Needs scripts/mcp-setup.sh first.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MCP="$ROOT/adapters/mcp"
[[ -x "$MCP/.venv/bin/python" ]] || { echo "loom-tune: run scripts/mcp-setup.sh first" >&2; exit 2; }
cd "$MCP"
PYTHONPATH="$MCP/build/gen:$MCP/src" exec "$MCP/.venv/bin/python" -m d1demo.loomtune "$@"
