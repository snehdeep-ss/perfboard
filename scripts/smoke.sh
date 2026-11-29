#!/usr/bin/env bash
# Smoke test (M2 exit check 2) on the core and extended boards of tests/boards/corpus.txt
# (+ the stress boards for `hello` with --with-huge):
#   1. `perfboard-engine hello` on every board (first-run numbers). Its board model (M4-T5) must have 0 pad
#      mismatches, 0 courtyard mismatches and 0 pad net mismatches against KiCad, and a second process must
#      build the same model. Its copper (M5-T15, exit check 21) must have copper_mismatches 0 (every track, arc,
#      via, fill and stackup height equal to KiCad's; every net's tree over KiCad's copper islands equal to
#      KiCad's ratsnest, or on a net with a zone no shorter), and a second process must read the same copper.
#  1b. M5-T21 (exit check 21, B826): the same copper check on the edge boards (`hello --no-drc` twice each), which
#      the steps below don't run.
#   2. `perfboard-engine run` of the board's request file (tests/integration/requests/), twice, in two
#      fresh processes: the two journals must be byte-identical (catches hidden randomness: unordered
#      containers, random IDs, clock time; timings are outside the journal).
#   3. `perfboard-engine replay` of that journal on a fresh load: must print "fingerprint_match": true.
#   4. Over gRPC (M3 exit check 2): one `perfboard-engine serve` for the whole run; per board,
#      `perfboard-client` runs the same request file in its own session. Its journal must be
#      byte-identical to `run`'s, every edit's revision and metrics equal `run`'s (B101), and its replay
#      must match. At the end the server must exit 0 on SIGTERM
#      and leave no socket file.
#  4b. M5-T9 (exit check 14): ecc83-checked.jsonl's checked edits run twice and once over gRPC: the same new, changed
#      and resolved findings and per-net unconnected changes in all three.
#  4c. M5-T10 (exit check 12): one-air-max-refill.jsonl's refills (alone, and after a turn in the same call, each
#      undone and redone) run twice and once over gRPC: byte-identical journals with their REFILL entries and fill
#      hashes, the replay matches, and every answer gives the pours' age the file's comments name, the same in run
#      and over gRPC.
#   5. The board folders must be byte-identical before and after (sha256 of every file), with no
#      KiCad lock file (*.lck) left behind: the engine never writes the user's files.
#   6. Render over gRPC (D1-T3): a PNG and an SVG of each core board through perfboard-client, into build/smoke/;
#      each must be a real PNG / SVG, and the renderer's scratch folder must be empty after.
#      (Same bytes from two processes and the check against kicad-cli: scripts/render-crosscheck.sh.)
#   7. Placement jobs (D1-T7; multichannel-gap: a gap between parts, D1c-T5): each `optimize_placement` request
#      file (JOBS below), twice in two processes:
#      the same journal byte for byte and the same results (timings left out), every job committed and
#      legal but `cm5-scramble`, which must be refused for copper (L1-P1, B754; `cm5-place-7xx` places 19 of
#      cm5's parts clean), and the replay matches; ecc83's job once more with one thread: the same journal. Over gRPC
#      (D1-T8, OptimizePlacement): the same journal and edit metrics as `run`'s, and a progress event at least
#      once a second. KiCad's DRC after each job finds no new hole inside a courtyard, no new overlapping
#      courtyards, and no new short or clearance problem between two parts, finding by finding (D1-T13b; a copper
#      type KiCad stopped counting, as old tracks fill it, is said to be unchecked: B155).
#   8. The route step (D1-T13): multichannel as shipped (tests/integration/requests/multichannel-route.jsonl:
#      route, undo, redo) in two processes: the same journal byte for byte (our Freerouting build gives the
#      same route for the same board on any machine, D1c-T2c; before it, One-Air-Max did only on a quiet one),
#      every edit committed and exact (the fingerprint after the undo is the loaded one, after the redo the routed
#      one), the replay matches (it never runs Freerouting); the same file over gRPC (D1-T14, Route): the same
#      journal and edit metrics as `run`'s (exit check 16, B35: an edit that creates items, on the board thread),
#      a progress event at least once a second and a route report; Freerouting and its Java write nothing where
#      they would by default (/tmp/hsperfdata_*, ~/.java, ~/.config/freerouting, ...), and no job folder is left
#      behind (D1 exit check 15). Saved copies (D1-T17, B20): the routed journal replayed with --score and
#      --save-copy; the copy loads with the session's unrouted count; --save-copy refuses an existing file and
#      any place outside build/. Loom (M7-T5, tests/integration/requests/multichannel-loom.jsonl): our router on
#      multichannel as the engineer placed it, from a cleared board, then on F.Cu only, then with keep and no
#      router named (Loom is the default since M7b-T16), in two processes: the same journal byte for byte, every
#      edit committed and exact, the F.Cu route all on F.Cu with no via, and the replay matches (it never
#      draws); the same file over gRPC gives the same journal (M7-T6). Step 8's route names Freerouting.
#   9. The MCP adapter (D1-T16, exit check 18), once scripts/mcp-setup.sh has made its venv: a scripted MCP client
#      over stdio drives adapters/mcp/run.sh on multichannel (open, place, route, DRC, picture) in at most 90 s,
#      every text answer at most 4 KB; and its plain tool set and refusals; and each calculator's worked examples
#      with no board open (SK-T8); and the layout playbook as a tool and a prompt (SK-T9)
#      (adapters/mcp/tests/test_session.py);
#      the head-to-head's judgement of a run from its saved journal (D1-T17, tests/test_headtohead.py).
#  9b. save_board (L1-T2), in the same venv: kicad-cli and _pcbnew.kiface built from our pinned KiCad, then a
#      scripted MCP session on a copy of multichannel's folder routes it (Loom, tracks cleared) and saves it
#      twice, and a second session nudges one part, keeping the engineer's tracks and vias, and saves it: each
#      saved board (since L1-T3 a KiCad 9 file, the demo's own release, through KiCad's downgrade in the engine)
#      opens in that kicad-cli with the same DRC counts by type as the session's full DRC, the second save
#      gets a new folder, the board folder is unchanged but for perfboard-out/, and no saved file names a path
#      of this machine; and (L1-F1, B491) KiCad's unrouted copy routed from an empty board, saved, its saved
#      journal replayed to the same fingerprint (adapters/mcp/tests/test_save_session.py, marked kicad_cli;
#      step 9 leaves it out). It prints the build's time and writes the count tables to build/smoke/save-check.md.
#      The build of kicad-cli and _pcbnew.kiface uses BUILD_JOBS (default 8) jobs. Cost on the build machine
#      (2026-11-17, beside another build): 1 s right after build.sh rebuilt the engine (its stamp only), 0 s warm;
#      the check itself about 10 s.
#  10. The long tests (`scripts/test.sh --long`, BACKLOG B197, B208): the slowest, which `scripts/test.sh` leaves out
#      so it stays under 2 minutes (docs/build.md lists them). They run before step 5's second hash, so it covers
#      them; `test.sh` builds the test programs first if needed.
# Its engines keep their data (KiCad's settings, scratch folders, route jobs) in build/smoke/engine-data, emptied
# first (PERFBOARD_ENGINE_DATA, M5-T13, BACKLOG B450): another engine of the same user (another checkout, a long run)
# can't fail its checks of folders left behind, and its own leftovers can't hide among that engine's.
# Usage: scripts/smoke.sh [--with-huge]. Output in build/smoke/. Exits non-zero on any failure.
set -euo pipefail
# A kept engine copy named for a count sheet or a route bar (scripts/loom-count.sh) must never stand in for
# the build under test.
unset PERFBOARD_ENGINE
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# SMOKE_ENGINE: a program that stands in for the engine, to plant a fault and see that a check catches it (L1-F4's
# review: a wrapper that changes one board's `hello` answer; it must pass every other command through).
E="${SMOKE_ENGINE:-$ROOT/build/Release/bin/perfboard-engine}"
C="$ROOT/build/Release/bin/perfboard-client"
OUT="$ROOT/build/smoke"
REQUESTS="$ROOT/tests/integration/requests"
TIERS=(core extended)
[[ "${1:-}" == "--with-huge" ]] && TIERS+=(stress)
LIST="$("$ROOT/scripts/corpus-boards.sh" "${TIERS[@]}")"   # fails here if the list is broken
mapfile -t BOARDS <<< "$LIST"
# M5-T21 (exit check 21, B826): the edge boards' copper, which the loop below doesn't read.
EDGE_LIST="$("$ROOT/scripts/corpus-boards.sh" edge)"   # fails here if the list is broken
mapfile -t EDGE_BOARDS <<< "$EDGE_LIST"
# Build what this runs, so it tests this commit (the journal's engine_commit is checked below). The commit the build
# names has "-dirty" after it when tracked files have changes (B825): scripts/build-commit.sh says it the same way.
cmake --build "$ROOT/build/Release" --target perfboard-engine perfboard-client -j "${JOBS:-$(nproc)}"
BUILD_COMMIT="$("$ROOT/scripts/build-commit.sh")"
mkdir -p "$OUT"
# Every engine this run starts (also the tests' and the MCP adapter's) uses this folder (B450).
DATA="$OUT/engine-data"
rm -rf "$DATA"
mkdir -p "$DATA"
export PERFBOARD_ENGINE_DATA="$DATA"

