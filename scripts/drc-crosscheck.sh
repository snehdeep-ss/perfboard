#!/usr/bin/env bash
# DRC cross-check (M2-T12, T13; measure only): our engine's DRC counts by type next to KiCad's own
# `kicad-cli pcb drc`, on the core and extended boards of tests/boards/corpus.txt (or the tiers given).
#   - By default kicad-cli is built from OUR pinned KiCad (third_party/kicad, same build folder as the
#     engine), so both sides are the same KiCad and every board can be loaded. --system uses the
#     kicad-cli installed on the machine instead (an older release; it can't load newer boards).
#   - The script first builds what it runs (perfboard-engine, kicad-cli, KiCad's _pcbnew.kiface module
#     that kicad-cli loads); nothing to do if they are up to date.
#   - Our side: `perfboard-engine hello <board>` (reads the board in place, never writes it).
#   - KiCad's side: kicad-cli runs on a COPY of the board folder in a temp folder (it may write
#     project or lock files), with its own empty config folder (so it never touches the user's KiCad
#     settings), with --all-track-errors (as our engine) and with excluded violations listed, so
#     the table can show them apart (our engine reads the board's exclusions as KiCad does since M5-T5).
# A type is flagged when the counts differ by more than 10 % of the larger one, or the excluded counts
# differ at all. Flags are not a failure: every flag must be explained or filed for M5
# (docs/plan/milestones/M2-safe-edits.md, T12).
# --items (M5-T5, B4): also every violation, one by one: our `hello --drc-items` against kicad-cli's JSON, by
# type, message, severity, excluded or not (with its comment), and item IDs. What kicad-cli's JSON can't show
# is said in items.md: it names only a finding's first two items (rc_item.cpp, GetJsonViolation), so a finding
# with more (a solder mask bridge has three) matches when those two are among ours; and it gives no place for
# a finding, only each item's own place, so places aren't compared (the IDs pin each finding). The library
# checks (lib_footprint_*) are compared like the rest since M5-T6: both sides read only the project's own
# library table (kicad-cli's config folder is empty). A part whose library is in no table is a
# lib_footprint_issues finding for kicad-cli and "not checked" for our engine (not counted, but listed in
# --drc-items with its library), so it is compared as kicad-cli's finding. With --items the script exits 2 when a
# board has any difference.
# KiCad's DRC stops counting a type at 199 (499 for clearance and unconnected items), in both
# programs. A row where either side hits that cut-off is marked "capped": equal counts there only
# mean "at least that many on both sides".
# Neither side refills zones: both check the fills saved in the file. With --refill (M5-T10, exit check 12) both
# refill every pour first: our engine through `hello --refill` (in memory), kicad-cli with --refill-zones (on its
# copy); the output then goes to <mode>-refill/.
# M5-T11 (exit check 9's saved copies): a board file (an argument ending in .kicad_pcb) may stand beside or
# for the tiers; --label NAME puts the output in <mode>-NAME/ (scripts/scoped-drc-check.sh proof and ai-runs
# check the boards they saved this way). A copy saved by the engine has no library table of its own, so both
# sides read its library checks as "library not found": kicad-cli's lib_footprint_issues, our "not checked".
# --items pairs four kinds of finding named two ways, lists each pair, and never calls one equal: an
# unconnected_items finding with the same end item and the other ends equally far from it (within 1 micrometre:
# a ratsnest tie, B284), only when both other ends are pads or vias (an item's place is its GetPosition, which is
# the ratsnest's point only for those); a finding whose items with an ID in the board file are the same and
# whose other items (KiCad makes them at each load, e.g. teardrops) match in place and description; and, since
# M5-T13 (B630): a finding of ours with more items than kicad-cli shows (it shows two), when each item kicad-cli
# shows matches one of ours, by its ID if the board file has that ID, else (an item made at load) by place and
# description (the user's Q42 a: compare what kicad-cli shows); and an unconnected_items finding with the same
# end item whose other ends are tracks or vias of one copper island (`hello --drc-items`'s copper_islands, from
# KiCad's connectivity on the same file): joined copper, so both name the same gap. Two boards with one file
# name are refused.
# Usage: scripts/drc-crosscheck.sh [--system] [--items] [--refill] [--label NAME] [<tier> | <board.kicad_pcb> ...]
#        (default: core extended)
# Output: build/drc-crosscheck/pinned/ or .../system/ (or pinned-refill/, system-refill/) (both JSON reports per board, summary.md,
# summary.json; with --items also items.md, items.json). A board kicad-cli cannot load (most often: saved by a
# newer KiCad) is listed as "not compared", with its file format version. Exits non-zero only if a build or
# our engine fails (or, with --items, as said above).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/Release"
E="$BUILD/bin/perfboard-engine"
MODE=pinned
ITEMS=0
REFILL=0
LABEL=""
while [[ "${1:-}" == --* ]]; do
  case "$1" in
    --system) MODE=system ;;
    --items) ITEMS=1 ;;
    --refill) REFILL=1 ;;
    --label) LABEL="$2"; shift ;;
    *) echo "drc-crosscheck: unknown option $1" >&2; exit 1 ;;
  esac
  shift
