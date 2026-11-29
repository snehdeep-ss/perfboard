#!/usr/bin/env bash
# Schematic cross-check (M8b-T3): exit checks 1 and 2 of the M8b plan (docs/plan/milestones/M8b-schematic-engine.md,
# "Exit checks", with exit check 2 as set at gate G1, the G1 note) on 16 demo folders: 35 projects (the plan's
# table has 17 and 36, with one more board, no longer used since 2026-11: BACKLOG B947), every project root of
# each folder (a root is the .kicad_sch named like a .kicad_pro beside it).
#
# For each project, on copies of its demo folder (third_party/kicad/demos/ is never touched):
#   - ours: `perfboard-schematic netlist` (the canonical netlist, and KiCad's own netlist text of the same load:
#     KiCad's exporter in process with no footprint service), then `save-copy` three times: A from the copy, B from
#     A, C from B, each in its own process, and A's netlist;
#   - KiCad's: `kicad-cli sch export netlist --format kicadsexpr` from our pin, on a second copy with every
#     fp-lib-table taken out (no footprint libraries on either side: the spike's L2, part 1; with them kicad-cli
#     leaves out pins that are not pads of their footprint, B513);
#   - every process gets its own fresh, empty KiCad config (kicad-cli: KICAD_CONFIG_HOME and friends; ours: its own
#     PERFBOARD_ENGINE_DATA), as scripts/drc-crosscheck.sh does.
# Then scripts/sch-crosscheck.py judges (it says how, line by line) and writes summary.md and summary.json.
#
# With --erc (M8b-T4): exit check 3 instead, on the same projects. For each, on copies of its demo folder (as they
# are, footprint tables kept): ours, `perfboard-schematic erc` twice (two processes); KiCad's, `kicad-cli sch erc
# --format json --severity-all` from our pin, on a second copy; each with its own fresh, empty KiCad config. Then
# scripts/sch-crosscheck-erc.py judges (counts by type, severity and exclusion; it says how) into
# build/sch-crosscheck-erc/.
#
# It first builds what it runs (perfboard-schematic, kicad-cli and the _eeschema and _cvpcb modules kicad-cli loads);
# nothing to do if they are up to date.
#
# Usage: scripts/sch-crosscheck.sh [--erc] [--only <demo folder>]...
# Output: build/sch-crosscheck/ (with --erc: build/sch-crosscheck-erc/): out/<project>/: each run's files and logs;
# summary.md, summary.json.
# Exits 0 only if every folder passes (both checks; with --erc, exit check 3; with --only: every folder named); 1 if
# one misses; 2 if a build or the setup fails.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/Release"
DEMOS="$ROOT/third_party/kicad/demos"
ONLY=()
ERC=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --erc) ERC=1; shift ;;
    --only) [[ $# -ge 2 ]] || { echo "sch-crosscheck: --only needs a demo folder" >&2; exit 2; }; ONLY+=("$2"); shift 2 ;;
    *) echo "sch-crosscheck: unknown option $1 (usage: $0 [--erc] [--only <demo folder>]...)" >&2; exit 2 ;;
  esac
done
[[ -f "$BUILD/build.ninja" ]] || { echo "sch-crosscheck: no build in $BUILD: run scripts/build.sh first" >&2; exit 2; }
cmake --build "$BUILD" --target perfboard-schematic kicad-cli eeschema_kiface cvpcb_kiface -j "${JOBS:-$(nproc)}" \
  || exit 2
WORKER="$BUILD/bin/perfboard-schematic"
CLI="$BUILD/kicad/kicad-cli"

# The 16 folders (the plan's table, less one: see above) and every project root in each:
# <folder><TAB><root, relative to demos/>.
# (From the M8b spike's demos.txt; royalblue54L_feather has a second project in nfc_antenna/, simulation 18.)
PROJECTS="$(cat <<'EOF'
cm5_minima	cm5_minima/CM5_MINIMA_3.kicad_sch
complex_hierarchy	complex_hierarchy/complex_hierarchy.kicad_sch
constraints	constraints/constraints.kicad_sch
ecc83	ecc83/ecc83-pp.kicad_sch
ecc83	ecc83/ecc83-pp_v2.kicad_sch
interf_u	interf_u/interf_u.kicad_sch
jetson-agx-thor-baseboard	jetson-agx-thor-baseboard/jetson-agx-thor-baseboard.kicad_sch
kit-dev-coldfire-xilinx_5213	kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213.kicad_sch
multichannel	multichannel/multichannel_mixer.kicad_sch
openair-max	openair-max/One-Air-Max.kicad_sch
pic_programmer	pic_programmer/pic_programmer.kicad_sch
royalblue54L_feather	royalblue54L_feather/RoyalBlue54L-Feather.kicad_sch
royalblue54L_feather	royalblue54L_feather/nfc_antenna/RoyalBlue54L-NFC-Antenna/RoyalBlue54L-NFC-Antenna.kicad_sch
simulation	simulation/amplifier-ac/amplifier-ac.kicad_sch
simulation	simulation/analog-multiplier/a-multi.kicad_sch
simulation	simulation/class-d/Class-D.kicad_sch
simulation	simulation/gain_control/mult_vca810.kicad_sch
simulation	simulation/generic_models/generic_opamp_bip.kicad_sch
simulation	simulation/ibis/ibis.kicad_sch
simulation	simulation/laser_driver/laser_driver.kicad_sch
simulation	simulation/power_supplies/LM317_power_supply/power_supply.kicad_sch
simulation	simulation/power_supplies/boost/smps-com.kicad_sch
simulation	simulation/power_supplies/buck_conv/buck_conv.kicad_sch
simulation	simulation/power_supplies/hv_converter/hv_converter.kicad_sch
simulation	simulation/power_supplies/royer/royer1.kicad_sch
simulation	simulation/q17/Q17ng.kicad_sch
simulation	simulation/rectifier/rectifier.kicad_sch
simulation	simulation/sallen_key/sallen_key.kicad_sch
simulation	simulation/subsheets/mainsheet.kicad_sch
simulation	simulation/up-down-counter/up-down-c.kicad_sch
simulation	simulation/v_i_sources/v_i_sources.kicad_sch
sonde xilinx	sonde xilinx/sonde xilinx.kicad_sch
tiny_tapeout	tiny_tapeout/tinytapeout-demo.kicad_sch
video	video/video.kicad_sch
vme-wren	vme-wren/vme-wren.kicad_sch
EOF
)"