# The folders of the boards that get request files (core + extended) and of the edge boards (B835: `hello` only
# reads them), hashed before and after.
FOLDERS="$(for b in "${BOARDS[@]}" "${EDGE_BOARDS[@]}"; do dirname "$b"; done | sort -u)"
hash_folders() { while read -r folder; do find "$folder" -type f -print0 | sort -z | xargs -0 -r sha256sum; done <<< "$FOLDERS"; }
hash_folders > "$OUT/folders-before.sha256"

failed=0
fail() { echo "FAIL: $*" >&2; failed=1; }

# Every edit's revision and metrics in a gRPC result file equal those in run's (B101; the ratsnest length
# differed between processes until patch 0003, B102).
same_edits() {
  python3 -I - "$1" "$2" <<'PY'
import json, sys
def numbers(body, key):
    # The proto's JSON writes 64-bit numbers as text and leaves out zeros and false.
    names = ("unrouted_connections", "ratsnest_length_nm") + (("routed_length_nm", "via_count") if key == "metrics" else ())
    return {name: int(body.get(key, {}).get(name, 0)) for name in names}
def edits(path):
    found = []
    for line in open(path):
        result = json.loads(line)
        for kind in ("apply", "undo", "optimize_placement", "route"):
            if kind in result:
                body = result[kind]
                body = body.get("apply_result", body)  # over gRPC, a job's JobDone holds its ApplyResult
                found.append((kind, int(body.get("new_revision", 0)), bool(body.get("committed", False)),
                              numbers(body, "metrics"), numbers(body, "metrics_delta")))
    return found
ran, grpc = edits(sys.argv[1]), edits(sys.argv[2])
for number, (a, b) in enumerate(zip(ran, grpc), 1):
    if a != b:
        print(f"   edit {number}: run {a}, gRPC {b}", file=sys.stderr)
if len(ran) != len(grpc):
    print(f"   {len(ran)} edits from run, {len(grpc)} over gRPC", file=sys.stderr)
if ran != grpc:
    sys.exit(1)
print(f"   grpc: {len(ran)} edit{'' if len(ran) == 1 else 's'}, every revision and metric equal to run's")
PY
}

# The copper of one board against KiCad's (M5-T15, M5-T21; B835): $1 its name, $2 and $3 the `hello` answers of two
# processes. copper_mismatches must be 0 and the digest the same; prints the copper's numbers and, on stderr, each
# problem. Exit 1 if there is one.
check_copper() {
  python3 -I - "$@" <<'PY'
import json, sys
name = sys.argv[1]
copper, copper_again = (json.load(open(p))["copper"] for p in sys.argv[2:4])
# M5-T15 (exit check 21): the copper against KiCad, item by item, and each net's tree over KiCad's copper islands
# against KiCad's ratsnest (B56); the same copper in a second process.
print(f'   copper: {copper["segments"]} segments, {copper["arcs"]} arcs, {copper["vias"]} vias, {copper["zones"]} zones, '
      f'{copper["fill_points"]} fill points, {len(copper["stackup"])} layers'
      f'{" (stackup assumed)" if copper["stackup_assumed"] else ""}, {copper["bytes"] / 1048576:.2f} MiB, '
      f'read {copper["read_ms"]:.1f} ms, check {copper["check_ms"]:.1f} ms; copper_mismatches {copper["copper_mismatches"]}; '
      f'routed nets {copper["routed_nets_equal"]} of {copper["routed_nets"]} equal, zone nets {copper["zone_nets_equal"]} '
      f'equal and {copper["zone_nets_shorter_in_kicad"]} shorter in KiCad of {copper["zone_nets"]}, '
      f'{copper["nets_with_islands"]} nets with 2 or more islands, {copper["rings_beyond_first"]} rings beyond the first, '
      f'largest arc point off {copper["largest_arc_off_nm"]:.2f} nm, digest {copper["digest"]}')
problems = []
if copper["copper_mismatches"] != 0:
    problems.append(f'{name}: copper_mismatches {copper["copper_mismatches"]} {copper["mismatches"]}: '
                    + "; ".join(copper["problems"]))
if copper["digest"] != copper_again["digest"]:
    problems.append(f"{name}: two processes read different copper")
for problem in problems:
    print("   " + problem, file=sys.stderr)
sys.exit(1 if problems else 0)
PY
}

# One engine serving the API for the whole run (board root: the repo, which holds every corpus board).
SOCKET_DIR="$(mktemp -d)"
SOCKET="$SOCKET_DIR/engine.sock"
"$E" serve --board-root "$ROOT" --listen "unix:$SOCKET" 2> "$OUT/serve.err" &
SERVER=$!
trap 'kill "$SERVER" 2>/dev/null || true; rm -rf "$SOCKET_DIR"' EXIT
for _ in $(seq 1 300); do [[ -S "$SOCKET" ]] && break; sleep 0.1; done   # up to 30 s for KiCad to start
[[ -S "$SOCKET" ]] || { cat "$OUT/serve.err" >&2; echo "FAIL: serve did not start" >&2; exit 1; }

# The edge boards' copper (the list is read at the top): copper_mismatches 0 and the same digest from two processes.
for b in "${EDGE_BOARDS[@]}"; do
  name="$(basename "$b" .kicad_pcb)"
  echo "== $name (edge)"
  for run in 1 2; do
    "$E" hello "$b" --no-drc > "$OUT/edge-$name.$run.json" 2> "$OUT/edge-$name.$run.err" \
      || fail "$name: hello exited $? (see $OUT/edge-$name.$run.err)"
  done
  check_copper "$name" "$OUT/edge-$name.1.json" "$OUT/edge-$name.2.json" || fail "$name: copper check failed"
done

