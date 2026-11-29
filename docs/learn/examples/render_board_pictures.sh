#!/usr/bin/env bash
# Makes the real board pictures that draw_pictures.py pastes together, in build/learn-pics/. Works on copies, through
# a private engine on its own socket. The One-Air-Max runs come from scripts/head-to-head.sh playbook sk-t10c 3 one-air-max.
# The mixer's route takes about a minute.
#   docs/learn/examples/render_board_pictures.sh
set -u
cd "$(dirname "$0")/../../.." || exit 1
OUT="$PWD/build/learn-pics"
mkdir -p "$OUT/boards"
E=build/Release/bin/perfboard-engine
C=build/Release/bin/perfboard-client
SOCK="unix:$OUT/engine.sock"
RUNS=build/head-to-head/sk-t10c

copy() { # name, source board: a copy with its project file beside it, in the folder the engine may open
  mkdir -p "$OUT/boards/$1"
  cp "$2" "$OUT/boards/$1/$1.kicad_pcb"
  [ -f "${2%.kicad_pcb}.kicad_pro" ] && cp "${2%.kicad_pcb}.kicad_pro" "$OUT/boards/$1/$1.kicad_pro"
}
copy oam-engineer third_party/kicad/demos/openair-max/One-Air-Max.kicad_pcb
copy oam-with3 "$RUNS/one-air-max-full-3/routed.kicad_pcb"
copy mc-engineer third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb
copy mc-freerouting third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb

"$E" serve --board-root "$OUT/boards" --listen "$SOCK" > "$OUT/serve.log" 2>&1 &
trap 'kill $! 2>/dev/null; rm -f "$OUT/engine.sock"' EXIT
for _ in $(seq 1 100); do [ -S "$OUT/engine.sock" ] && break; sleep 0.1; done

run() { # board, request lines
  printf '%s\n' "$2" > "$OUT/$1.jsonl"
  "$C" run "$SOCK" "$OUT/boards/$1/$1.kicad_pcb" "$OUT/$1.jsonl" > "$OUT/$1.reply" 2> "$OUT/$1.err" || echo "$1 failed, see $OUT/$1.err"
}

# One-Air-Max around L1 and U5, x 166-190 mm, y 50-74 mm: back copper, front copper, then the front mask's shapes.
REGION='{"min": {"x_nm": 166000000, "y_nm": 50000000}, "max": {"x_nm": 190000000, "y_nm": 74000000}}'
for name in oam-engineer oam-with3; do
  run "$name" "{\"render\": {\"out\": \"$OUT/$name-strips.png\", \"request\": {\"region\": $REGION, \"layers\": [2, 0, 1], \"width_px\": 800}}}"
done

# The mixer's bottom layer: the engineer's copper, then Freerouting's on the same placement.
run mc-engineer "{\"render\": {\"out\": \"$OUT/mc-engineer-full.png\", \"request\": {\"width_px\": 900, \"layers\": [2]}}}"
run mc-freerouting "{\"route\": {\"intent\": \"the course: Freerouting on the engineer's placement\", \"clear_existing\": true, \"time_budget_ms\": 600000}}
{\"render\": {\"out\": \"$OUT/mc-freerouting-full.png\", \"request\": {\"width_px\": 900, \"layers\": [2]}}}"
