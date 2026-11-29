#!/usr/bin/env bash
# The launch board bar (L1-T8, L1-T8b; the L1 plan's exit check 2, as replaced on 2026-11-19): on each launch
# board, what a launch user gets, and whether the answers are honest.
#   scripts/launch-boards.sh --label <name> --machine shared|alone [--boards a,b] [--jobs N]
#                            [--image IMAGE [--tool podman|docker]] [--compare <label>]
#                            [--kicad-cli PATH] [--no-long-route] [--page PATH]
#   scripts/launch-boards.sh --label <name> --machine shared|alone --place-only [--gap-mm G] [--boards a,b]
#                            [--jobs N]   # L1-P1 (Q75): our placement alone, once a board: place.md
#   scripts/launch-boards.sh --page-check <label> [--page PATH]   # exit check 2g, no engine, no new run
#   scripts/launch-boards.sh --from-folder <dir> [--public]       # the table of a saved run, no engine
# The boards: the three M7b boards and the open boards of tests/boards/open-boards.txt (fetch them first with
# scripts/get-open-boards.sh, on a build machine only). Per board: the board as shipped (DRC), the engineer's
# placement routed by Loom, and our placement (place_parts' defaults, seed 1) routed by Loom, each routed row
# twice in a fresh engine; a full DRC, the route answer as the MCP tool writes it, the connections left by net,
# and what save_board would write for the user's KiCad. One-Air-Max's held-out seeds (4 and 5) are never routed.
# Each run has a time limit (its route budget, for "ours" also the search's, plus 60 s): a run past it has its
# engine stopped (TERM, then KILL, the whole process group), is written "hung", and the bar goes on.
# The table shows exit check 2's lines a to f by row (pass, MISS, not judged yet, n/a), two columns that say how
# a placement was refused (L1-P1, L1-P2) and the physics. Line 2e sets apart, and counts, findings that name an
# old unlocked track or a pour waiting for a refill, by the engine's own item kinds (L1-T8c). The bar writes two
# tables: table.md, the public one (no internal names), and table-internal.md, the lead's.
# Line 2c is judged on the saved board by kicad-cli's own JSON DRC when
# --kicad-cli names our pinned build's kicad-cli (build/Release/kicad/kicad-cli, as scripts/drc-crosscheck.sh
# builds it; without it the line reads "not judged yet"), and always also by the engine's own DRC (a second
# column). The bar refuses to start if d1demo/launch_first_run.json (line 2f's numbers) is missing.
# --page-check judges line g against the limits page (the public page limits.md, L1-T9's). After the rows, the MCP
# adapter's `long_route` test runs once (B663; not with --image or --no-long-route). --machine says whether
# other jobs shared the machine (times are shown, never judged).
# Engines: the build tree's `serve` (as the MCP adapter starts it), with a HOME of its own made here, so its
# data folder is not the one other engines on the machine use; or, with --image, the image's engine in a
# container with no network (the container keeps its own HOME; Podman needs the real one). --compare puts
# another run's track list hashes beside this one's (the image against the build tree).
# Output: build/launch-boards/<label>/ (table.md, table-internal.md, runs.jsonl, a JSON per board, made.json, long_route.log).
# Details: adapters/mcp/src/d1demo/launchboards.py. Needs scripts/build.sh and scripts/mcp-setup.sh first (and
# the image for --image; --page-check and --from-folder need neither the build nor the image). The script runs
# from adapters/mcp, so give --page and --from-folder absolute paths.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MCP="$ROOT/adapters/mcp"
[[ -x "$MCP/.venv/bin/python" ]] || { echo "launch-boards: run scripts/mcp-setup.sh first" >&2; exit 1; }
if [[ -n "${PERFBOARD_ENGINE:-}" ]]; then
  echo "launch-boards: runs the build's own engine (or --image); unset PERFBOARD_ENGINE" >&2
  exit 1
fi
image=0
no_engine=0
for word in "$@"; do
  [[ "$word" == --image || "$word" == --image=* ]] && image=1
  [[ "$word" == --page-check || "$word" == --page-check=* || "$word" == --from-folder || "$word" == --from-folder=* ]] && no_engine=1
done
if [[ $image -eq 0 && $no_engine -eq 0 ]]; then
  [[ -x "$ROOT/build/Release/bin/perfboard-engine" ]] || { echo "launch-boards: run scripts/build.sh first" >&2; exit 1; }
  home="$(mktemp -d "${TMPDIR:-/tmp}/perfboard-launch-home.XXXXXX")"
  trap 'rm -rf "$home"' EXIT
  export HOME="$home"
fi
cd "$MCP"
PYTHONPATH="$MCP/build/gen:$MCP/src" "$MCP/.venv/bin/python" -m d1demo.launchboards "$@"