for b in "${BOARDS[@]}"; do
  name="$(basename "$b" .kicad_pcb)"
  echo "== $name"
  "$E" hello "$b" > "$OUT/$name.json"
  python3 -I -c "import json,sys; d=json.load(open(sys.argv[1])); print(json.dumps({k:d[k] for k in ('counts','unrouted_connections','timing_ms','drc') if k in d}))" "$OUT/$name.json"
  # The board model (M4-T5): every pad exactly where KiCad puts it, and the same model in a second process.
  "$E" hello "$b" --no-drc > "$OUT/$name.again.json" 2> "$OUT/$name.again.err" || fail "$name: second hello exited $? (see $OUT/$name.again.err)"
  python3 -I - "$OUT/$name.json" "$OUT/$name.again.json" <<'PY' || fail "$name: model check failed"
import json, sys
whole = [json.load(open(p)) for p in sys.argv[1:3]]
first, again = (d["model"] for d in whole)
print(f'   model: {first["parts"]} parts, {first["pads"]} pads, {first["nets"]} nets, {first["build_ms"]:.1f} ms, '
      f'pad mismatches {first["pad_mismatches"]}, courtyard mismatches {first["courtyard_mismatches"]}, '
      f'net mismatches {first["net_mismatches"]}, '
      f'estimated courtyards {first["estimated_courtyards"]} (fab lines {first["estimated_from_fab_lines"]}, '
      f'pads {first["estimated_from_pads"]}), nets with zones {first["nets_with_zones"]}, digest {first["digest"]}')
problems = []
if first["pad_mismatches"] != 0:
    problems.append(f'{first["pad_mismatches"]} pads where the model differs from KiCad')
if first["courtyard_mismatches"] != 0:
    problems.append(f'{first["courtyard_mismatches"]} parts whose courtyard box differs from KiCad')
if first["net_mismatches"] != 0:
    problems.append(f'{first["net_mismatches"]} pads whose net differs from KiCad')
if first["digest"] != again["digest"]:
    problems.append("two processes built different models")
for problem in problems:
    print("   " + problem, file=sys.stderr)
sys.exit(1 if problems else 0)
PY
  check_copper "$name" "$OUT/$name.json" "$OUT/$name.again.json" || fail "$name: copper check failed"

  # ecc83's request file has the name the M2-T10 check uses.
  requests="$REQUESTS/$name.jsonl"
  [[ "$name" == "ecc83-pp" ]] && requests="$REQUESTS/place_basic.jsonl"
  [[ -f "$requests" ]] || continue   # stress boards have none

  for run in 1 2; do
    "$E" run "$b" "$requests" > "$OUT/$name.run$run.jsonl" 2> "$OUT/$name.run$run.err" \
      || fail "$name: run $run exited $?"
    grep '^{"journal"' "$OUT/$name.run$run.jsonl" > "$OUT/$name.journal$run.jsonl" || fail "$name: run $run printed no journal"
  done
  cmp -s "$OUT/$name.journal1.jsonl" "$OUT/$name.journal2.jsonl" || fail "$name: the two runs printed different journals"
  # The stamp can't go stale (B244): the engine was just built, so it names this commit.
  grep -q "\"engine_commit\":\"$BUILD_COMMIT\"" "$OUT/$name.journal1.jsonl" \
    || fail "$name: the journal's engine_commit isn't $BUILD_COMMIT (this commit, with -dirty if tracked files have changes)"

  "$E" replay "$b" "$OUT/$name.journal1.jsonl" > "$OUT/$name.replay.json" 2> "$OUT/$name.replay.err" \
    || fail "$name: replay exited $?"

  # The same requests over gRPC: the same journal, byte for byte, and it replays.
  "$C" run "unix:$SOCKET" "$b" "$requests" > "$OUT/$name.grpc.jsonl" 2> "$OUT/$name.grpc.err" \
    || fail "$name: perfboard-client exited $?"
  grep '^{"journal"' "$OUT/$name.grpc.jsonl" > "$OUT/$name.grpc-journal.jsonl" || fail "$name: no journal over gRPC"
  cmp -s "$OUT/$name.journal1.jsonl" "$OUT/$name.grpc-journal.jsonl" \
    || fail "$name: the journal over gRPC differs from run's"
  "$E" replay "$b" "$OUT/$name.grpc-journal.jsonl" > "$OUT/$name.grpc-replay.json" 2> /dev/null \
    || fail "$name: replay of the gRPC journal exited $?"
  grep -q '"fingerprint_match":true' "$OUT/$name.grpc-replay.json" || fail "$name: the journal over gRPC does not replay"
  echo "   grpc: journal identical to run's, replay matches"
  same_edits "$OUT/$name.run1.jsonl" "$OUT/$name.grpc.jsonl" || fail "$name: an edit's metrics over gRPC differ from run's"
  python3 -I - "$OUT/$name.replay.json" "$OUT/$name.run1.jsonl" "$OUT/$name.run2.jsonl" <<'PY' || fail "$name: run or replay check failed"
import json, sys
replay = json.load(open(sys.argv[1]))["replay"]
runs = [[json.loads(line) for line in open(path)] for path in sys.argv[2:4]]
for run in runs:
    for line in run:
        line.pop("timing", None)
lines = runs[0]
committed = sum(1 for d in lines for k in ("apply", "undo") if k in d and d[k]["committed"])
print(f'   run: {len(lines)} results, {committed} committed; replay: {replay["entries_replayed"]} entries, '
      f'fingerprint_match {replay["fingerprint_match"]}')
problems = []
if runs[0] != runs[1]:
    problems.append("the two runs gave different results (timings left out)")
if committed == 0:
    problems.append("nothing was committed: the request file no longer fits the board")
if replay["entries_replayed"] != committed:
    problems.append("the replay re-ran a different number of entries than were committed")
if not replay["fingerprint_match"]:
    problems.append("the replay did not match")
for problem in problems:
    print("   " + problem, file=sys.stderr)
sys.exit(1 if problems else 0)
PY
done

# 4b. Findings after every edit (M5-T9, M5 exit check 14): ecc83-checked.jsonl (a full DRC, a checked edit, its
# checked undo) run twice in two processes and once over gRPC: the edits' new, changed and resolved findings and
# the per-net unconnected changes must be the same, byte for byte once in one shape (the gRPC answer names an item
# of a part by its refdes, others by uuid; ids and times left out).
CHECKED="$REQUESTS/ecc83-checked.jsonl"
CHECKED_BOARD="$ROOT/third_party/kicad/demos/ecc83/ecc83-pp.kicad_pcb"
for run in 1 2; do
  "$E" run "$CHECKED_BOARD" "$CHECKED" > "$OUT/checked.run$run.jsonl" 2> /dev/null || fail "checked edits: run $run exited $?"
done
"$C" run "unix:$SOCKET" "$CHECKED_BOARD" "$CHECKED" > "$OUT/checked.grpc.jsonl" 2> "$OUT/checked.grpc.err" \
  || fail "checked edits: perfboard-client exited $?"
python3 -I - "$OUT/checked.run1.jsonl" "$OUT/checked.run2.jsonl" "$OUT/checked.grpc.jsonl" <<'PY' \
  || fail "checked edits: the findings differ between processes or between run and gRPC"
import json, sys

def item(entry):  # run: {"id", "refdes", "net"}; gRPC: {"refdes"} or {"uuid"}, its net in `nets`
    return entry["refdes"] or entry["id"]

def from_run(finding):
    return (finding["type"], finding["message"], tuple(item(i) for i in finding["items"]),
            tuple(i["net"] for i in finding["items"]), finding["layer"], finding["x_nm"], finding["y_nm"],
            finding["excluded"])

