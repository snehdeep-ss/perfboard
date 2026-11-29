#!/usr/bin/env bash
# Picture cross-check (D1-T3, exit check 9): our board pictures against KiCad's own, and against themselves.
#   - `perfboard-bench <board> --render` runs twice, in two processes: every picture (board.png, board.svg,
#     layer-fcu.png, layer-fcu.svg, region.png, region.svg, kicad-page.png, and D1-T15's marked.png and
#     marked.svg: two nets highlighted, DRC errors, decoupling pairs and fixed parts marked) must have the same
#     bytes both times, and each run
#     checks that the board's fingerprint and folder are unchanged and the renderer's scratch folder is empty.
#   - kicad-page.png (KiCad's page, 1:1, KiCad's options) must equal what `kicad-cli pcb export png` draws from
#     our pinned KiCad: --layers B.Cu --common-layers F.Cu,F.SilkS,Edge.Cuts --theme _builtin_default (our default
#     layers in the same order: the first at the bottom). Byte for byte, or failing that pixel for pixel.
#   - kicad-cli runs on a COPY of the board folder in a temp folder, with its own empty config folder, as in
#     scripts/drc-crosscheck.sh. The script first builds what it runs.
# Usage: scripts/render-crosscheck.sh [<tier> ...]      (default: core)
# Output: build/render-crosscheck/<board>/ (run1/, run2/, kicad-cli/, the reports) and summary.md. Exits
# non-zero if a build fails, a picture differs between the two runs, a run reports a problem, or a kicad-cli
# picture differs from ours.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/Release"
BENCH="$BUILD/bin/perfboard-bench"
OUT="$ROOT/build/render-crosscheck"
TIERS=("$@")
[[ "${#TIERS[@]}" -gt 0 ]] || TIERS=(core)
LIST="$("$ROOT/scripts/corpus-boards.sh" "${TIERS[@]}")"   # fails here if the list is broken
mapfile -t BOARDS <<< "$LIST"
[[ -f "$BUILD/build.ninja" ]] || { echo "no build in $BUILD: run scripts/build.sh first" >&2; exit 1; }
cmake --build "$BUILD" --target perfboard-bench kicad-cli pcbnew_kiface -j "${JOBS:-$(nproc)}"
CLI="$BUILD/kicad/kicad-cli"

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/config" "$TMP/cache" "$TMP/docs"
rm -rf "$OUT"
mkdir -p "$OUT"

failed=0
for b in "${BOARDS[@]}"; do
  name="$(basename "$b" .kicad_pcb)"
  echo "== $name"
  dir="$OUT/$name"
  mkdir -p "$dir/kicad-cli"
  for run in run1 run2; do
    "$BENCH" "$b" --render "$dir/$run" > "$dir/$run.json" 2> "$dir/$run.err" \
      || { echo "   perfboard-bench --render failed ($run, see $dir/$run.err)"; failed=1; }
  done
  copy="$TMP/boards/$name"
  mkdir -p "$copy"
  tar -C "$(dirname "$b")" -cf - . | tar -C "$copy" -xf -
  KICAD_RUN_FROM_BUILD_DIR=1 KICAD_CONFIG_HOME="$TMP/config" KICAD_CACHE_HOME="$TMP/cache" \
    KICAD_DOCUMENTS_HOME="$TMP/docs" "$CLI" pcb export png --layers B.Cu --common-layers F.Cu,F.SilkS,Edge.Cuts \
      --theme _builtin_default -o "$dir/kicad-cli/" "$copy/$(basename "$b")" > "$dir/kicad-cli.log" 2>&1 \
    || { echo "   kicad-cli failed (see $dir/kicad-cli.log)"; failed=1; }
done

python3 -I - "$OUT" "${BOARDS[@]}" <<'PY' || failed=1
import glob, json, os, struct, sys, zlib

out, boards = sys.argv[1], sys.argv[2:]

def pixels(path):
    """The decoded pixels of an 8-bit RGB or RGBA PNG, as bytes (the PNG filters undone)."""
    data = open(path, "rb").read()
    pos, idat, width, height, kind = 8, b"", 0, 0, 0
    while pos < len(data):
        length, chunk = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        if chunk == b"IHDR":
            width, height, depth, kind = struct.unpack(">IIBB", body[:10])
            if depth != 8 or kind not in (2, 6):
                raise SystemExit(f"{path}: only 8-bit RGB/RGBA PNGs are compared")
        elif chunk == b"IDAT":
            idat += body
        pos += 12 + length
    raw, step = zlib.decompress(idat), 4 if kind == 6 else 3
    stride, rows, prev = width * step, [], bytearray(width * step)
    for y in range(height):
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        f = raw[y * (stride + 1)]
        for i in range(stride):
            a = line[i - step] if i >= step else 0
            b = prev[i]
            c = prev[i - step] if i >= step else 0
            if f == 1: line[i] = (line[i] + a) & 255
            elif f == 2: line[i] = (line[i] + b) & 255
            elif f == 3: line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(bytes(line))
        prev = line
    return (width, height, kind), b"".join(rows)

problems, lines = [], ["| board | picture | size | dpi | bytes | same in 2 processes | median ms |", "|---|---|---|---|---|---|---|"]
for board in boards:
    name = os.path.basename(board)[: -len(".kicad_pcb")]
    d = os.path.join(out, name)
    try:
        runs = [json.load(open(os.path.join(d, f"{r}.json"))) for r in ("run1", "run2")]
    except (OSError, ValueError):
        problems.append(f"{name}: no render report"); continue
    for r, report in zip(("run1", "run2"), runs):
        for check in ("fingerprint_unchanged", "board_folder_unchanged", "scratch_empty"):
            if not report[check]:
                problems.append(f"{name} {r}: {check} is false")
    for image in runs[0]["images"]:
        n = image["name"]
        same = open(os.path.join(d, "run1", n), "rb").read() == open(os.path.join(d, "run2", n), "rb").read()
        if not same:
            problems.append(f"{name}: {n} differs between the two processes")
        if not all(i["repeatable"] for r in runs for i in r["images"] if i["name"] == n):
            problems.append(f"{name}: {n} differs between repeats in one process")
        ms = sorted(i["median_ms"] for r in runs for i in r["images"] if i["name"] == n)
        size = f'{image["width_px"]} x {image["height_px"]}' if image["width_px"] else "vector"
        lines.append(f'| {name} | {n} | {size} | {image["dpi"] or ""} | {image["bytes"]:,} | {same} | {ms[0]:.1f}-{ms[-1]:.1f} |')
    ours = os.path.join(d, "run1", "kicad-page.png")
    theirs = glob.glob(os.path.join(d, "kicad-cli", "*.png"))
    if len(theirs) != 1:
        problems.append(f"{name}: kicad-cli made {len(theirs)} pictures, expected 1"); continue
    if open(ours, "rb").read() == open(theirs[0], "rb").read():
        verdict = "byte-identical"
    elif pixels(ours) == pixels(theirs[0]):
        verdict = "pixel-identical (bytes differ)"
    else:
        verdict = "DIFFERENT"
        problems.append(f"{name}: kicad-page.png differs from kicad-cli's {os.path.basename(theirs[0])}")
    lines.append(f"| {name} | kicad-page.png vs kicad-cli | | | | {verdict} | |")

text = "\n".join(lines) + "\n\n" + ("\n".join("- " + p for p in problems) if problems else "All checks pass.") + "\n"
open(os.path.join(out, "summary.md"), "w").write(text)
print(text)
sys.exit(1 if problems else 0)
PY
exit "$failed"