done
[[ -z "$LABEL" || "$LABEL" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "drc-crosscheck: a label is letters, digits, '.', '_' or '-'" >&2; exit 1; }
OUT="$ROOT/build/drc-crosscheck/$MODE"
HELLO_ARGS=()
CLI_ARGS=()
[[ "$ITEMS" == 1 ]] && HELLO_ARGS=(--drc-items)
if [[ "$REFILL" == 1 ]]; then
  OUT="$OUT-refill"
  HELLO_ARGS+=(--refill)
  CLI_ARGS=(--refill-zones)
fi
[[ -n "$LABEL" ]] && OUT="$OUT-$LABEL"
TIERS=()
FILES=()
for arg in "$@"; do
  if [[ "$arg" == *.kicad_pcb ]]; then
    [[ -f "$arg" ]] || { echo "drc-crosscheck: no board $arg" >&2; exit 1; }
    FILES+=("$(cd "$(dirname "$arg")" && pwd)/$(basename "$arg")")
  else
    TIERS+=("$arg")
  fi
done
[[ "${#TIERS[@]}" -gt 0 || "${#FILES[@]}" -gt 0 ]] || TIERS=(core extended)
BOARDS=()
if [[ "${#TIERS[@]}" -gt 0 ]]; then
  LIST="$("$ROOT/scripts/corpus-boards.sh" "${TIERS[@]}")"   # fails here if the list is broken
  mapfile -t BOARDS <<< "$LIST"
fi
BOARDS+=("${FILES[@]}")
# Each board's reports are named after its file name, so two boards with one name would write over each other.
DUPLICATES="$(for b in "${BOARDS[@]}"; do basename "$b"; done | sort | uniq -d)"
[[ -z "$DUPLICATES" ]] || { echo "drc-crosscheck: two boards share a file name: $DUPLICATES" >&2; exit 1; }
[[ -f "$BUILD/build.ninja" ]] || { echo "no build in $BUILD: run scripts/build.sh first" >&2; exit 1; }
if [[ "$MODE" == pinned ]]; then
  cmake --build "$BUILD" --target perfboard-engine kicad-cli pcbnew_kiface -j "${JOBS:-$(nproc)}"
  CLI=("$BUILD/kicad/kicad-cli")
  CLI_ENV=(KICAD_RUN_FROM_BUILD_DIR=1)   # find _pcbnew.kiface and KiCad's data files in the build folder
else
  cmake --build "$BUILD" --target perfboard-engine -j "${JOBS:-$(nproc)}"
  command -v kicad-cli > /dev/null || { echo "kicad-cli not found (install KiCad)" >&2; exit 1; }
  CLI=(kicad-cli)
  CLI_ENV=()
fi
mkdir -p "$OUT"

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/config" "$TMP/cache" "$TMP/docs"

for b in "${BOARDS[@]}"; do
  name="$(basename "$b" .kicad_pcb)"
  echo "== $name"
  "$E" hello "$b" "${HELLO_ARGS[@]}" > "$OUT/$name.engine.json"

  copy="$TMP/boards/$name"
  mkdir -p "$copy"
  tar -C "$(dirname "$b")" -cf - . | tar -C "$copy" -xf -
  rm -f "$OUT/$name.kicad-cli.json"   # never read an old report by mistake
  env "${CLI_ENV[@]}" KICAD_DRC_VIOLATION_LIMIT=100000 KICAD_CONFIG_HOME="$TMP/config" KICAD_CACHE_HOME="$TMP/cache" KICAD_DOCUMENTS_HOME="$TMP/docs" \
    "${CLI[@]}" pcb drc --format json --severity-all --severity-exclusions --all-track-errors --units mm "${CLI_ARGS[@]}" \
      -o "$OUT/$name.kicad-cli.json" "$copy/$(basename "$b")" > "$OUT/$name.kicad-cli.log" 2>&1 \
    || { echo "   kicad-cli could not check it (see $OUT/$name.kicad-cli.log)"; rm -f "$OUT/$name.kicad-cli.json"; }
done

python3 -I - "$OUT" "$MODE" "${BOARDS[@]}" <<'PY'
import json, os, re, sys

out, mode, boards = sys.argv[1], sys.argv[2], sys.argv[3:]
LIMIT = 0.10  # flag a type when the counts differ by more than this share of the larger one
# KiCad's per-type cut-off (drc_engine.cpp: ERROR_LIMIT, EXTENDED_ERROR_LIMIT).
CUT_OFF, EXTENDED_CUT_OFF = 199, 499
EXTENDED_TYPES = {"clearance", "unconnected_items"}

summary, lines = [], []
cli_version = None
for board in boards:
    name = os.path.basename(board)[: -len(".kicad_pcb")]
    ours = json.load(open(os.path.join(out, f"{name}.engine.json")))["drc"]
    cli_path = os.path.join(out, f"{name}.kicad-cli.json")
    if not os.path.exists(cli_path):
        found = re.search(r"\(version (\d+)\)", open(board).read())
        version = found.group(1) if found else "?"
        summary.append({"board": name, "compared": False, "file_version": version})
        lines.append(f"### {name}\n\nNot compared: kicad-cli could not load it (file format {version}).\n")
        continue
    cli = json.load(open(cli_path))
    cli_version = cli.get("kicad_version", "?")
    active, excluded = {}, {}
    for item in cli.get("violations", []) + cli.get("unconnected_items", []):
        target = excluded if item.get("excluded") else active
        target[item["type"]] = target.get(item["type"], 0) + 1

    rows = []
    ours_excluded = ours.get("excluded_by_type", {})  # M5-T5
    # M5-T6: parts our engine couldn't check (their library is in no table it reads); kicad-cli counts each as a
    # lib_footprint_issues finding, our engine as "not checked".
    not_checked = sum(lib["parts"] for lib in ours.get("libraries_not_checked", {}).values())
    ours_not_checked = {"lib_footprint_issues": not_checked} if not_checked else {}
    for kind in sorted(set(ours["by_type"]) | set(ours_excluded) | set(ours_not_checked) | set(active) | set(excluded)):
        a, k = ours["by_type"].get(kind, 0), active.get(kind, 0)
        ax, x = ours_excluded.get(kind, 0), excluded.get(kind, 0)
        nc = ours_not_checked.get(kind, 0)
        # Both sides leave excluded findings out of the counts and list them apart (our engine since M5-T5).
        flag = (a + nc != k and abs(a + nc - k) > LIMIT * max(a + nc, k)) or ax != x
        cut_off = EXTENDED_CUT_OFF if kind in EXTENDED_TYPES else CUT_OFF
        # Our engine and our pinned kicad-cli lift the cut-off (patch 0008); a desktop kicad-cli can't.
        capped = mode == "system" and (a + ax >= cut_off or k + x >= cut_off)
        rows.append({"type": kind, "ours": a, "ours_not_checked": nc, "kicad_cli": k, "ours_excluded": ax,
                     "kicad_cli_excluded": x, "flag": flag, "capped": capped})
    totals = {"ours": sum(ours["by_type"].values()), "ours_not_checked": not_checked, "kicad_cli": sum(active.values()),
              "ours_excluded": sum(ours_excluded.values()), "kicad_cli_excluded": sum(excluded.values())}
    summary.append({"board": name, "compared": True, "rows": rows, "totals": totals, "ours_partial": "failure" in ours})

    lines.append(f"### {name}\n")
    lines.append("| type | ours | ours not checked | kicad-cli | ours excluded | kicad-cli excluded | flag |")
    lines.append("|---|---:|---:|---:|---:|---:|---|")
    for r in rows:
        marks = (["**differs**"] if r["flag"] else []) + (["capped"] if r["capped"] else [])
        lines.append(f"| `{r['type']}` | {r['ours']} | {r['ours_not_checked']} | {r['kicad_cli']} | {r['ours_excluded']} | "
                     f"{r['kicad_cli_excluded']} | {', '.join(marks)} |")
    lines.append(f"| **total** | {totals['ours']} | {totals['ours_not_checked']} | {totals['kicad_cli']} | "
                 f"{totals['ours_excluded']} | {totals['kicad_cli_excluded']} | |\n")

flags = sum(r["flag"] for s in summary for r in s.get("rows", []))
capped = sum(r["capped"] for s in summary for r in s.get("rows", []))
skipped = [s["board"] for s in summary if not s["compared"]]
header = [f"# DRC cross-check: perfboard-engine vs kicad-cli {cli_version} ({mode})\n",
          "Generated by `scripts/drc-crosscheck.sh`. 'ours' plus 'ours not checked' should equal 'kicad-cli', and",
          "'ours excluded' should equal 'kicad-cli excluded' (the board's own exclusions, read by our engine since",
          "M5-T5). 'ours not checked' (M5-T6): parts whose footprint library is in no table either side reads;",
          "kicad-cli counts each as a lib_footprint_issues finding. "
          + ("Both sides refill every zone first (--refill).\n" if out.endswith("-refill") else "Neither side refills zones.\n"),
          f"'capped' (only against a desktop kicad-cli, which can't lift it): KiCad stops counting a type at {CUT_OFF} ({EXTENDED_CUT_OFF} for",
          "clearance and unconnected items), so equal counts there only mean 'at least that many'.\n",
          f"Flagged types (a count over 10 % apart, or the excluded counts apart): {flags}. Capped rows: {capped}. "
          f"Not compared: {', '.join(skipped) if skipped else 'none'}.\n"]
open(os.path.join(out, "summary.md"), "w").write("\n".join(header + lines))
json.dump({"kicad_cli_version": cli_version, "mode": mode, "flagged": flags, "capped": capped, "not_compared": skipped, "boards": summary},
          open(os.path.join(out, "summary.json"), "w"), indent=2)
print("\n".join(header + lines))
PY

[[ "$ITEMS" == 1 ]] || exit 0
# --items (M5-T5, B4): every violation, one by one (the rules are at the top of this file).
python3 -I - "$OUT" "${BOARDS[@]}" <<'PY'
import collections, json, os, re, sys

out, boards = sys.argv[1], sys.argv[2:]
SHOWN = 10  # differences listed per board and side
LINK = re.compile(r"\[([^\]]*)\]\([^)]*\)")  # KiCad strips its "[label](link)" markup from report texts


TIE_MM = 0.001  # 1 micrometre: two places, or two distances, closer than this are the same
PAIRED_SHOWN = 1000  # paired findings listed per board (all of them, in practice)
PAD_OR_VIA = re.compile(r"^(Pad |NPTH pad|Via |Blind via |Buried via |Micro via )")


def ours_of(found):
    """Our violation's fields that kicad-cli's JSON also has, all its item IDs (in ID order), and each item's
    place (mm) and description (M5-T11: `hello --drc-items` gives them as kicad-cli does). A part not checked
    (M5-T6) keeps KiCad's own type, text and severity, so it pairs with kicad-cli's finding."""
    ids = tuple(item["id"] for item in found["items"])
    head = (found["type"], LINK.sub(r"\1", found["message"]), found["severity"], found["excluded"],
            found["comment"] if found["excluded"] else "")
    looks = {item["id"]: (item.get("x_nm", 0) / 1e6, item.get("y_nm", 0) / 1e6, item.get("description", ""))
             for item in found["items"]}
    return head, ids, looks


def cli_of(found):
    """kicad-cli's violation: the same fields, the IDs of the (at most two) items it shows, and their places
    and descriptions."""
    excluded = bool(found.get("excluded"))
    head = (found["type"], found["description"], found["severity"], excluded,
            found.get("comment", "") if excluded else "")
    looks = {item["uuid"]: (item["pos"]["x"], item["pos"]["y"], item.get("description", ""))
             for item in found["items"]}
    # Every item kicad-cli names, a repeated one too (a finding that names one item twice), as before M5-T11.
    return head, tuple(sorted(item["uuid"] for item in found["items"])), looks


def match(ours, cli):
    """Pairs each kicad-cli violation with one of ours. First with exactly the same IDs; then, for ours with
    more than two items, one whose IDs hold all of kicad-cli's. Returns what is left on each side."""
    left = collections.defaultdict(list)
    for entry in ours:
        left[entry[0]].append(entry)
    unmatched_cli = []
    for entry in cli:
        same = next((mine for mine in left[entry[0]] if mine[1] == entry[1]), None)
        if same is None:
            unmatched_cli.append(entry)
        else:
            left[entry[0]].remove(same)
    still = []
    for entry in unmatched_cli:
        wider = next((mine for mine in left[entry[0]] if len(mine[1]) > 2 and set(entry[1]) <= set(mine[1])),
                     None)
        if wider is None:
            still.append(entry)
        else:
            left[entry[0]].remove(wider)
    only_ours = [entry for group in left.values() for entry in group]
    return sorted(only_ours, key=lambda e: (e[0], e[1])), sorted(still, key=lambda e: (e[0], e[1]))


def distance(looks, a, b):
    (ax, ay, _), (bx, by, _) = looks[a], looks[b]
    return ((ax - bx) ** 2 + (ay - by) ** 2) ** 0.5


def is_other_partner(mine, theirs):
    """B284: an `unconnected_items` finding names a missing connection's two ends, and KiCad's ratsnest names the
    nearest partner of an item; where two partners are equally near (a tie) it may name either from run to run
    (B284's row: "names a different pair from run to run ... though the count per net never changed"). So a
    pair on each side is the same missing connection only if the shared end is the same item and the two other
    ends are equally far from it (within 1 micrometre); anything else is a difference. An item's place is its
    GetPosition: for a pad or a via the point the ratsnest uses, for a track its start, for a zone a corner. So
    the rule holds only when both other ends are pads or vias (by their description, as KiCad writes it: "Pad
    ...", "NPTH pad ...", "Via ...", "Blind via ...", "Buried via ...", "Micro via ...")."""
    shared = set(mine[1]) & set(theirs[1])
    if mine[0][0] != "unconnected_items" or len(mine[1]) != 2 or len(theirs[1]) != 2 or len(shared) != 1:
        return False
    end = next(iter(shared))
    other_mine = next(i for i in mine[1] if i != end)
    other_theirs = next(i for i in theirs[1] if i != end)
    if not (is_pad_or_via(mine[2][other_mine][2]) and is_pad_or_via(theirs[2][other_theirs][2])):
        return False
    return abs(distance(mine[2], end, other_mine) - distance(theirs[2], end, other_theirs)) <= TIE_MM


def is_pad_or_via(description):
    return bool(PAD_OR_VIA.match(description))


def is_same_island(mine, theirs, islands):
    """M5-T13 (B630): an `unconnected_items` finding names one end of a missing connection and the nearest item of
    the other side's copper; two programs may name two tracks of that copper. With the same end item, two tracks
    or vias of one copper island (KiCad's connectivity on this file, `hello --drc-items`) name the same gap. An
    item missing from the island list (a pad, a zone) never pairs here."""
    shared = set(mine[1]) & set(theirs[1])
    if mine[0][0] != "unconnected_items" or len(mine[1]) != 2 or len(theirs[1]) != 2 or len(shared) != 1:
        return False
    end = next(iter(shared))
    other_mine = next(i for i in mine[1] if i != end)
    other_theirs = next(i for i in theirs[1] if i != end)
    return other_mine in islands and other_theirs in islands and islands[other_mine] == islands[other_theirs]


def is_shown_part(mine, theirs, board_text):
    """M5-T13 (B630, the user's Q42 a: compare what kicad-cli shows): kicad-cli's JSON shows a finding's first two
    items only. When ours has more, each item kicad-cli shows must match one of ours (a different one each): by
    its ID when the board file has that ID; an item made at load (no ID in the file, e.g. a teardrop) by an item
    of ours made at load too, in the same place (within 1 micrometre) with the same description. The head (type,
    text, severity, exclusion) is already the same."""
    if len(theirs[1]) != 2 or len(mine[1]) <= 2:
        return False
    free = list(mine[1])
    for item in theirs[1]:
        if item in board_text:
            twin = item if item in free else None
        else:
            x, y, text = theirs[2][item]
            twin = next((other for other in free if other not in board_text and other in mine[2]
                         and mine[2][other][2] == text and abs(mine[2][other][0] - x) <= TIE_MM
                         and abs(mine[2][other][1] - y) <= TIE_MM), None)
        if twin is None:
            return False
        free.remove(twin)
    return True


def is_load_made_twin(mine, theirs, board_text):
    """M5-T11: a finding that names items KiCad makes at each load (a pad's teardrop: no ID in the board file),
    whose IDs each program draws for itself. The pair must have the same type, text, severity and exclusion
    (the head), every item that has an ID in the file the same on both sides, and each load-made item the same
    in place (within 1 micrometre) and description as one of the other side's (the description names its
    layer, as `on F.Cu`, which stands in for the finding's layer kicad-cli's JSON doesn't give)."""
    in_file = lambda ids: {i for i in ids if i in board_text}  # noqa: E731
    if in_file(mine[1]) != in_file(theirs[1]):
        return False
    made_mine = [i for i in mine[1] if i not in board_text]
    made_theirs = [i for i in theirs[1] if i not in board_text]
    if not made_mine or len(made_mine) != len(made_theirs):
        return False
    free = list(made_theirs)
    for item in made_mine:
        x, y, text = mine[2][item]
        twin = next((other for other in free if theirs[2][other][2] == text
                     and abs(theirs[2][other][0] - x) <= TIE_MM and abs(theirs[2][other][1] - y) <= TIE_MM), None)
        if twin is None:
            return False
        free.remove(twin)
    return True


def partners(only_ours, only_cli, board_text, islands):
    """M5-T11, M5-T13: the findings left on each side that are the same finding named another way
    (is_other_partner, is_load_made_twin, is_shown_part, is_same_island), paired and counted apart, never called
    equal. Returns what is left on each side, the pairs, and how many of each kind."""
    ours, cli = list(only_ours), list(only_cli)
    pairs, counts = [], {"other_partner": 0, "load_made_ids": 0, "shown_part": 0, "same_island": 0}
    for mine in list(ours):
        for theirs in cli:
            if theirs[0] != mine[0]:
                continue
            kind = ("other_partner" if is_other_partner(mine, theirs)
                    else "load_made_ids" if is_load_made_twin(mine, theirs, board_text)
                    else "shown_part" if is_shown_part(mine, theirs, board_text)
                    else "same_island" if is_same_island(mine, theirs, islands) else None)
            if kind is None:
                continue
            ours.remove(mine)
            cli.remove(theirs)
            pairs.append((kind, mine, theirs))
            counts[kind] += 1
            break
    return ours, cli, pairs, counts


def line(entry):
    (kind, text, severity, excluded, comment), ids, looks = entry
    mark = f" excluded ({comment})" if excluded else ""
    places = "; ".join(f"{i} at ({looks[i][0]:.4f}, {looks[i][1]:.4f}) {looks[i][2]}" for i in ids if i in looks)
    return f"- `{kind}` {severity}{mark}: {text} [{places}]"


results, lines, failed = [], [], []
for board in boards:
    name = os.path.basename(board)[: -len(".kicad_pcb")]
    cli_path = os.path.join(out, f"{name}.kicad-cli.json")
    if not os.path.exists(cli_path):
        results.append({"board": name, "compared": False})
        lines.append(f"### {name}\n\nNot compared: kicad-cli could not load it.\n")
        continue
    engine = json.load(open(os.path.join(out, f"{name}.engine.json")))["drc"]
    found = engine["violations"]
    islands = engine.get("copper_islands", {})  # M5-T13: an older engine gives none, so nothing pairs by island
    cli = json.load(open(cli_path))
    cli_found = cli.get("violations", []) + cli.get("unconnected_items", [])
    ours = [ours_of(f) for f in found]
    theirs = [cli_of(f) for f in cli_found]
    only_ours, only_cli = match(ours, theirs)
    only_ours, only_cli, pairs, counts = partners(only_ours, only_cli, open(board).read(), islands)
    library = sum(1 for entry in ours if entry[0][0].startswith("lib_footprint_"))
    not_checked = sum(1 for f in found if f.get("unchecked_library"))
    wide = collections.Counter(entry[0][0] for entry in ours if len(entry[1]) > 2)
    is_same = not only_ours and not only_cli
    if not is_same:
        failed.append(name)
    equal_count = len(theirs) - len(only_cli) - len(pairs)
    results.append({"board": name, "compared": True, "ours": len(ours), "kicad_cli": len(theirs),
                    "equal_or_paired": is_same, "equal": equal_count, "paired": len(pairs),
                    "only_ours": len(only_ours), "only_kicad_cli": len(only_cli),
                    "library_findings": library, "not_checked": not_checked,
                    "more_than_two_items": dict(sorted(wide.items())),
                    "excluded": sum(1 for entry in ours if entry[0][3]),
                    "unconnected_other_partner": counts["other_partner"],
                    "load_made_ids": counts["load_made_ids"], "shown_part": counts["shown_part"],
                    "unconnected_same_island": counts["same_island"]})
    lines.append(f"### {name}\n")
    lines.append(f"{len(ours)} ours, {len(theirs)} kicad-cli's: {equal_count} equal, {len(pairs)} paired: other "
                 f"partner {counts['other_partner']}, load-made IDs {counts['load_made_ids']}, shown part "
                 f"{counts['shown_part']}, same island {counts['same_island']}; "
                 + ("**every one equal or paired**" if is_same
                    else f"**{len(only_ours)} only ours, {len(only_cli)} only kicad-cli's**")
                 + f"; library checks: {library}, of them not checked (M5-T6): {not_checked}; "
                 + f"excluded: {results[-1]['excluded']}.")
    if wide:
        lines.append("More than two items (kicad-cli shows two): "
                     + ", ".join(f"`{kind}` {count}" for kind, count in sorted(wide.items())) + ".")
    if pairs:
        lines.append(f"\nPaired, not equal ({len(pairs)}; ours, then kicad-cli's):")
        for kind, mine, theirs_entry in pairs[:PAIRED_SHOWN]:
            lines.append(f"- {kind}:")
            lines.append("  " + line(mine))
            lines.append("  " + line(theirs_entry))
    for title, entries in (("Only ours", only_ours), ("Only kicad-cli's", only_cli)):
        if entries:
            lines.append(f"\n{title} (first {min(SHOWN, len(entries))} of {len(entries)}):")
            lines.extend(line(e) for e in entries[:SHOWN])
    lines.append("")

header = ["# DRC cross-check, item by item: perfboard-engine vs kicad-cli\n",
          "Generated by `scripts/drc-crosscheck.sh --items`. Compared: type, message, severity, excluded (and its",
          "comment), item IDs. kicad-cli's JSON names a finding's first two items only, so a finding of ours with",
          "more matches when those two are among its items. kicad-cli's JSON gives no place for a finding, so places",
          "are not compared for equal findings. The library checks are compared too (M5-T6): a part our engine",
          "couldn't check (its library is in no table) is kicad-cli's lib_footprint_issues finding, counted in 'not",
          "checked'. Paired, not equal (M5-T11, M5-T13), each listed under its board: an unconnected_items finding",
          "with the same end item and a partner equally far from it (within 1 micrometre: a ratsnest tie, B284); a",
          "finding whose items with an ID in the board file are the same on both sides and whose other items (made by",
          "KiCad at each load, e.g. teardrops) match the other side's in place (within 1 micrometre) and description;",
          "'shown part': ours has more items than kicad-cli shows, and each one it shows matches one of ours (by ID if",
          "the file has it, else by place and description); 'same island': an unconnected_items finding with the same",
          "end item whose other ends are tracks or vias of one copper island (KiCad's connectivity, the same gap).\n",
          f"Boards with differences (findings neither equal nor paired): {', '.join(failed) if failed else 'none'}.\n"]
open(os.path.join(out, "items.md"), "w").write("\n".join(header + lines))
json.dump({"differing": failed, "boards": results}, open(os.path.join(out, "items.json"), "w"), indent=2)
print("\n".join(header + lines))
sys.exit(2 if failed else 0)
PY