def from_grpc(finding, excluded):
    items = tuple(i.get("refdes") or i.get("uuid", "") for i in finding.get("items", []))
    location = finding.get("location", {})
    return (finding["type"], finding.get("message", ""), items, tuple(finding.get("nets", [])),
            finding.get("layer", 0), int(location.get("x_nm", 0)), int(location.get("y_nm", 0)), excluded)

def shape(path):
    edits = []
    for line in open(path):
        d = json.loads(line)
        kind = "apply" if "apply" in d else "undo" if "undo" in d else None
        if kind is None:
            continue
        body = d[kind]
        if "timing" in d:  # run's line (perfboard-client's has no timing)
            # Shaped as the API gives them: excluded ones apart (a changed excluded one among the new), the
            # first 100 of each list kept, the counts beside.
            c = body["check"]
            real = {name: [f for f in c[name + "_findings"] if not f["excluded"]] for name in ("new", "changed", "resolved")}
            gone = [f for f in c["resolved_findings"] if f["excluded"]]
            came = [f for f in c["new_findings"] if f["excluded"]][:100] + [f for f in c["changed_findings"] if f["excluded"]][:100]
            lists = {"new": sorted([from_run(f) for f in real["new"][:100]] + [from_run(f) for f in came]),
                     "changed": sorted(from_run(f) for f in real["changed"][:100]),
                     "resolved": sorted([from_run(f) for f in real["resolved"][:100]] + [from_run(f) for f in gone[:100]]),
                     "counts": [len(real[name]) for name in ("new", "changed", "resolved")]}
            nets = sorted((u["net"], u["before"], u["after"]) for u in c["unconnected_changes"])
        else:  # gRPC: excluded ones apart, changed excluded ones among the new ones
            c = body.get("check", {})
            lists = {"new": sorted([from_grpc(f, False) for f in body.get("new_findings", [])]
                                   + [from_grpc(f, True) for f in c.get("new_excluded_findings", [])]),
                     "changed": sorted(from_grpc(f, False) for f in body.get("changed_findings", [])),
                     "resolved": sorted([from_grpc(f, False) for f in body.get("resolved_findings", [])]
                                        + [from_grpc(f, True) for f in c.get("resolved_excluded_findings", [])]),
                     "counts": [c.get(name + "_count", 0) for name in ("new", "changed", "resolved")]}
            nets = sorted((u["net"], u.get("before", 0), u.get("after", 0)) for u in c.get("unconnected_changes", []))
        edits.append((lists, nets))
    return edits

first, second, grpc = (shape(path) for path in sys.argv[1:4])
new = sum(lists["counts"][0] for lists, _ in first)
print(f"   checked edits: {len(first)} edits, {new} new findings; two processes "
      f"{'equal' if first == second else 'DIFFER'}, run and gRPC {'equal' if first == grpc else 'DIFFER'}")
sys.exit(0 if first == second == grpc and len(first) == 2 and new > 0 else 1)
PY

# 4c. A refill on request (M5-T10, M5 exit check 12): one-air-max-refill.jsonl twice in two processes and once over
# gRPC: the same journal byte for byte (its REFILL entries hold the fills' hashes), the replay matches (it fills
# again and compares), and the pours' age after each answer is the one the file's comments name, in run and gRPC.
REFILLS="$REQUESTS/one-air-max-refill.jsonl"
REFILL_BOARD="$ROOT/third_party/kicad/demos/openair-max/One-Air-Max.kicad_pcb"
for run in 1 2; do
  "$E" run "$REFILL_BOARD" "$REFILLS" > "$OUT/refill.run$run.jsonl" 2> /dev/null || fail "refills: run $run exited $?"
  grep '^{"journal"' "$OUT/refill.run$run.jsonl" > "$OUT/refill.journal$run.jsonl" || fail "refills: run $run printed no journal"
done
cmp -s "$OUT/refill.journal1.jsonl" "$OUT/refill.journal2.jsonl" || fail "refills: the two runs printed different journals"
"$E" replay "$REFILL_BOARD" "$OUT/refill.journal1.jsonl" > "$OUT/refill.replay.json" 2> /dev/null || fail "refills: replay exited $?"
grep -q '"fingerprint_match":true' "$OUT/refill.replay.json" || fail "refills: the replay does not match"
"$C" run "unix:$SOCKET" "$REFILL_BOARD" "$REFILLS" > "$OUT/refill.grpc.jsonl" 2> "$OUT/refill.grpc.err" \
  || fail "refills: perfboard-client exited $?"
grep '^{"journal"' "$OUT/refill.grpc.jsonl" > "$OUT/refill.grpc-journal.jsonl" || fail "refills: no journal over gRPC"
cmp -s "$OUT/refill.journal1.jsonl" "$OUT/refill.grpc-journal.jsonl" || fail "refills: the journal over gRPC differs from run's"
python3 -I - "$OUT/refill.run1.jsonl" "$OUT/refill.run2.jsonl" "$OUT/refill.grpc.jsonl" "$OUT/refill.journal1.jsonl" <<'PY' \
  || fail "refills: an answer's pours, a refill report or the journal's REFILL entries are not as expected"
import json, sys

# After each apply and undo line: (revision, filled_at_revision, stale_since_revision or 0, a refill report's
# revision or None, why_not_checked said).
WANTED = [(1, 0, 1, None, False), (2, 2, 0, 2, True), (3, 0, 1, None, True), (4, 2, 0, None, False),
          (6, 6, 0, 6, False), (7, 2, 0, None, False)]

def answers(path):
    found = []
    for line in open(path):
        d = json.loads(line)
        kind = "apply" if "apply" in d else "undo" if "undo" in d else None
        if kind is None:
            continue
        body = d[kind]
        pours = body.get("pours", {})
        refill = body.get("refill")
        why = body.get("why_not_checked") or body.get("check", {}).get("why_not_checked", "")
        found.append((int(body.get("new_revision", 0)), int(pours.get("filled_at_revision", 0)),
                      int(pours.get("stale_since_revision", 0)), int(refill["revision"]) if refill else None,
                      bool(why)))
    return found

def without_timing(path):
    lines = [json.loads(line) for line in open(path)]
    for line in lines:
        line.pop("timing", None)
    return lines

run1, run2, grpc = (answers(path) for path in sys.argv[1:4])
problems = []
for name, got in (("run", run1), ("gRPC", grpc)):
    if got != WANTED:
        problems.append(f"{name}'s answers: {got}, wanted {WANTED}")
if without_timing(sys.argv[1]) != without_timing(sys.argv[2]):
    problems.append("the two runs gave different results (timings left out)")
entries = json.loads(open(sys.argv[4]).read())["journal"]["entries"]
refills = [entry for entry in entries if entry["kind"] == "REFILL"]
if [entry["revision"] for entry in refills] != [2, 6] or not all(
        entry["undo_steps"][0]["routing"]["fills_after"] for entry in refills):
    problems.append("the journal's REFILL entries are not revisions 2 and 6, each with its fills' hashes")
layers = sum(len(entry["undo_steps"][0]["routing"]["fills_after"]) for entry in refills)
print(f"   refills: {len(entries)} entries, {len(refills)} REFILL ({layers} zone layers hashed); two processes "
      f"{'equal' if run1 == run2 else 'DIFFER'}, run and gRPC {'equal' if run1 == grpc else 'DIFFER'}")
for problem in problems:
    print("   " + problem, file=sys.stderr)
sys.exit(1 if problems else 0)
PY

