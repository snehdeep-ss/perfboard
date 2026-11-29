#!/usr/bin/env bash
# D1's cycle (D1-T18, exit check 14): open the board, place it (the search), route it (Loom, the engine's default
# since M7b-T16; `--router freerouting` for D1's), a full DRC and two pictures, all over gRPC from one client,
# every step timed; one JSON line per run.
#   scripts/d1-cycle.sh multichannel [runs] [--router loom|freerouting]  (or one-air-max; runs: each in a fresh
#   engine, default 1)
# Needs scripts/build.sh, scripts/get-freerouting.sh and scripts/mcp-setup.sh first.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MCP="$ROOT/adapters/mcp"
[[ -x "$MCP/.venv/bin/python" ]] || { echo "d1-cycle: run scripts/mcp-setup.sh first" >&2; exit 1; }
[[ -x "$ROOT/build/Release/bin/perfboard-engine" ]] || { echo "d1-cycle: run scripts/build.sh first" >&2; exit 1; }
cd "$MCP"
PYTHONPATH="$MCP/build/gen:$MCP/src" exec "$MCP/.venv/bin/python" -m d1demo cycle "$@"
