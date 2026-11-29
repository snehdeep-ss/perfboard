#!/usr/bin/env bash
# D1's demo page (D1-T18, exit checks 13, 14, 20), made again from scratch: for multichannel and One-Air-Max the
# three rows (the engineer's board as shipped; the same placement routed again by Freerouting; ours), multichannel's
# cycle timed over 5 runs, the finished boards saved as KiCad files and checked with kicad-cli built from our
# pinned KiCad, and the page.
#   scripts/d1-demo.sh    → docs/demo/d1/index.html, results.json, boards/; build/demo/d1/artifact.html
# Takes 20-30 minutes (Freerouting on One-Air-Max takes minutes). Needs scripts/build.sh,
# scripts/get-freerouting.sh and scripts/mcp-setup.sh first.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MCP="$ROOT/adapters/mcp"
BUILD="$ROOT/build/Release"
[[ -x "$MCP/.venv/bin/python" ]] || { echo "d1-demo: run scripts/mcp-setup.sh first" >&2; exit 1; }
[[ -f "$BUILD/build.ninja" ]] || { echo "d1-demo: run scripts/build.sh first" >&2; exit 1; }
cmake --build "$BUILD" --target perfboard-engine kicad-cli pcbnew_kiface -j "${JOBS:-$(nproc)}" > /dev/null
cd "$MCP"
PYTHONPATH="$MCP/build/gen:$MCP/src" exec "$MCP/.venv/bin/python" -m d1demo demo