# 7. Placement jobs: request file, board.
JOBS=(
  "ecc83-scramble third_party/kicad/demos/ecc83/ecc83-pp.kicad_pcb"
  "cm5-scramble third_party/kicad/demos/cm5_minima/CM5_MINIMA_3.kicad_pcb"
  "cm5-place-7xx third_party/kicad/demos/cm5_minima/CM5_MINIMA_3.kicad_pcb"
  "multichannel-finish third_party/kicad/demos/multichannel/multichannel_mixer-unrouted.kicad_pcb"
  "multichannel-gap third_party/kicad/demos/multichannel/multichannel_mixer-unrouted.kicad_pcb"
  "one-air-max-heap third_party/kicad/demos/openair-max/One-Air-Max.kicad_pcb"
  "one-air-max-dc1-left third_party/kicad/demos/openair-max/One-Air-Max.kicad_pcb"
)
# L1-P1: the one job whose placement must be refused for copper (every legal seed puts parts inside the CM5
# module's hole clearance, B754); every other job must commit a legal placement, as before the copper check.
REFUSED_FOR_COPPER="cm5-scramble"
for job in "${JOBS[@]}"; do
  read -r name board <<< "$job"
  expect=commit
  [[ "$name" == "$REFUSED_FOR_COPPER" ]] && expect=copper
  echo "== job $name"
  for run in 1 2; do
    "$E" run "$ROOT/$board" "$REQUESTS/$name.jsonl" > "$OUT/job-$name.run$run.jsonl" 2> "$OUT/job-$name.run$run.err" \
      || fail "job $name: run $run exited $?"
    grep '^{"journal"' "$OUT/job-$name.run$run.jsonl" > "$OUT/job-$name.journal$run.jsonl" || fail "job $name: no journal"
  done
  cmp -s "$OUT/job-$name.journal1.jsonl" "$OUT/job-$name.journal2.jsonl" || fail "job $name: the two runs printed different journals"
  "$C" run "unix:$SOCKET" "$ROOT/$board" "$REQUESTS/$name.jsonl" > "$OUT/job-$name.grpc.jsonl" 2> "$OUT/job-$name.grpc.err" \
    || fail "job $name: perfboard-client exited $?"
  grep '^{"journal"' "$OUT/job-$name.grpc.jsonl" > "$OUT/job-$name.grpc-journal.jsonl" || fail "job $name: no journal over gRPC"
  cmp -s "$OUT/job-$name.journal1.jsonl" "$OUT/job-$name.grpc-journal.jsonl" \
    || fail "job $name: the journal over gRPC differs from run's"
  same_edits "$OUT/job-$name.run1.jsonl" "$OUT/job-$name.grpc.jsonl" || fail "job $name: an edit's metrics over gRPC differ from run's"
  python3 -I - "$OUT/job-$name.grpc.jsonl" "$expect" <<'PY' || fail "job $name: OptimizePlacement over gRPC"
import json, sys
jobs = [json.loads(line) for line in open(sys.argv[1]) if line.startswith('{"optimize_placement"')]
expect = sys.argv[2]  # "commit", or "copper": this job must be refused for copper (L1-P1)
problems = []
for job in jobs:
    done, progress = job["optimize_placement"], job["progress"]
    committed = bool(done["apply_result"].get("committed"))
    copper = done.get("placement_report", {}).get("not_legal_reason") == "NOT_LEGAL_REASON_COPPER"
    if expect == "copper" and (committed or not copper):
        problems.append("not refused for copper, as this job must be (B754): " + done.get("summary", ""))
    if expect == "commit" and not committed:
        problems.append("not committed: " + done.get("summary", ""))
    if progress["events"] < 1 or progress["max_gap_ms"] > 1000:
        problems.append(f"progress: {progress['events']} events, longest wait {progress['max_gap_ms']:.0f} ms")
    print(f'   grpc: {done.get("summary")}; {progress["events"]} events, longest wait {progress["max_gap_ms"]:.0f} ms')
if not jobs:
    problems.append("no optimize_placement result over gRPC")
for problem in problems:
    print("   " + problem, file=sys.stderr)
sys.exit(1 if problems else 0)
PY
  "$E" replay "$ROOT/$board" "$OUT/job-$name.journal1.jsonl" > "$OUT/job-$name.replay.json" 2> /dev/null \
    || fail "job $name: replay exited $?"
  python3 -I - "$OUT/job-$name.replay.json" "$OUT/job-$name.run1.jsonl" "$OUT/job-$name.run2.jsonl" "$expect" <<'PY' || fail "job $name: run or replay check failed"
import json, sys
replay = json.load(open(sys.argv[1]))["replay"]
runs = [[json.loads(line) for line in open(path)] for path in sys.argv[2:4]]
expect = sys.argv[4]  # "commit", or "copper" (L1-P1)
times = [line.pop("timing", None) for run in runs for line in run]
jobs = [line["optimize_placement"] for line in runs[0] if "optimize_placement" in line]
committed = sum(1 for d in runs[0] for k in ("apply", "optimize_placement") if k in d and d[k]["committed"])
problems = []
if runs[0] != runs[1]:
    problems.append("the two runs gave different results (timings left out)")
for job in jobs:
    report = job.get("report", {})
    if expect == "copper":
        check = report.get("copper_check", {})
        if job["committed"] or report.get("not_legal_reason") != "NOT_LEGAL_REASON_COPPER":
            problems.append(f'this job must be refused for copper (B754): {job.get("transaction_error")}')
        else:
            print(f'   refused for copper, as it must be (L1-P1): {check.get("seeds_checked")} of '
                  f'{check.get("legal_seeds")} legal tries checked, the best had {check.get("findings_total")} '
                  'findings; nothing changed')
    elif not job["committed"] or not report.get("legal"):
        problems.append(f'a job did not commit a legal placement: {job.get("transaction_error")}')
    else:
        search = next(t["search"] for t in times if t and "search" in t)
        print(f'   {report["movable"]} parts moved, HPWL {report["before"]["hpwl_nm"] / 1e6:.1f} -> '
              f'{report["after"]["hpwl_nm"] / 1e6:.1f} mm, {sum(s["legal"] for s in report["seeds"])} of '
              f'{len(report["seeds"])} seeds legal, search {search["search_ms"] / 1000:.1f} s on {search["threads"]} threads')
if not jobs:
    problems.append("the file has no optimize_placement line")
if replay["entries_replayed"] != committed or not replay["fingerprint_match"]:
    problems.append("the replay did not match")
for problem in problems:
    print("   " + problem, file=sys.stderr)
sys.exit(1 if problems else 0)
PY
  # KiCad's DRC on the board as loaded and after the job (D1-T13b): the job adds no hole inside a courtyard,
  # no overlapping courtyards, and no short or clearance problem between two different parts (the same parts
  # named, finding by finding). Against zone fills and old tracks they don't count: placement doesn't refill or
  # clear them (B7, B155).
  python3 -I - "$REQUESTS/$name.jsonl" > "$OUT/job-$name.drc.jsonl" <<'PY'
import sys
print('{"drc": {"full": true}}')
for line in open(sys.argv[1]):
    sys.stdout.write(line)
    if line.startswith('{"optimize_placement"'):
        print('{"drc": {"full": true}}')
PY
  "$C" run "unix:$SOCKET" "$ROOT/$board" "$OUT/job-$name.drc.jsonl" > "$OUT/job-$name.drc.out" 2> "$OUT/job-$name.drc.err" \
    || fail "job $name: the DRC run over gRPC exited $?"
  python3 -I - "$OUT/job-$name.drc.out" <<'PY' || fail "job $name: the placement left new copper or courtyard problems"
