#!/usr/bin/env bash
# The time ratio of kept Loom engines (M7b-T13): each engine routes the same placements in turns (rounds ->
# placements -> every engine once, one route at a time; the engine order turns by one each round, so warming
# up favours none), and one table shows the ratio of each engine's route step to the base's in the same
# round, the median and the spread. Ratios only, never seconds (the count-run rule, point 3, and "T13 rule",
# part B, in docs/plan/milestones/M7b-loom-stage1.md).
#   scripts/loom-ab.sh --label <name> --base <kept label> --engines <kept label>[,<kept label>...] \
#                      --boards multichannel[,one-air-max] [--placements control,1,2,3] [--rounds 3] [--busy-ok]
# An engine is a kept copy: build/Release/kept/<label>/perfboard-engine (it must sit under build/Release/,
# where KiCad finds its settings files; give the label, not a path). The base is Loom 1.0 (`1.0`).
# Each route is `perfboard-engine run <board> <requests>`, which works for Loom 1.0 (it does not know the
# newer switches) and for newer engines: the fallback is left to the engine's default (off), and there is no
# cross-check, trace or time-limit count. The placement step is not timed; the time is the route step's
# (`timing.ms`, the number the count sheet shows as "Step"). The held-out rows are refused (boards.py).
# Before the first route the 1-minute load must be under 1.0 and no other heavy work may run (another
# perfboard engine, ninja, cc1plus, ctest, clang-tidy, java, a loom-count or count sheet run), or this
# refuses; --busy-ok tries the script out (the output then says "busy: not a result"). Seconds on the console
# say "(not a result)". Output in build/loom-ab/<label>/ (runs.jsonl, ratios.md, made.json, requests/,
# raw/). Exit: 0 done, 1 a route failed, 2 refused, 130 stopped.
# Details: adapters/mcp/src/d1demo/loomab.py. Needs scripts/mcp-setup.sh first.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MCP="$ROOT/adapters/mcp"
[[ -x "$MCP/.venv/bin/python" ]] || { echo "loom-ab: run scripts/mcp-setup.sh first" >&2; exit 2; }
cd "$MCP"
PYTHONPATH="$MCP/build/gen:$MCP/src" exec "$MCP/.venv/bin/python" -m d1demo.loomab "$@"
