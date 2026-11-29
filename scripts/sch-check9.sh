#!/usr/bin/env bash
# M8b2-T9: exit check 9's two compares (docs/plan/milestones/M8b2-readable-drawing.md, "Exit checks"), from files
# alone, so each can be run again on the laptop from fetched copies:
#
#   scripts/sch-check9.sh engine <engine-commands.txt> <checkout root>
#       The file is `ninja -t commands perfboard-engine`. The checkout's root is taken out of every line first
#       (its own folder name holds "perfboard-schematic", and -DPERFBOARD_ROOT=... names it too), then the
#       commands that build the schematic's code are counted: our worker and its KiCad half
#       (src/perfboard/kicad_sch/, apps/schematic/, bin/perfboard-schematic) and KiCad's eeschema/. Exit 0 when
#       the count is 0.
#   scripts/sch-check9.sh hashes <sheet.md>
#       The nine Loom track-list hashes of a count sheet (scripts/loom-count.sh), each row's first hash, against
#       EXPECTED below. Exit 0 only when all nine are there, each equal and each "(x2, equal)".
#
# EXPECTED holds today's hashes of main: the ten of `cloud-proof` as docs/plan/milestones/L1-launch.md lists them
# (the line "all ten track-list hashes equal `cloud-proof`", L1-F3), less one more board's, no longer used since
# 2026-11 (BACKLOG B947), but kit-dev-coldfire's, which the via fix changed by design at L1-V3 from
# `e34226c5` to `36492681` (L1-launch.md, "(2) The DRC after the placement ...
# holds": "kit-dev-coldfire engineer's `36492681` both (V3's and F1's: the via fix changed it from the first run's
# `e34226c5` by design)"; the public limits page's kit-dev-coldfire row has `36492681` too).
# There is no `set -e`: each compare must run to its end and print what it found.
set -uo pipefail
EXPECTED=(
  "multichannel engineer's 7e7dd611"
  "multichannel seed 1 784f776c"
  "multichannel seed 2 3e9c1879"
  "multichannel seed 3 231309e4"
  "one-air-max engineer's 23f280de"
  "one-air-max seed 1 009ee4e0"
  "one-air-max seed 2 f928d92f"
  "one-air-max seed 3 0af11f74"
  "kit-dev-coldfire engineer's 36492681"
)

engine() { # engine <commands file> <root>
  local file="$1" root="$2" all schematic
  [ -f "$file" ] && [ -n "$root" ] || { echo "sch-check9 engine: no file $file, or no root" >&2; return 2; }
  all="$(wc -l < "$file")"
  schematic="$(sed "s|$root||g" "$file" |
    grep -c -E 'src/perfboard/kicad_sch/|apps/schematic/|eeschema/|bin/perfboard-schematic')"
  echo "perfboard-engine: $all build commands; of them the schematic's: $schematic"
  [ "$schematic" -eq 0 ]
}

hashes() { # hashes <sheet.md>
  local sheet="$1" failed=0 want board found
  [ -f "$sheet" ] || { echo "sch-check9 hashes: no $sheet" >&2; return 2; }
  for want in "${EXPECTED[@]}"; do
    board="${want% *}"
    # A row: | board | placement | ... | `hash` (x2, equal) | ...
    found="$(awk -F'|' -v b="${board%% *}" -v p="${board#* }" '
      { gsub(/^ +| +$/, "", $2); gsub(/^ +| +$/, "", $3) }
      $2 == b && $3 == p { if (match($0, /`[0-9a-f]+` \([^)]*\)/)) { print substr($0, RSTART, RLENGTH); exit } }' "$sheet")"
    if [ "$found" = "\`${want##* }\` (x2, equal)" ]; then
      echo "equal     $board ${want##* }"
    else
      echo "DIFFERENT $board: expected ${want##* }, the sheet has ${found:-nothing}"
      failed=1
    fi
  done
  return "$failed"
}

case "${1:-}" in
  engine) [ "$#" -eq 3 ] || { echo "usage: scripts/sch-check9.sh engine FILE ROOT" >&2; exit 2; }; engine "$2" "$3" ;;
  hashes) [ "$#" -eq 2 ] || { echo "usage: scripts/sch-check9.sh hashes SHEET" >&2; exit 2; }; hashes "$2" ;;
  *) echo "usage: scripts/sch-check9.sh engine FILE ROOT | hashes SHEET" >&2; exit 2 ;;
esac