import collections, json, sys
reports = [json.loads(line)["drc"] for line in open(sys.argv[1]) if line.startswith('{"drc"')]
placed = [json.loads(line)["optimize_placement"] for line in open(sys.argv[1]) if line.startswith('{"optimize_placement"')]
if placed and not placed[0]["apply_result"].get("committed"):
    # L1-P1: only a refusal for copper places nothing and is no failure (the checks above say which job may).
    reason = placed[0].get("placement_report", {}).get("not_legal_reason")
    if reason != "NOT_LEGAL_REASON_COPPER":
        sys.exit(f"   the job placed nothing, and not for copper: {reason}")
    print("   drc after the job: not compared, nothing was placed (refused for copper)")
    sys.exit(0)
if len(reports) != 2:
    sys.exit(f"   expected a DRC before and after the job, got {len(reports)}")
loaded, after = reports
COURTYARD = ("pth_inside_courtyard", "npth_inside_courtyard", "courtyards_overlap")
# Only between two different parts: old tracks don't count (B155). L1-P1: hole_clearance too, as its check.
COPPER = ("shorting_items", "clearance", "hole_clearance")
def findings(report):
    """Each guarded finding as (type, the parts it names), counted."""
    found = collections.Counter()
    for f in report.get("findings", []):
        items = f.get("items", [])
        names = tuple(sorted(item["refdes"] for item in items if "refdes" in item))
        between_parts = len(names) == len(items) and len(set(names)) >= 2
        if f["type"] in COURTYARD or (f["type"] in COPPER and between_parts):
            found[(f["type"], names)] += 1
    return found
# A type KiCad stopped listing can't be compared. The engine lifts the limit (patch 0008), so none should be; on a
# routed board the old tracks fill the copper types (B155), and a courtyard type must never be capped.
capped = set(loaded.get("capped_types", [])) | set(after.get("capped_types", []))
new = findings(after) - findings(loaded)
problems = [f"new {kind}: {', '.join(names)}" for (kind, names), count in sorted(new.items()) for _ in range(count)]
problems += [f"{kind}: KiCad stopped counting at its limit, so it can't be checked" for kind in COURTYARD if kind in capped]
totals = collections.Counter(kind for (kind, _), count in findings(after).items() for _ in range(count))
unchecked = [kind for kind in COPPER if kind in capped]
line = ", ".join(f"{kind} {totals[kind]}" for kind in COURTYARD + COPPER)
if unchecked:
    line += f"; not checked, KiCad's limit reached (old tracks, B155): {', '.join(unchecked)}"
print("   drc after the job (courtyard findings; shorts and clearance between two parts):", line)
for problem in problems:
    print("   " + problem, file=sys.stderr)
sys.exit(1 if problems else 0)
PY
done
# The same job with one thread: the same journal (the thread count never changes the result).
python3 -I - "$REQUESTS/ecc83-scramble.jsonl" > "$OUT/job-ecc83-one-thread.jsonl" <<'PY'
import json, sys
for line in open(sys.argv[1]):
    if line.startswith('{"optimize_placement"'):
        job = json.loads(line)
        job["optimize_placement"]["threads"] = 1
        line = json.dumps(job) + "\n"
    sys.stdout.write(line)
PY
"$E" run "$ROOT/third_party/kicad/demos/ecc83/ecc83-pp.kicad_pcb" "$OUT/job-ecc83-one-thread.jsonl" 2> /dev/null \
  | grep '^{"journal"' > "$OUT/job-ecc83-one-thread.journal.jsonl" || fail "job ecc83, one thread: no journal"
cmp -s "$OUT/job-ecc83-scramble.journal1.jsonl" "$OUT/job-ecc83-one-thread.journal.jsonl" \
  || fail "job ecc83: one thread gave another journal"

# 8. The route step.
ROUTE_BOARD="$ROOT/third_party/kicad/demos/multichannel/multichannel_mixer-unrouted.kicad_pcb"
"$ROOT/scripts/get-freerouting.sh" > /dev/null || fail "route: can't fetch the pinned Freerouting"
# Where Freerouting and its Java write by default: anything newer than the stamp there is a leak. (Not all of /tmp
# and $HOME: other programs write there all the time.)
stamp="$OUT/route-stamp"
touch "$stamp"
stray() { # (find fails on a folder that isn't there; that is fine here, so `|| true` under set -e)
  find /tmp -maxdepth 1 -newer "$stamp" \( -name 'hsperfdata_*' -o -iname '*freerouting*' -o -name 'jna*' \) \
    2>/dev/null || true
  find "$HOME/.java" "$HOME/.config/freerouting" "$HOME/.local/share/freerouting" "$HOME/.freerouting" \
    -newer "$stamp" 2>/dev/null || true
}
echo "== route multichannel"
for run in 1 2; do
  "$E" run "$ROUTE_BOARD" "$REQUESTS/multichannel-route.jsonl" > "$OUT/route.run$run.jsonl" 2> "$OUT/route.run$run.err" \
    || fail "route: run $run exited $?"
  grep '^{"journal"' "$OUT/route.run$run.jsonl" > "$OUT/route.journal$run.jsonl" || fail "route: no journal"
done
cmp -s "$OUT/route.journal1.jsonl" "$OUT/route.journal2.jsonl" || fail "route: the two runs printed different journals"
"$E" replay "$ROUTE_BOARD" "$OUT/route.journal1.jsonl" > "$OUT/route.replay.json" 2> /dev/null \
  || fail "route: replay exited $?"
python3 -I - "$OUT/route.run1.jsonl" "$OUT/route.replay.json" <<'PY' || fail "route: run or replay check failed"
import json, sys
lines = [json.loads(line) for line in open(sys.argv[1])]
replay = json.load(open(sys.argv[2]))["replay"]
edits = [(kind, line[kind], line.get("timing", {})) for line in lines for kind in ("route", "undo") if kind in line]
problems = []
for kind, body, timing in edits:
    if not body["committed"]:
        problems.append(f'{kind} not committed: {body.get("transaction_error")}')
    if body["nets_not_restored"] or body["routing_mismatches"]:
        problems.append(f'{kind} at revision {body["new_revision"]} was not exact')
    if kind == "route" and body["committed"]:
        print(f'   routed: {body["report"]["created_items"]} items created, {body["metrics"]["unrouted_connections"]} '
              f'unrouted after, Freerouting {timing["router_ms"] / 1000:.1f} s, import {timing["import_ms"]:.0f} ms')
if [kind for kind, _, _ in edits] != ["route", "undo", "undo"]:
    problems.append("expected a route, an undo and a redo")
prints = [line["fingerprint"] for line in lines if "fingerprint" in line]
if len(prints) != 4 or prints[2] != prints[0] or prints[3] != prints[1] or prints[1] == prints[0]:
    problems.append(f"fingerprints: loaded, routed, undone, redone = {[p['hash'] for p in prints]}")
if replay["entries_replayed"] != 3 or not replay["fingerprint_match"]:
    problems.append("the replay did not match")
for problem in problems:
    print("   " + problem, file=sys.stderr)
sys.exit(1 if problems else 0)
PY
# Loom (M7-T5): our router through `run`, on multichannel as the engineer placed it.
LOOM_BOARD="$ROOT/third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb"
echo "== route multichannel with Loom"
for run in 1 2; do
  "$E" run "$LOOM_BOARD" "$REQUESTS/multichannel-loom.jsonl" > "$OUT/loom.run$run.jsonl" 2> "$OUT/loom.run$run.err" \
    || fail "loom: run $run exited $?"
  grep '^{"journal"' "$OUT/loom.run$run.jsonl" > "$OUT/loom.journal$run.jsonl" || fail "loom: no journal"
done
cmp -s "$OUT/loom.journal1.jsonl" "$OUT/loom.journal2.jsonl" || fail "loom: the two runs printed different journals"
"$E" replay "$LOOM_BOARD" "$OUT/loom.journal1.jsonl" > "$OUT/loom.replay.json" 2> /dev/null \
  || fail "loom: replay exited $?"
