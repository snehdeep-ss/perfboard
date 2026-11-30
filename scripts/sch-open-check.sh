#!/usr/bin/env bash
# M8b3-T6 (the core of exit check 4 of docs/plan/milestones/M8b3-to-the-board.md): schematics saved for KiCad 10.0
# and 9.0 by KiCad's own downgrade open in those KiCads' own images, with the same netlist as ours. In the style of
# scripts/kicad-open-check.sh (the boards' check).
#
# The schematics:
#   - made by our own tools: the 3 review designs of the M8b plans (beacon-like, recovery_usb, rp2040), each drawn
#     by the worker's `run new` from its transactions (scripts/sch-readability.py's `prepare` makes the design
#     folders, --unnamed), once step by step ("steps") and once with one re-layout at the end ("tidy");
#   - the same 3 designs drawn as NEW schematics with a name through the adapter's tools and saved as a user's
#     session saves them (by name: the files and the project file's root entry renamed), for 10.0 and 9.0; and
#     those copies with the project file as it was before the root entry followed the name ("before": shown);
#   - KiCad's demo schematics: every project root of scripts/sch-crosscheck.sh's list (on copies; the demos are
#     never touched), or only the folders named with --only.
# For each: our netlist (`perfboard-schematic netlist --kicad-netlist`: KiCad's own exporter in our process, no
# footprint service), then `perfboard-schematic save-copy --kicad-target` for 10.0 and 9.0, the 10.0 copy twice in
# two processes (same bytes). Then KiCad 10.0's and 9.0's official images run `kicad-cli sch export netlist
# --format kicadsexpr` and `kicad-cli sch erc` on each copy for that release, with an empty footprint table (no
# footprint libraries on either side, as sch-crosscheck.sh), and scripts/sch-open-check.py judges: the copy was
# written (or KiCad's refusal is named), the image's kicad-cli read it (exit 0), its parts and its nets by
# connectivity equal ours.
#
#   scripts/sch-open-check.sh [--label NAME] [--only <demo folder>]... [--no-made]
# Output: build/sch-open-check/<label>/ (summary.md, summary.json, items/<id>/ with each run's files and logs).
# Exit 0 when every made design's KiCad 10.0 copy (unnamed and named) and every named 9.0 copy opens with the same
# netlist; 1 if one does not; 2 on a bad
# command line or a failed build or setup. The demos' results are shown and counted, the lead judges them.
# Containers run as: rootless Podman, public images only, `--network none`, no published ports, no --privileged,
# no restart policy; refused beside a live `quiet` marker. An image that is on the machine already is used as it
# is and kept; one this script pulls (about 2 GB) is removed after its release's run, so only one is pulled at a
# time (the machine's disk is short). For the build machine. Needs scripts/build.sh first.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/Release"
MCP="$ROOT/adapters/mcp"
DEMOS="$ROOT/third_party/kicad/demos"
RELEASES=(10.0 9.0)
REVIEW=(beacon-like recovery_usb rp2040)
label="latest"
ONLY=()
MADE=1
while (($#)); do
  case "$1" in
    --label) [[ $# -ge 2 ]] || { echo "sch-open-check: --label needs a value" >&2; exit 2; }; label="$2"; shift 2 ;;
    --only) [[ $# -ge 2 ]] || { echo "sch-open-check: --only needs a demo folder" >&2; exit 2; }; ONLY+=("$2"); shift 2 ;;
    --no-made) MADE=0; shift ;;
    *) echo "sch-open-check: unknown argument $1" >&2; exit 2 ;;
  esac
done
[[ "$label" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "sch-open-check: a label is letters, digits, . _ -" >&2; exit 2; }
[[ -f "$BUILD/build.ninja" ]] || { echo "sch-open-check: no build in $BUILD: run scripts/build.sh first" >&2; exit 2; }
command -v podman > /dev/null || { echo "sch-open-check: needs rootless podman" >&2; exit 2; }
now=$(date -u +%s)
for marker in "$HOME"/machine-owners/*.txt; do
  [[ -f "$marker" ]] || continue
  kind=$(sed -n 's/^kind=//p' "$marker"); end=$(sed -n 's/^end=//p' "$marker")
  if [[ "$kind" == quiet && -n "$end" ]] && (( $(date -u -d "$end" +%s) > now )); then
    echo "sch-open-check: a live quiet marker ($(basename "$marker")): no containers beside it" >&2; exit 2
  fi
done
[[ -x "$MCP/.venv/bin/python" ]] || { echo "sch-open-check: run scripts/mcp-setup.sh first" >&2; exit 2; }
cmake --build "$BUILD" --target perfboard-schematic perfboard-engine kicad-cli eeschema_kiface cvpcb_kiface -j "${JOBS:-$(nproc)}" \
  > /dev/null || { echo "sch-open-check: the build failed" >&2; exit 2; }
WORKER="$BUILD/bin/perfboard-schematic"
CLI="$BUILD/kicad/kicad-cli"

OUT="$ROOT/build/sch-open-check/$label"
# podman unshare: a file the image wrote as another user of its own (fontconfig's cache) is removed too.
podman unshare rm -rf "$OUT"
mkdir -p "$OUT/items" "$OUT/cfg"
images=()
cleanup() {
  for image in ${images[@]+"${images[@]}"}; do podman rmi --force "$image" > /dev/null 2>&1 || true; done
}
trap cleanup EXIT

# One command with a fresh, empty KiCad config (as sch-crosscheck.sh), its output into <log>.log and its exit code
# into <log>.exit. $1: the log's path without extension; the rest: the command.
run() {
  local log="$1"
  shift
  local cfg
  cfg="$(mktemp -d "$OUT/cfg/run.XXXXXX")"
  mkdir -p "$cfg/config" "$cfg/cache" "$cfg/docs" "$cfg/engine"
  local code=0
  env -u DISPLAY -u WAYLAND_DISPLAY KICAD_RUN_FROM_BUILD_DIR=1 KICAD_CONFIG_HOME="$cfg/config" \
    KICAD_CACHE_HOME="$cfg/cache" KICAD_DOCUMENTS_HOME="$cfg/docs" PERFBOARD_ENGINE_DATA="$cfg/engine" \
    timeout 3600 "$@" > "$log.log" 2>&1 || code=$?
  echo "$code" > "$log.exit"
  rm -rf "$cfg"
}

# Our side for one schematic: $1 the item's id, $2 its kind ("made" or "demo"), $3 its root sheet.
ours() {
  local id="$1" kind="$2" root="$3"
  local o="$OUT/items/$id"
  mkdir -p "$o"
  printf '%s\t%s\t%s\n' "$id" "$kind" "$(basename "$root")" >> "$OUT/items.tsv"
  run "$o/netlist" "$WORKER" netlist "$root" --out "$o/ours.txt" --kicad-netlist "$o/ours.net"
  for release in "${RELEASES[@]}"; do
    run "$o/save-$release" "$WORKER" save-copy "$root" "$o/kicad-$release" --kicad-target "$release"
  done
  run "$o/save-10.0-again" "$WORKER" save-copy "$root" "$o/kicad-10.0-again" --kicad-target 10.0
  # The same-bytes check's hashes, taken now: KiCad's kicad-cli in the image writes its own view settings
  # (.kicad_prl) beside the copy it reads.
  for copy in kicad-10.0 kicad-10.0-again; do
    [[ -d "$o/$copy" ]] && (cd "$o/$copy" && find . -type f -print0 | sort -z | xargs -0 -r sha256sum) > "$o/$copy.sha"
  done
  printf '   %s:' "$id"
  for step in netlist save-10.0 save-9.0 save-10.0-again; do printf ' %s %s' "$step" "$(cat "$o/$step.exit")"; done
  printf '\n'
}

: > "$OUT/items.tsv"
if [[ $MADE == 1 ]]; then
  echo "== the made designs (scripts/sch-readability.py prepare --unnamed, then run new)"
  WORK="$OUT/work"
  python3 "$ROOT/scripts/sch-readability.py" prepare --work "$WORK" --kicad-cli "$CLI" --demos "$DEMOS" --unnamed \
    > "$OUT/prepare.log" 2>&1 || { echo "sch-open-check: prepare failed (see $OUT/prepare.log)" >&2; exit 2; }
  for design in "${REVIEW[@]}"; do
    folder="$WORK/designs/$design"
    [[ -f "$folder/transactions.jsonl" ]] || { echo "sch-open-check: no transactions for $design" >&2; exit 2; }
    for drawing in steps tidy; do
      id="made_${design}_$drawing"
      made="$OUT/made/$id"
      mkdir -p "$made"
      grep -v '^#' "$folder/transactions.jsonl" | grep -v '^[[:space:]]*$' > "$made/requests.jsonl"
      [[ $drawing == tidy ]] && echo '{"layout": {}}' >> "$made/requests.jsonl"
      run "$made/run" "$WORKER" run new "$made/requests.jsonl" --save-copy "$made/newest"
      root="$(find "$made/newest" -maxdepth 1 -name '*.kicad_pro' | head -1)"
      [[ -n "$root" ]] || { echo "sch-open-check: $id: run new saved no project (see $made/run.log)" >&2; exit 2; }
      ours "$id" made "${root%.kicad_pro}.kicad_sch"
    done
  done

  # Named copies (the reviewer's gap of 2026-11-30): each made design drawn again as a NEW schematic with a name,
  # through the adapter's own tools, and saved as a user's session saves it (adapters/mcp/tests/
  # named_schematic.py): save_schematic for 10.0, the session's Export for 9.0. Ours: the unnamed run's netlist of
  # the same design. Also "before": the same copy with the project file as it was before the renamed root sheet was
  # followed in it (the root entry and the project's own name back to perfboard.*), shown, not judged.
  echo "== the made designs as named new schematics (the adapter's tools)"
  NAMED="$OUT/named-root"
  mkdir -p "$NAMED"
  for design in "${REVIEW[@]}"; do
    for drawing in steps tidy; do
      made="$OUT/items/made_${design}_$drawing"
      name="$design-$drawing"
      id="named_${design}_$drawing"
      o="$OUT/items/$id"
      mkdir -p "$o"
      tidy=()
      [[ $drawing == tidy ]] && tidy=(--tidy)
      run "$o/named" env PYTHONPATH="$MCP/build/gen:$MCP/src:$MCP/tests" "$MCP/.venv/bin/python" \
        "$MCP/tests/named_schematic.py" --board-root "$NAMED" --design "$WORK/designs/$design/transactions.jsonl" \
        --name "$name" "${tidy[@]}"
      cp "$made/ours.net" "$made/netlist.exit" "$o/"
      for release in "${RELEASES[@]}"; do
        short="${release%.0}"
        if [[ -d "$NAMED/perfboard-out/$name-$short" ]]; then
          cp -a "$NAMED/perfboard-out/$name-$short" "$o/kicad-$release"
          echo 0 > "$o/save-$release.exit"
        else
          cat "$o/named.exit" > "$o/save-$release.exit"
          cp "$o/named.log" "$o/save-$release.log"
        fi
      done
      printf '%s\t%s\t%s\n' "$id" named "$name.kicad_sch" >> "$OUT/items.tsv"
      printf '   %s: named run %s\n' "$id" "$(cat "$o/named.exit")"
      # Before: the project file as the engine wrote it until the fix (its two names left as perfboard.*).
      b="$OUT/items/before_${design}_$drawing"
      mkdir -p "$b"
      cp "$made/ours.net" "$made/netlist.exit" "$b/"
      for release in "${RELEASES[@]}"; do
        [[ -d "$o/kicad-$release" ]] || continue
        cp -a "$o/kicad-$release" "$b/kicad-$release"
        sed -i -e "s/\"$name\.kicad_sch\"/\"perfboard.kicad_sch\"/" -e "s/\"$name\.kicad_pro\"/\"perfboard.kicad_pro\"/" \
          "$b/kicad-$release/$name.kicad_pro"
        echo 0 > "$b/save-$release.exit"
      done
      printf '%s\t%s\t%s\n' "before_${design}_$drawing" before "$name.kicad_sch" >> "$OUT/items.tsv"
    done
  done
fi

echo "== KiCad's demo schematics (copies)"
mapfile -t PROJECTS < <(sed -n "/^PROJECTS=\"\$(cat <<'EOF'$/,/^EOF$/p" "$ROOT/scripts/sch-crosscheck.sh" | sed '1d;$d')
[[ ${#PROJECTS[@]} -gt 0 ]] || { echo "sch-open-check: no project list in scripts/sch-crosscheck.sh" >&2; exit 2; }
for line in "${PROJECTS[@]}"; do
  folder="${line%%$'\t'*}"
  rootrel="${line#*$'\t'}"
  if [[ ${#ONLY[@]} -gt 0 ]]; then
    wanted=0
    for f in "${ONLY[@]}"; do [[ "$f" == "$folder" ]] && wanted=1; done
    [[ $wanted == 1 ]] || continue
  fi
  id="demo_$(printf '%s' "${rootrel%.kicad_sch}" | tr '/ ' '__')"
  copy="$OUT/demos/$id"
  mkdir -p "$copy"
  cp -a "$DEMOS/$folder" "$copy/"
  ours "$id" demo "$copy/$rootrel"
done

for release in "${RELEASES[@]}"; do
  image="docker.io/kicad/kicad:$release"
  echo "== KiCad $release ($image)"
  : > "$OUT/list-$release.tsv"
  while IFS=$'\t' read -r id kind name; do
    [[ -f "$OUT/items/$id/kicad-$release/$name" ]] && printf '%s\t%s\n' "$id" "$name" >> "$OUT/list-$release.tsv"
  done < "$OUT/items.tsv"
  # KiCad's settings in the image: a fresh folder with an empty footprint table, so kicad-cli finds no footprint
  # library (sch-crosscheck.sh's rule: with one, it leaves out pins that are no pad of their footprint, B513).
  home="$OUT/home-$release"
  mkdir -p "$home/config/$release"
  printf '(fp_lib_table\n  (version 7)\n)\n' > "$home/config/$release/fp-lib-table"
  pulled=0
  if ! podman image exists "$image"; then
    images+=("$image")
    pulled=1
    podman pull -q "$image" > /dev/null
  fi
  podman run --rm --network none --userns=keep-id -v "$OUT":/w -w /w -e HOME="/w/home-$release" \
    -e KICAD_CONFIG_HOME="/w/home-$release/config" "$image" bash -c '
      release="$1"
      kicad-cli version > "/w/kicad-cli-$release.txt" 2>&1 || true
      while IFS=$'"'"'\t'"'"' read -r id name; do
        o="/w/items/$id"
        copy="$o/kicad-$release/$name"
        code=0
        kicad-cli sch export netlist --format kicadsexpr -o "$o/theirs-$release.net" "$copy" \
          > "$o/theirs-netlist-$release.log" 2>&1 || code=$?
        echo "$code" > "$o/theirs-netlist-$release.exit"
        code=0
        kicad-cli sch erc --format json --severity-all --units mm -o "$o/theirs-erc-$release.json" "$copy" \
          > "$o/theirs-erc-$release.log" 2>&1 || code=$?
        echo "$code" > "$o/theirs-erc-$release.exit"
      done < "/w/list-$release.tsv"' _ "$release"
  podman unshare chown -R 0:0 "$OUT" # every file the image wrote is ours again (0 is our own user there)
  [[ $pulled == 1 ]] && { podman rmi --force "$image" > /dev/null 2>&1 || true; }
  echo "   $(wc -l < "$OUT/list-$release.tsv") copies read"
done

python3 -I "$ROOT/scripts/sch-open-check.py" "$OUT"