wanted() {
  [[ ${#ONLY[@]} -eq 0 ]] && return 0
  local f
  for f in "${ONLY[@]}"; do [[ "$f" == "$1" ]] && return 0; done
  return 1
}

if [[ ${#ONLY[@]} -gt 0 ]]; then
  for f in "${ONLY[@]}"; do
    cut -f1 <<< "$PROJECTS" | grep -qxF "$f" || { echo "sch-crosscheck: no demo folder '$f' in the list" >&2; exit 2; }
  done
fi

OUTROOT="$ROOT/build/sch-crosscheck"
[[ $ERC == 1 ]] && OUTROOT="$ROOT/build/sch-crosscheck-erc"
WORK="$OUTROOT/work"
OUT="$OUTROOT/out"
CFG="$OUTROOT/cfg"
rm -rf "$WORK" "$OUT" "$CFG" "$OUTROOT/summary.md" "$OUTROOT/summary.json"
mkdir -p "$WORK" "$OUT" "$CFG"

# Runs one command with a fresh, empty KiCad config, output into <log>.log and its exit code into <log>.exit.
# $1: the log's path without extension; the rest: the command.
run() {
  local log="$1"
  shift
  local cfg
  cfg="$(mktemp -d "$CFG/run.XXXXXX")"
  mkdir -p "$cfg/config" "$cfg/cache" "$cfg/docs" "$cfg/engine"
  local code=0
  env KICAD_RUN_FROM_BUILD_DIR=1 KICAD_CONFIG_HOME="$cfg/config" KICAD_CACHE_HOME="$cfg/cache" \
    KICAD_DOCUMENTS_HOME="$cfg/docs" PERFBOARD_ENGINE_DATA="$cfg/engine" \
    timeout 3600 "$@" > "$log.log" 2>&1 || code=$?
  echo "$code" > "$log.exit"
  rm -rf "$cfg"
}

# sha256 of every file under a folder, by its path relative to the folder, sorted.
hash_folder() {
  (cd "$1" && find . -type f -print0 | sort -z | xargs -0 -r sha256sum)
}

: > "$OUT/projects.tsv"
while IFS=$'\t' read -r folder rootrel; do
  wanted "$folder" || continue
  id="$(printf '%s' "${rootrel%.kicad_sch}" | tr '/ ' '__')"
  printf '%s\t%s\t%s\n' "$id" "$folder" "$rootrel" >> "$OUT/projects.tsv"
  echo "== $id"
  ours="$WORK/$id/ours"
  cli="$WORK/$id/cli"
  mkdir -p "$ours" "$cli"
  cp -a "$DEMOS/$folder" "$ours/"
  root="$ours/$rootrel"
  name="$(basename "$rootrel")"
  o="$OUT/$id"
  mkdir -p "$o"

  if [[ $ERC == 1 ]]; then
    # Exit check 3: both copies as the demo is (kicad-cli as a user runs it), ours twice, in two processes.
    cp -a "$DEMOS/$folder" "$cli/"
    hash_folder "$ours/$folder" > "$o/source-before.sha"
    run "$o/erc-1" "$WORKER" erc "$root" --out "$o/erc-1.json"
    run "$o/erc-2" "$WORKER" erc "$root" --out "$o/erc-2.json"
    hash_folder "$ours/$folder" > "$o/source-after.sha"
    (cd "$ours/$folder" && find . -name '*.lck' | sort) > "$o/source-locks.txt"
    run "$o/kicad-cli" "$CLI" sch erc --format json --severity-all --units mm -o "$o/kicad-cli.json" "$cli/$rootrel"
    for step in erc-1 erc-2 kicad-cli; do
      printf '   %s: exit %s\n' "$step" "$(cat "$o/$step.exit")"
    done
    continue
  fi

  cp -a "$DEMOS/$folder" "$cli/"
  find "$cli" -name fp-lib-table -type f -delete   # no footprint libraries for kicad-cli either
  hash_folder "$ours/$folder" > "$o/source-before.sha"
  run "$o/netlist" "$WORKER" netlist "$root" --out "$o/netlist.txt" --kicad-netlist "$o/netlist.net"
  run "$o/save-A" "$WORKER" save-copy "$root" "$o/A"
  run "$o/netlist-A" "$WORKER" netlist "$o/A/$name" --out "$o/netlist-A.txt"
  run "$o/save-B" "$WORKER" save-copy "$o/A/$name" "$o/B"
  run "$o/save-C" "$WORKER" save-copy "$o/B/$name" "$o/C"
  hash_folder "$ours/$folder" > "$o/source-after.sha"
  (cd "$ours/$folder" && find . -name '*.lck' | sort) > "$o/source-locks.txt"

  run "$o/kicad-cli" "$CLI" sch export netlist --format kicadsexpr -o "$o/kicad-cli.net" "$cli/$rootrel"

  for step in netlist save-A netlist-A save-B save-C kicad-cli; do
    printf '   %s: exit %s\n' "$step" "$(cat "$o/$step.exit")"
  done
done <<< "$PROJECTS"

EXPECT=()
[[ ${#ONLY[@]} -eq 0 ]] && EXPECT=(--expect-all)   # the whole list: the judge checks that all 16 and 35 were judged
JUDGE="$ROOT/scripts/sch-crosscheck.py"
[[ $ERC == 1 ]] && JUDGE="$ROOT/scripts/sch-crosscheck-erc.py"
python3 -I "$JUDGE" "${EXPECT[@]}" "$OUTROOT"