python3 -I - "$OUT/loom.run1.jsonl" "$OUT/loom.journal1.jsonl" "$OUT/loom.replay.json" <<'PY' || fail "loom: run or replay check failed"
import json, sys
lines = [json.loads(line) for line in open(sys.argv[1])]
journal = json.loads(open(sys.argv[2]).read())["journal"]
replay = json.load(open(sys.argv[3]))["replay"]
problems = []
edits = [(kind, line[kind], line.get("timing", {})) for line in lines for kind in ("route", "undo") if kind in line]
for kind, body, timing in edits:
    if not body["committed"]:
        problems.append(f'{kind} not committed: {body.get("transaction_error")}')
    elif body["nets_not_restored"] or body["routing_mismatches"]:
        problems.append(f'{kind} at revision {body["new_revision"]} was not exact')
    elif kind == "route":
        print(f'   Loom: {body["report"]["created_items"]} items, {body["metrics"]["unrouted_connections"]} unrouted '
              f'after; copy {timing["export_ms"]:.0f} ms, drawing {timing["router_ms"] / 1000:.1f} s, '
              f'import {timing["import_ms"]:.0f} ms (refill {timing["refill_ms"]:.0f} ms)')
if [kind for kind, _, _ in edits] != ["route", "undo", "undo", "undo", "route", "route"]:
    problems.append("expected a route, an undo, a redo, an undo, a route and a keep route")
prints = [line["fingerprint"]["hash"] for line in lines if "fingerprint" in line]
if len(prints) != 6 or prints[2] != prints[0] or prints[3] != prints[1] or prints[1] == prints[0]:
    problems.append(f"fingerprints: loaded, routed, undone, redone, F.Cu, keep = {prints}")
routes = [entry for entry in journal["entries"] if entry["kind"] == "ROUTE"]
if [route["router"]["name"] for route in routes] != ["loom", "loom", "loom"]:
    problems.append("expected three Loom ROUTE entries (the third names no router: Loom is the default, M7b-T16)")
elif any(track["layer"] != "F.Cu" or track["kind"] == "via" for track in routes[1]["tracks"]):
    problems.append("the F.Cu route has copper elsewhere, or a via")
elif routes[2]["router"]["existing"] != "keep" or edits[5][1]["report"]["removed_items"] != 0:
    problems.append("the keep route (M7b-T11) didn't keep the F.Cu route")
if replay["entries_replayed"] != 6 or not replay["fingerprint_match"]:
    problems.append("the replay did not match")
for problem in problems:
    print("   " + problem, file=sys.stderr)
sys.exit(1 if problems else 0)
PY
# The same file over gRPC (M7-T6: RouteJob.router and allowed_layers): the same journal, byte for byte.
"$C" run "unix:$SOCKET" "$LOOM_BOARD" "$REQUESTS/multichannel-loom.jsonl" > "$OUT/loom.grpc.jsonl" \
  2> "$OUT/loom.grpc.err" || fail "loom: perfboard-client exited $?"
grep '^{"journal"' "$OUT/loom.grpc.jsonl" > "$OUT/loom.grpc-journal.jsonl" || fail "loom: no journal over gRPC"
cmp -s "$OUT/loom.journal1.jsonl" "$OUT/loom.grpc-journal.jsonl" || fail "loom: the journal over gRPC differs from run's"
same_edits "$OUT/loom.run1.jsonl" "$OUT/loom.grpc.jsonl" || fail "loom: an edit's metrics over gRPC differ from run's"

# Saved copies (D1-T17): the routed board rebuilt from its journal, scored, saved, and loaded again.
rm -f "$OUT"/route-copy.kicad_*
"$E" replay "$ROUTE_BOARD" "$OUT/route.journal1.jsonl" --score --save-copy "$OUT/route-copy.kicad_pcb" \
  > "$OUT/route.copy.jsonl" 2> /dev/null || fail "save copy: replay exited $?"
"$E" hello "$OUT/route-copy.kicad_pcb" --no-drc > "$OUT/route-copy.hello.json" 2> /dev/null \
  || fail "save copy: the copy doesn't load"
if "$E" replay "$ROUTE_BOARD" "$OUT/route.journal1.jsonl" --save-copy "$OUT/route-copy.kicad_pcb" > /dev/null 2>&1; then
  fail "save copy: it wrote over a file"
fi
if "$E" replay "$ROUTE_BOARD" "$OUT/route.journal1.jsonl" --save-copy /tmp/perfboard-smoke-copy.kicad_pcb \
    > /dev/null 2>&1 || [[ -e /tmp/perfboard-smoke-copy.kicad_pcb ]]; then
  fail "save copy: it wrote outside build/"
fi
python3 -I - "$OUT/route.run1.jsonl" "$OUT/route.copy.jsonl" "$OUT/route-copy.hello.json" <<'PY' \
  || fail "save copy: check failed"
import json, sys
lines = [json.loads(line) for line in open(sys.argv[1])]
routed = [line["undo"]["metrics"] for line in lines if "undo" in line][-1]  # the redo: the routed board again
copy = {key: value for line in open(sys.argv[2]) for key, value in json.loads(line).items()}
hello = json.load(open(sys.argv[3]))
problems = []
if not copy.get("replay", {}).get("fingerprint_match") or "placement" not in copy or "saved_copy" not in copy:
    problems.append(f"replay --score --save-copy printed {sorted(copy)}")
if hello["unrouted_connections"] != routed["unrouted_connections"] or hello["counts"]["tracks"] == 0:
    problems.append(f'the copy: {hello["unrouted_connections"]} unrouted, the session {routed["unrouted_connections"]}')
print(f'   saved copy: loads with {hello["unrouted_connections"]} unrouted and {hello["counts"]["tracks"]} tracks; '
      f'placement score: HPWL {copy["placement"]["hpwl_nm"] / 1e6:.1f} mm, {copy["placement"]["fixed_moved"]} fixed parts moved')
for problem in problems:
    print("   " + problem, file=sys.stderr)
sys.exit(1 if problems else 0)
PY
# The same over gRPC (D1-T14): Route on the server's board thread.
"$C" run "unix:$SOCKET" "$ROUTE_BOARD" "$REQUESTS/multichannel-route.jsonl" > "$OUT/route.grpc.jsonl" \
  2> "$OUT/route.grpc.err" || fail "route: perfboard-client exited $?"
grep '^{"journal"' "$OUT/route.grpc.jsonl" > "$OUT/route.grpc-journal.jsonl" || fail "route: no journal over gRPC"
cmp -s "$OUT/route.journal1.jsonl" "$OUT/route.grpc-journal.jsonl" || fail "route: the journal over gRPC differs from run's"
same_edits "$OUT/route.run1.jsonl" "$OUT/route.grpc.jsonl" || fail "route: an edit's metrics over gRPC differ from run's"
python3 -I - "$OUT/route.grpc.jsonl" <<'PY' || fail "route: Route over gRPC"
import json, sys
routes = [json.loads(line) for line in open(sys.argv[1]) if line.startswith('{"route"')]
problems = [] if len(routes) == 1 else [f"{len(routes)} routes over gRPC, expected 1"]
for route in routes:
    done, progress = route["route"], route["progress"]
    report = done.get("route_report", {})
    if not done["apply_result"].get("committed") or not report:
        problems.append(f"not routed: {done.get('summary')}")
    if progress["events"] < 2 or progress["max_gap_ms"] > 1000:
        problems.append(f"progress: {progress['events']} events, longest wait {progress['max_gap_ms']:.0f} ms")
    print(f"   grpc: {done.get('summary')}; {progress['events']} events, longest wait {progress['max_gap_ms']:.0f} ms")
