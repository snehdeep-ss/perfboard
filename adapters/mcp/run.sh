#!/usr/bin/env bash
# Starts perfboard's MCP adapter (D1-T16) over stdio, for an MCP client such as Claude Code:
#   claude mcp add perfboard -- <repo>/adapters/mcp/run.sh [--board-root <folder>] [--tools plain]
# Or, to check that perfboard works here (L1-T6; prints its own lines and ends, no MCP):
#   <repo>/adapters/mcp/run.sh doctor [--board-root <folder>]
# Or, to copy KiCad's multichannel demo board into a new perfboard-demo/ folder of yours (B686; no MCP):
#   <repo>/adapters/mcp/run.sh demo [--board-root <folder>]
# Or, to print the adapter's version and the facts of the engine it would start (L1-T10; no MCP):
#   <repo>/adapters/mcp/run.sh --version
# Needs scripts/mcp-setup.sh (the venv and the Python code made from proto/) and a built engine
# (scripts/build.sh). Prints nothing on stdout itself: that carries the MCP messages.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
if [[ ! -x "$HERE/.venv/bin/python" || ! -f "$HERE/build/gen/perfboard/engine/v2/perfboard_engine_pb2.py" ]]; then
  echo "perfboard-mcp: run scripts/mcp-setup.sh in the repo first" >&2
  exit 1
fi
export PYTHONPATH="$HERE/build/gen:$HERE/src"
exec "$HERE/.venv/bin/python" -m perfboard_mcp "$@"
