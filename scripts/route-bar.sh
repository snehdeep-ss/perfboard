#!/usr/bin/env bash
# The route bar (D1c, BACKLOG B196): does perfboard's placement route at least 1 more connection than the
# engineer's placement under the same Freerouting? Each run in a fresh engine, --jobs of them at a time; our
# Freerouting build gives the same route on a busy machine too (D1c-T2c), so other work may run meanwhile, but
# times compare only between runs made one at a time on a quiet machine.
#   scripts/route-bar.sh <board> [--runs N] [--control-runs N] [--job JSON] [--label NAME] [--no-control]
#                        [--jobs N] [--busy N] [--budget-min N]
#                        [--router freerouting|loom]   (loom: our own router, M7-T6; its control is control-loom/)
#                        [--control-only]   (the engineer's placement only, no job seeds; M7b-T4)
#                        [--open-list]   (every routed row also holds the engine's list of open connections; Q45)
# (--control-runs: how often the engineer's placement is routed, default N; --budget-min: each route's safety
# stop in minutes, 1 to 1440, default 120.)
# (boards: multichannel, one-air-max, kit-dev-coldfire. A board whose seeds are held out from Loom until M7b's
# measured run (kit-dev-coldfire) needs --control-only with --router loom.)
# Output in build/route-bar/<board>/; details: adapters/mcp/src/d1demo/routebar.py.
# PERFBOARD_ENGINE: use a kept copy of the engine (build/Release/kept/<label>/perfboard-engine) for a long run,
# so a build beside it can't swap the program under it. It must sit under build/Release/, where KiCad finds
# its settings files; any other engine is refused. A kept copy looks for Freerouting under build/Release/tools/,
# so link build/tools/freerouting-2.5.0-linux-x64 there by hand first (BACKLOG B393).
# Needs scripts/build.sh, scripts/get-freerouting.sh and scripts/mcp-setup.sh first.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MCP="$ROOT/adapters/mcp"
[[ -x "$MCP/.venv/bin/python" ]] || { echo "route-bar: run scripts/mcp-setup.sh first" >&2; exit 1; }
# A relative PERFBOARD_ENGINE is meant from where the script was started, and the program runs from adapters/mcp.
ENGINE="$(realpath -m -- "${PERFBOARD_ENGINE:-$ROOT/build/Release/bin/perfboard-engine}")"
RELEASE="$(realpath -m -- "$ROOT/build/Release")"
[[ -x "$ENGINE" ]] || { echo "route-bar: no engine at $ENGINE: run scripts/build.sh first" >&2; exit 1; }
if [[ "$ENGINE" != "$RELEASE"/* ]]; then
  echo "route-bar: the engine must be under $RELEASE/ (KiCad finds its settings files there); keep a copy in $RELEASE/kept/<label>/. Got: $ENGINE" >&2
  exit 1
fi
# Only a path the caller named is handed on, so the default path keeps working as before.
[[ -n "${PERFBOARD_ENGINE:-}" ]] && export PERFBOARD_ENGINE="$ENGINE"
cd "$MCP"
PYTHONPATH="$MCP/build/gen:$MCP/src" exec "$MCP/.venv/bin/python" -m d1demo.routebar "$@"