for problem in problems:
    print("   " + problem, file=sys.stderr)
sys.exit(1 if problems else 0)
PY
stray > "$OUT/route-stray.txt"
[[ ! -s "$OUT/route-stray.txt" ]] \
  || fail "route: Freerouting or its Java wrote outside the engine's folders: $(tr '\n' ' ' < "$OUT/route-stray.txt")"
jobs="$DATA/route-jobs"
[[ -d "$DATA/kicad-config" ]] || fail "the engines did not keep their data in $DATA (PERFBOARD_ENGINE_DATA, B450)"
[[ ! -d "$jobs" || -z "$(ls -A "$jobs")" ]] || fail "route: job folders left in $jobs"

# A broken last journal line must fail the replay (never fall back to an older journal in the file).
if [[ -f "$OUT/ecc83-pp.journal1.jsonl" ]]; then
  { cat "$OUT/ecc83-pp.journal1.jsonl"; echo '{"journal": {"header": "broken"}}'; } > "$OUT/broken-journal.jsonl"
  if "$E" replay "${BOARDS[0]}" "$OUT/broken-journal.jsonl" > "$OUT/broken-journal.out" 2>&1; then
    fail "replay accepted a file whose last journal line is broken"
  fi
fi

# RunDrc over gRPC (M3-T7): the counts by type equal hello's, the library checks too since M5-T6 (a part
# not checked is in neither).
echo '{"drc": {"full": true}}' > "$OUT/drc.jsonl"
"$C" run "unix:$SOCKET" "${BOARDS[0]}" "$OUT/drc.jsonl" > "$OUT/drc.grpc.jsonl" 2> "$OUT/drc.grpc.err" \
  || fail "drc: perfboard-client exited $?"
python3 -I - "$OUT/$(basename "${BOARDS[0]}" .kicad_pcb).json" "$OUT/drc.grpc.jsonl" <<'PY' || fail "drc: counts over gRPC differ from hello's"
import collections, json, sys
expected = json.load(open(sys.argv[1]))["drc"]["by_type"]
report = json.loads(open(sys.argv[2]).readline())["drc"]
got = dict(collections.Counter(f["type"] for f in report.get("findings", [])))
print(f"   drc over gRPC: {sum(got.values())} findings, same counts as hello: {got == expected}")
sys.exit(0 if got == expected else 1)
PY

# Render over gRPC (D1-T3): a PNG and an SVG of each core board, and (D1-T15) a PNG with GND highlighted and
# every mark, written by the client into build/smoke/.
mapfile -t CORE <<< "$("$ROOT/scripts/corpus-boards.sh" core)"
for b in "${CORE[@]}"; do
  name="$(basename "$b" .kicad_pcb)"
  printf '{"render": {"out": "%s", "request": {}}}\n{"render": {"out": "%s", "request": {"format": "FORMAT_SVG"}}}\n' \
    "$OUT/$name.render.png" "$OUT/$name.render.svg" > "$OUT/$name.render.jsonl"
  printf '{"render": {"out": "%s", "request": {"highlight_nets": ["GND"], "annotate_findings": true, "mark_decoupling": true, "mark_fixed_parts": true}}}\n' \
    "$OUT/$name.render-marked.png" >> "$OUT/$name.render.jsonl"
  "$C" run "unix:$SOCKET" "$b" "$OUT/$name.render.jsonl" > "$OUT/$name.render.grpc.jsonl" 2> "$OUT/$name.render.err" \
    || fail "$name: render over gRPC failed (see $OUT/$name.render.err)"
  head -c 4 "$OUT/$name.render.png" 2>/dev/null | grep -q PNG || fail "$name: the render is not a PNG"
  head -c 5 "$OUT/$name.render.svg" 2>/dev/null | grep -q '<?xml' || fail "$name: the render is not an SVG"
  head -c 4 "$OUT/$name.render-marked.png" 2>/dev/null | grep -q PNG || fail "$name: the marked render is not a PNG"
  python3 -I -c "import json,sys; [print('   render:', json.loads(l)['render']['summary']) for l in open(sys.argv[1])]" \
    "$OUT/$name.render.grpc.jsonl" || fail "$name: no render report"
done
scratch="$DATA/render"
[[ ! -d "$scratch" || -z "$(ls -A "$scratch")" ]] || fail "the renderer left files in $scratch"

kill -TERM "$SERVER" || fail "serve was not running at the end"
wait "$SERVER" || fail "serve exited $? on SIGTERM"
[[ -e "$SOCKET" ]] && fail "serve left its socket behind"

# 10. The long tests (B197), before the board folders are hashed again, so step 5 covers them too. `scripts/test.sh`
# builds the test programs first if they are not built yet.
"$ROOT/scripts/test.sh" --long > "$OUT/long-tests.txt" 2>&1 || fail "the long tests failed (see $OUT/long-tests.txt)"
echo "   long tests: $(grep -m1 'tests passed' "$OUT/long-tests.txt" || echo 'no result line')"

hash_folders > "$OUT/folders-after.sha256"
cmp -s "$OUT/folders-before.sha256" "$OUT/folders-after.sha256" \
  || { fail "board folders changed:"; diff "$OUT/folders-before.sha256" "$OUT/folders-after.sha256" >&2 || true; }
locks="$(while read -r folder; do find "$folder" -name '*.lck'; done <<< "$FOLDERS")"
[[ -z "$locks" ]] || fail "lock files left behind: $locks"

# 9. The MCP adapter over stdio (D1-T16), with its own engine.
if [[ -x "$ROOT/adapters/mcp/.venv/bin/python" ]]; then
  "$ROOT/scripts/mcp-setup.sh" --gen-only > /dev/null
  (cd "$ROOT/adapters/mcp" && .venv/bin/pytest -q -m "engine and not kicad_cli") > "$OUT/mcp.txt" 2>&1 \
    || fail "the MCP session failed (see $OUT/mcp.txt)"
  echo "   mcp: $(tail -1 "$OUT/mcp.txt")"
else
  echo "   mcp: skipped (no venv: scripts/mcp-setup.sh)"
fi

# 9b. save_board's saved board in our pinned kicad-cli (L1-T2). JOBS is the request list here, so the build
# takes its own BUILD_JOBS.
if [[ -x "$ROOT/adapters/mcp/.venv/bin/python" ]]; then
  started=$SECONDS
  cmake --build "$ROOT/build/Release" --target kicad-cli pcbnew_kiface -j "${BUILD_JOBS:-8}" \
    > "$OUT/save-build.txt" 2>&1 || fail "kicad-cli didn't build (see $OUT/save-build.txt)"
  echo "   save_board: kicad-cli and _pcbnew.kiface built in $((SECONDS - started)) s"
  rm -f "$OUT/save-check.md"
  (cd "$ROOT/adapters/mcp" && PERFBOARD_SAVE_REPORT="$OUT/save-check.md" .venv/bin/pytest -q -m kicad_cli) \
    > "$OUT/mcp-save.txt" 2>&1 || fail "save_board's check failed (see $OUT/mcp-save.txt, $OUT/save-check.md)"
  echo "   save_board: $(tail -1 "$OUT/mcp-save.txt"); counts and machine paths in $OUT/save-check.md"
else
  echo "   save_board: skipped (no venv: scripts/mcp-setup.sh)"
fi


[[ "$failed" -eq 0 ]] && echo "smoke: all checks passed" || echo "smoke: FAILED" >&2
exit "$failed"
