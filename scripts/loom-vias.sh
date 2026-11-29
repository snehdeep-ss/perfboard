#!/usr/bin/env bash
# The via sheet (M7c-T3): where Loom's vias come from, placement by placement, against Freerouting's and the
# engineer's board, and gate GA's shares (docs/plan/milestones/M7c-loom-stage2.md, "The count's items").
# Two halves:
#   scripts/loom-vias.sh make --label <name> [--boards one-air-max] [--placements control,1,2,3]
#                             [--jobs N] [--engine PATH] [--no-freerouting | --freerouting-from DIR]
#                             [--freerouting-file <board>-<placement>=PATH ...] [--kicad-cli PATH]
#                             [--expect-sheet <count sheet label>] [--add]
#   scripts/loom-vias.sh read --label <name>      (or --folder PATH: the sheet from a run folder, no engine)
# make: `perfboard-engine run` on each placement: Loom three times (twice with --loom-trace and --save-copy,
# once plain; one track list hash, or the sheet is VOID), Freerouting once by name with --save-copy and
# kicad-cli's DRC of the copy (zones refilled); then read. Before any route it checks that Freerouting is
# where the engine looks for it (build/Release/tools/ for a kept engine) and that kicad-cli has
# _pcbnew.kiface. The held-out rows (One-Air-Max's seeds 4 and 5, M7c's Q32 a) are refused before anything
# starts. read: gives each via of the final copper to a connection (the trace alone can't tell which survived;
# adapters/mcp/src/d1demo/viacount.py's header), shows the vias on no path as unassigned and the drawings the
# trace can't place for sure as "stage not known", then writes sheet.md and sheet.json. A trace with BACKLOG
# B438's new lines (an engine from M7c on) names the line that drew each via and each connection's chain:
# then the stage is read per via and those lines are checked against the track list (a misfit voids it).
# --engine: use a kept copy of the engine (build/Release/kept/<label>/perfboard-engine), so a build beside
# the run can't swap the program under it. It must sit under build/Release/, where KiCad finds its settings
# files; any other engine is refused. Output in build/loom-vias/<label>/. Details:
# adapters/mcp/src/d1demo/viasheet.py. Needs scripts/build.sh (or --engine), kicad-cli from our pin (as
# scripts/drc-crosscheck.sh builds it) unless --no-freerouting, and scripts/mcp-setup.sh first.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MCP="$ROOT/adapters/mcp"
[[ -x "$MCP/.venv/bin/python" ]] || { echo "loom-vias: run scripts/mcp-setup.sh first" >&2; exit 1; }
RELEASE="$(realpath -m -- "$ROOT/build/Release")"
# Relative paths are meant from where the script was started, and the program runs from adapters/mcp.
args=()
engine=""
while (($#)); do
  case "$1" in
    --engine | --kicad-cli | --freerouting-from | --folder)
      [[ $# -ge 2 ]] || { echo "loom-vias: $1 needs a value" >&2; exit 2; }
      value="$(realpath -m -- "$2")"
      [[ "$1" == --engine ]] && engine="$value"
      args+=("$1" "$value")
      shift 2
      ;;
    --freerouting-file)  # <board>-<placement>=PATH: the path is made absolute
      [[ $# -ge 2 && "$2" == *=* ]] || { echo "loom-vias: $1 needs <board>-<placement>=PATH" >&2; exit 2; }
      args+=("$1" "${2%%=*}=$(realpath -m -- "${2#*=}")")
      shift 2
      ;;
    --engine=* | --kicad-cli=* | --freerouting-from=* | --folder=*)
      value="$(realpath -m -- "${1#*=}")"
      [[ "$1" == --engine=* ]] && engine="$value"
      args+=("${1%%=*}=$value")
      shift
      ;;
    *)
      args+=("$1")
      shift
      ;;
  esac
done
# With no --engine, the program uses PERFBOARD_ENGINE if it is set: the same rule applies to it.
[[ -z "$engine" && -n "${PERFBOARD_ENGINE:-}" ]] && engine="$(realpath -m -- "$PERFBOARD_ENGINE")"
if [[ -n "$engine" && "$engine" != "$RELEASE"/* ]]; then
  echo "loom-vias: the engine must be under $RELEASE/ (KiCad finds its settings files there); keep a copy in $RELEASE/kept/<label>/. Got: $engine" >&2
  exit 1
fi
cd "$MCP"
PYTHONPATH="$MCP/build/gen:$MCP/src" exec "$MCP/.venv/bin/python" -m d1demo.viasheet "${args[@]}"
