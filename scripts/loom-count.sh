#!/usr/bin/env bash
# The count sheet (M7b-T3): Loom routes several placements, each twice, and one table shows the counts (left,
# vias, copper findings, the track list's hash) beside Freerouting's saved rows. M7b-T9: also Loom's own count
# of what is left (it must equal KiCad's), what the first pass, the passes and the fallback drew, what our own
# check refused, and the cross-check's differences: every engine is started with `serve --loom-cross-check`,
# so an engine kept before T9 can't make a sheet, and the step's time includes the check. A "Check:" line names
# the rows to look at. The two hashes of a placement must be equal, or the sheet says VOID and this exits 1.
# Times are shown, never judged. The rule: "The count-run rule" in docs/plan/milestones/M7b-loom-stage1.md.
#   scripts/loom-count.sh --label <name> [--boards a,b] [--placements control,1,2,3] [--jobs N]
#                         [--engine PATH] [--compare <label>] [--fallback on|off]
# --fallback (M7b-T8): Loom's fallback on or off in every route job; left out, the jobs say nothing and the
# engine's default holds (off since M7b's Q18 a). The sheet's "Router:" line says which. An engine kept
# before M7b-T8's second commit doesn't know the switch and ignores it: use one built since.
# --engine: use a kept copy of the engine (build/Release/kept/<label>/perfboard-engine), so a build beside
# the run can't swap the program under it. It must sit under build/Release/, where KiCad finds its settings
# files; any other engine is refused. The held-out rows (One-Air-Max's seeds 4 and 5, M7c's Q32 a) are
# refused. Output in build/loom-count/<label>/ (runs.jsonl, sheet.md). Details:
# adapters/mcp/src/d1demo/countsheet.py.
# Needs scripts/build.sh (or --engine) and scripts/mcp-setup.sh first.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MCP="$ROOT/adapters/mcp"
[[ -x "$MCP/.venv/bin/python" ]] || { echo "loom-count: run scripts/mcp-setup.sh first" >&2; exit 1; }
RELEASE="$(realpath -m -- "$ROOT/build/Release")"
# A relative --engine is meant from where the script was started, and the program runs from adapters/mcp.
args=()
engine=""
while (($#)); do
  if [[ "$1" == "--engine" && $# -ge 2 ]]; then
    engine="$(realpath -m -- "$2")"
    args+=("$1" "$engine")
    shift 2
  elif [[ "$1" == --engine=* ]]; then
    engine="$(realpath -m -- "${1#--engine=}")"
    args+=("--engine=$engine")
    shift
  else
    args+=("$1")
    shift
  fi
done
# With no --engine, the program uses PERFBOARD_ENGINE if it is set: the same rule applies to it.
[[ -z "$engine" && -n "${PERFBOARD_ENGINE:-}" ]] && engine="$(realpath -m -- "$PERFBOARD_ENGINE")"
if [[ -n "$engine" && "$engine" != "$RELEASE"/* ]]; then
  echo "loom-count: the engine must be under $RELEASE/ (KiCad finds its settings files there); keep a copy in $RELEASE/kept/<label>/. Got: $engine" >&2
  exit 1
fi
cd "$MCP"
PYTHONPATH="$MCP/build/gen:$MCP/src" exec "$MCP/.venv/bin/python" -m d1demo.countsheet "${args[@]}"
