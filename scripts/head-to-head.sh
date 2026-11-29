#!/usr/bin/env bash
# The head-to-head (D1-T17, exit check 19): the same Claude model works each demo board with every perfboard
# tool and with only the plain ones; a runner rebuilds each final board from its saved journal and scores it
# (our model, a full DRC, and a route from empty with the same Freerouting settings for both arms).
#   scripts/head-to-head.sh start                  make both start boards once, print their scores
#   scripts/head-to-head.sh pilot [series]         run 1 of each board and arm, then the cost of the rest
#   scripts/head-to-head.sh rest [series]          runs 2 and 3
#   scripts/head-to-head.sh one <board> <arm> <n> [series]   one run, judged
#   scripts/head-to-head.sh playbook [series] [pairs] [board]   SK-T10: a board (default multichannel) with and
#                                                  without the layout playbook, a pair at a time (default 3 pairs);
#                                                  run again for the rest
#   scripts/head-to-head.sh score [series]         judge again every run that has no score yet
#   scripts/head-to-head.sh table [series]         the table again, from the saved files alone
# Runs use `claude -p` with your Claude Code login (they count against your plan's limits), only the
# perfboard tools, each board's time and money limits (adapters/mcp/src/headtohead/settings.py), and start
# clean: outside any repo, with none of this shell's Claude variables, no settings or skills.
# Output: build/head-to-head/<series>/ (default series: today's date). Needs scripts/build.sh,
# scripts/get-freerouting.sh and scripts/mcp-setup.sh first.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MCP="$ROOT/adapters/mcp"
[[ -x "$MCP/.venv/bin/python" ]] || { echo "head-to-head: run scripts/mcp-setup.sh first" >&2; exit 1; }
[[ -x "$ROOT/build/Release/bin/perfboard-engine" ]] || { echo "head-to-head: run scripts/build.sh first" >&2; exit 1; }
command -v claude > /dev/null || { echo "head-to-head: needs Claude Code (claude) on PATH" >&2; exit 1; }
cd "$MCP"
PYTHONPATH="$MCP/build/gen:$MCP/src" exec "$MCP/.venv/bin/python" -m headtohead "$@"
