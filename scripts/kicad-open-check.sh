#!/usr/bin/env bash
# L1's exit check 7 (L1-T3): boards saved by save_board open in the user's own KiCad. For multichannel,
# One-Air-Max, ecc83 and pic_programmer (each from its original demo file), two ways: the adapter opens it, routes it
# (Loom, tracks cleared) or nudges one part 0.1 mm (the engineer's tracks and vias kept), runs our full DRC and
# saves it with save_board (for the KiCad release of the demo's file); then KiCad 9.0's
# and 10.0's official container images open each saved board: it opens; its counts of parts, tracks, arcs,
# vias, zones and filled polygons equal ours; and their kicad-cli DRC counts by type are printed beside ours
# (shown, not compared: BACKLOG B471).
#   scripts/kicad-open-check.sh [--label NAME] [--engine PATH]
# Output: build/kicad-open-check/<label>/ (table.md; ours.json; facts-<release>.jsonl; drc-<release>-<board>.json;
# the saved boards under boards/routed/ and boards/kept/). Exit 1 if a saved file writes an item ID twice that
# its original didn't, if a board isn't saved for a KiCad release, doesn't open in a KiCad that reads its file,
# or a count differs.
# Containers run as: rootless Podman, public images only, `--network none`, no published ports,
# no --privileged, no restart policy; refused beside a live `quiet` marker; the two images are removed after
# the run. For the build machine (it fetches the images, about 2 GB each). Needs scripts/build.sh (or --engine:
# a kept engine under build/Release/) and scripts/mcp-setup.sh first. Details: adapters/mcp/src/d1demo/opencheck.py
# and scripts/kicad_board_facts.py (run inside the images).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MCP="$ROOT/adapters/mcp"
RELEASES=(9.0 10.0)
engine="$ROOT/build/Release/bin/perfboard-engine"
label="latest"
while (($#)); do
  case "$1" in
    --engine)
      [[ $# -ge 2 ]] || { echo "kicad-open-check: --engine needs a value" >&2; exit 2; }
      engine="$(realpath -m -- "$2")"; shift 2 ;;
    --label)
      [[ $# -ge 2 ]] || { echo "kicad-open-check: --label needs a value" >&2; exit 2; }
      label="$2"; shift 2 ;;
    *) echo "kicad-open-check: unknown argument $1" >&2; exit 2 ;;
  esac
done
[[ "$label" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "kicad-open-check: a label is letters, digits, . _ -" >&2; exit 2; }
[[ -x "$MCP/.venv/bin/python" ]] || { echo "kicad-open-check: run scripts/mcp-setup.sh first" >&2; exit 1; }
[[ -x "$engine" ]] || { echo "kicad-open-check: no engine at $engine (scripts/build.sh)" >&2; exit 1; }
[[ "$engine" == "$(realpath -m -- "$ROOT/build/Release")"/* ]] \
  || { echo "kicad-open-check: the engine must sit under build/Release/" >&2; exit 2; }
command -v podman > /dev/null || { echo "kicad-open-check: needs rootless podman" >&2; exit 1; }
# No container beside a live `quiet` marker (a timing run must have the machine alone).
now=$(date -u +%s)
for marker in "$HOME"/machine-owners/*.txt; do
  [[ -f "$marker" ]] || continue
  kind=$(sed -n 's/^kind=//p' "$marker"); end=$(sed -n 's/^end=//p' "$marker")
  if [[ "$kind" == quiet && -n "$end" ]] && (( $(date -u -d "$end" +%s) > now )); then
    echo "kicad-open-check: a live quiet marker ($(basename "$marker")): no containers beside it" >&2; exit 1
  fi
done

out="$ROOT/build/kicad-open-check/$label"
rm -rf "$out"
mkdir -p "$out"
data="$(mktemp -d "${TMPDIR:-/tmp}/perfboard-open-check-XXXXXX")"
images=()
cleanup() {
  rm -rf "$data"
  for image in ${images[@]+"${images[@]}"}; do podman rmi --force "$image" > /dev/null 2>&1 || true; done
}
trap cleanup EXIT

echo "== save: the adapter routes and saves each board (engine $engine)"
(cd "$MCP" && HOME="$data" PERFBOARD_ENGINE="$engine" PYTHONPATH="$MCP/build/gen:$MCP/src" \
  "$MCP/.venv/bin/python" -m d1demo.opencheck save --out "$out")
cp "$ROOT/scripts/kicad_board_facts.py" "$out/"
mapfile -t saved < <("$MCP/.venv/bin/python" -c '
import json, sys
for row in json.load(open(sys.argv[1])):
    print(row["board"], row["saved"])' "$out/ours.json")

for release in "${RELEASES[@]}"; do
  image="docker.io/kicad/kicad:$release"
  images+=("$image")
  echo "== KiCad $release ($image)"
  podman pull -q "$image" > /dev/null
  run() { podman run --rm --network none --userns=keep-id -v "$out":/w -w /w/boards "$image" "$@"; }
  files=()
  for row in "${saved[@]}"; do files+=("${row#* }"); done
  run python3 /w/kicad_board_facts.py "${files[@]}" > "$out/facts-$release.jsonl" 2> "$out/facts-$release.err" \
    || echo "   facts: exit $? (see facts-$release.err)"
  for row in "${saved[@]}"; do
    key="${row%% *}"; file="${row#* }"
    run kicad-cli pcb drc --format json --severity-all -o "/w/drc-$release-$key.json" "$file" \
      > "$out/drc-$release-$key.out" 2>&1 || echo "   $key: kicad-cli drc exit $? (see drc-$release-$key.out)"
  done
done

echo "== table"
cd "$MCP"
PYTHONPATH="$MCP/build/gen:$MCP/src" "$MCP/.venv/bin/python" -m d1demo.opencheck table --out "$out"
