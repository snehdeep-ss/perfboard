#!/usr/bin/env bash
# The honest table (M5, "Better than KiCad"): what perfboard does better than KiCad, measured, each row with a note on
# whether the comparison is fair, so nobody can quote a number without it. "KiCad" is kicad-cli built from our pin with an
# empty config: it carries our patches, none of which changes which rules run. A public claim needs a real stock build (B272).
#   scripts/vs-kicad.sh [rounds]        (default 21, at least 2, alternating, the first thrown away)
# Rows 1 to 8 on the core boards (M5-T13; row 9 comes with M5-T18). Rows 2 and 3 are timed here; row 1 is read from
# build/bench/One-Air-Max.json, which `SCOPED_EDITS=1000 scripts/bench.sh` must have written for this same commit
# first (else the row says it wasn't measured); rows 4 to 8 are counts and words, measured here.
# Works on copies, with its own empty KiCad config, so it never touches the user's settings.
# Output: build/vs-kicad/table.md and table.json.
# Exit: 0 passed; 1 row 4 differs, row 5 finds our list different between two runs, or row 2, a control that must tie, is off
# by more than 5 % and 5 ms on a quiet machine; 3 the machine was disturbed
# (scripts/timing-rule.py), so the speed rows are shown and count for nothing.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/Release"
ROUNDS="${1:-21}"
[[ "$ROUNDS" -ge 2 ]] || { echo "at least 2 rounds: the first is thrown away" >&2; exit 2; }
[[ -f "$BUILD/build.ninja" ]] || { echo "no build in $BUILD: run scripts/build.sh first" >&2; exit 1; }
LIST="$("$ROOT/scripts/corpus-boards.sh" core)"   # fails here if the list is broken
mapfile -t BOARDS <<< "$LIST"
cmake --build "$BUILD" --target perfboard-engine perfboard-bench kicad-cli pcbnew_kiface -j "${JOBS:-$(nproc)}"

OUT="$ROOT/build/vs-kicad"
mkdir -p "$OUT"
rm -f "$OUT/table.md" "$OUT/table.json"   # never leave an older table that looks like this run's

# Where these numbers came from, as scripts/bench.sh says it.
COMMIT="$(git -C "$ROOT" rev-parse --short HEAD)"
[ -z "$(git -C "$ROOT" status --porcelain -- . ':!third_party')" ] || COMMIT="$COMMIT-dirty"
KICAD_COMMIT="$(git -C "$ROOT/third_party/kicad" rev-parse --short HEAD)"
[ "$(git -C "$ROOT/third_party/kicad" rev-parse HEAD)" = "$(git -C "$ROOT" rev-parse HEAD:third_party/kicad)" ] \
  || KICAD_COMMIT="$KICAD_COMMIT-moved"

python3 -I "$ROOT/scripts/timing-rule.py" start "$BUILD/bin/perfboard-bench" "$OUT/machine.json"

python3 -I - "$BUILD" "$OUT" "$ROUNDS" "${BOARDS[@]}" <<'PY'
import atexit, collections, json, os, re, shutil, statistics, subprocess, sys, tempfile, time
from pathlib import Path

build, out, rounds, boards = Path(sys.argv[1]), Path(sys.argv[2]), int(sys.argv[3]), sys.argv[4:]
tmp = Path(tempfile.mkdtemp(dir=out, prefix="work."))
LIFTED_LIMIT = "100000"  # patch 0008, as the engine sets it, so row 2 is the same work on both sides
atexit.register(shutil.rmtree, tmp, True)
# The same trace on both sides, so both report the same timer around the same code.
env = dict(os.environ, KICAD_RUN_FROM_BUILD_DIR="1", KICAD_ENABLE_WXTRACE="1", WXTRACE="KICAD_DRC_PROFILE",
           KICAD_CONFIG_HOME=str(tmp / "config"), KICAD_CACHE_HOME=str(tmp / "cache"), KICAD_DOCUMENTS_HOME=str(tmp / "docs"),
           KICAD_DRC_VIOLATION_LIMIT=LIFTED_LIMIT)
for name in ("config", "cache", "docs"):
    (tmp / name).mkdir()
FONT_STEP = "courtyard_clearance"  # about 50 ms longer in kicad-cli, very likely loading the stroke font our engine loads at start-up (B275)
MAX_CLOCK_STEP_S = 0.005


def clock_offset():
    return time.time() - time.monotonic()


def measure(command, board):
    """One run: the DRC's own time, less the step with the font, and the whole job's. KiCad's timer reads a clock that steps back
    on this machine (B274: about 1.4 s every 32 s), so a run the clock stepped during is run again, and counted."""
    global clock_steps
    for _ in range(8):
        before = clock_offset()
        start = time.perf_counter()
        done = subprocess.run(command, capture_output=True, text=True, env=env, check=False)
        wall = time.perf_counter() - start
        if abs(clock_offset() - before) > MAX_CLOCK_STEP_S:
            clock_steps += 1
            continue
        text = done.stdout + done.stderr
        total = re.search(r"DRC took (-?[0-9.]+) ms", text)
        font_step = re.search(rf"DRC provider '{FONT_STEP}' took (-?[0-9.]+) ms", text)
        if done.returncode != 0 or not total or not font_step:
            sys.exit(f"{command[0]} failed on {board.name} (exit {done.returncode}): {text[-300:]}")
        return float(total.group(1)) - float(font_step.group(1)), wall * 1000
    sys.exit(f"{board.name}: the clock stepped during 8 runs in a row")


def cli_counts(board, is_lifted):
    """kicad-cli's findings by type, its limit lifted or as shipped. Excluded findings are left out, as ours are (M5-T5:
    our engine reads the board's exclusions as kicad-cli does, and `hello`'s by_type leaves them out)."""
    cli_env = dict(env)
    if not is_lifted:
        del cli_env["KICAD_DRC_VIOLATION_LIMIT"]
    report = tmp / "counts.json"
    done = subprocess.run([str(build / "kicad/kicad-cli"), "pcb", "drc", "--format", "json", "--severity-all",
                           "--all-track-errors", "--units", "mm", "-o", str(report), str(board)],
                          capture_output=True, text=True, env=cli_env, check=False)
    if done.returncode != 0 or not report.is_file():
        sys.exit(f"kicad-cli failed on {board.name} (exit {done.returncode}): {(done.stdout + done.stderr)[-300:]}")
    found = json.loads(report.read_text())
    return dict(collections.Counter(item["type"] for item in found["violations"] + found["unconnected_items"]))


def row_4(name, board):
    """Each type kicad-cli stops counting as shipped: ours against kicad-cli with its limit lifted, which proves our number."""
    done = subprocess.run([str(build / "bin/perfboard-engine"), "hello", str(board)], capture_output=True, text=True, env=env, check=False)
    if done.returncode != 0:
        sys.exit(f"hello failed on {board.name} (exit {done.returncode}): {done.stderr[-300:]}")
    drc = json.loads(done.stdout)["drc"]
    ours = drc["by_type"]
    # M5-T6: a part whose footprint library is in no table is "not checked" for us (not counted in by_type), and a
    # lib_footprint_issues finding for kicad-cli: shown in its own column, and our number is the two together.
    not_checked = {"lib_footprint_issues": sum(lib["parts"] for lib in drc.get("libraries_not_checked", {}).values())}
    lifted, shipped = cli_counts(board, True), cli_counts(board, False)
    return [{"board": name, "type": kind, "ours": ours.get(kind, 0), "ours_not_checked": not_checked.get(kind, 0),
             "kicad_lifted": lifted.get(kind, 0), "kicad_shipped": shipped.get(kind, 0)}
            for kind in sorted(set(lifted) | set(shipped)) if lifted.get(kind, 0) != shipped.get(kind, 0)]


def finding_keys(findings, of):
    """A run's findings as sortable keys (type, text, items), for row 5."""
    return sorted(of(finding) for finding in findings)


def ours_keys(board):
    done = subprocess.run([str(build / "bin/perfboard-engine"), "hello", str(board), "--drc-items"], capture_output=True,
                          text=True, env=env, check=False)
    if done.returncode != 0:
        sys.exit(f"hello --drc-items failed on {board.name} (exit {done.returncode}): {done.stderr[-300:]}")
    drc = json.loads(done.stdout)["drc"]
    return drc, finding_keys(drc["violations"], lambda f: (f["type"], f["message"], tuple(i["id"] for i in f["items"])))


def cli_keys(board):
    """kicad-cli as shipped (its limit not lifted): the findings it lists, as keys."""
    cli_env = dict(env)
    del cli_env["KICAD_DRC_VIOLATION_LIMIT"]
    report = tmp / "shipped.json"
    done = subprocess.run([str(build / "kicad/kicad-cli"), "pcb", "drc", "--format", "json", "--severity-all",
                           "--all-track-errors", "--units", "mm", "-o", str(report), str(board)],
                          capture_output=True, text=True, env=cli_env, check=False)
    if done.returncode != 0 or not report.is_file():
        sys.exit(f"kicad-cli failed on {board.name} (exit {done.returncode}): {(done.stdout + done.stderr)[-300:]}")
    found = json.loads(report.read_text())
    return finding_keys(found["violations"] + found["unconnected_items"],
                        lambda f: (f["type"], f["description"], tuple(sorted(i["uuid"] for i in f["items"]))))


def differing(first, second):
    """How many findings one of two runs lists and the other doesn't (each side's extras, counted)."""
    a, b = collections.Counter(first), collections.Counter(second)
    return sum(((a - b) + (b - a)).values())


def rows_5_to_8(name, board):
    """Row 5: our list (`hello --drc-items`) and kicad-cli's as shipped, each in two processes. Rows 7 and 8: what
    `hello` counts (parts with an estimated courtyard; parts whose library no table holds)."""
    drc, ours_first = ours_keys(board)
    _, ours_second = ours_keys(board)
    cli_first, cli_second = cli_keys(board), cli_keys(board)
    done = subprocess.run([str(build / "bin/perfboard-engine"), "hello", str(board), "--no-drc"], capture_output=True,
                          text=True, env=env, check=False)
    model = json.loads(done.stdout)["model"] if done.returncode == 0 else {}
    lifted = cli_counts(board, True)
    return ({"board": name, "ours_findings": len(ours_first), "ours_differing": differing(ours_first, ours_second),
             "kicad_findings": len(cli_first), "kicad_differing": differing(cli_first, cli_second)},
            {"board": name, "parts": model.get("parts", 0), "estimated_courtyards": model.get("estimated_courtyards", 0),
             "kicad_missing_courtyard": lifted.get("missing_courtyard", 0)},
            {"board": name, "ours_library_findings": sum(n for kind, n in drc["by_type"].items() if kind.startswith("lib_footprint_")),
             "ours_not_checked": sum(lib["parts"] for lib in drc.get("libraries_not_checked", {}).values()),
             "kicad_library_findings": sum(n for kind, n in lifted.items() if kind.startswith("lib_footprint_"))})


def median_of(values, at):
    return statistics.median(value[at] for value in values[1:])  # the first round warms the disk and caches


clock_steps = 0
rows = []
cut_off_rows = []
same_list_rows, courtyard_rows, library_rows = [], [], []
for path in boards:
    src = Path(path)
    copy = tmp / src.stem
    shutil.copytree(src.parent, copy, ignore=shutil.ignore_patterns("*.zip", "*-backups", "fp-info-cache"))
    board = copy / src.name
    ours_command = [str(build / "bin/perfboard-engine"), "hello", str(board)]
    kicad_command = [str(build / "kicad/kicad-cli"), "pcb", "drc", "--format", "json", "--severity-all", "--all-track-errors",
                     "--units", "mm", "-o", str(tmp / "report.json"), str(board)]
    ours, kicad = [], []
    for i in range(rounds):
        for side in ("ours", "kicad") if i % 2 else ("kicad", "ours"):
            if side == "ours":
                ours.append(measure(ours_command, board))
            else:
                kicad.append(measure(kicad_command, board))
    rows.append({"board": src.stem, "ours_drc_ms": median_of(ours, 0), "kicad_drc_ms": median_of(kicad, 0),
                 "ours_job_ms": median_of(ours, 1), "kicad_job_ms": median_of(kicad, 1)})
    cut_off_rows += row_4(src.stem, board)
    same_list, courtyards, library = rows_5_to_8(src.stem, board)
    same_list_rows.append(same_list)
    courtyard_rows.append(courtyards)
    library_rows.append(library)
(out / "rows.json").write_text(json.dumps({"clock_steps": clock_steps, "rows": rows, "cut_off_rows": cut_off_rows,
                                           "same_list_rows": same_list_rows, "courtyard_rows": courtyard_rows,
                                           "library_rows": library_rows}, indent=2))
PY

python3 -I "$ROOT/scripts/timing-rule.py" end "$OUT/machine.json" | tee "$OUT/machine.txt"

python3 -I - "$OUT" "$ROUNDS" "$COMMIT" "$KICAD_COMMIT" "$ROOT/build/bench/One-Air-Max.json" <<'PY'
import json, sys
from pathlib import Path

out, rounds, commit, kicad, bench_path = Path(sys.argv[1]), int(sys.argv[2]), sys.argv[3], sys.argv[4], Path(sys.argv[5])
measured = json.loads((out / "rows.json").read_text())
rows, clock_steps, cut_off_rows = measured["rows"], measured["clock_steps"], measured["cut_off_rows"]
same_list_rows, courtyard_rows, library_rows = measured["same_list_rows"], measured["courtyard_rows"], measured["library_rows"]
# Row 1 and row 6's count come from scripts/bench.sh's report for One-Air-Max, if it was made with SCOPED_EDITS on this commit.
bench = json.loads(bench_path.read_text()) if bench_path.is_file() else {}
is_bench_here = bench.get("commit") == commit and "grpc_apply_1op_scoped_drc" in bench.get("api_steps", {})
machine = json.loads((out / "machine.json").read_text())
disturbed = machine["quiet"]["disturbed"]

lines = ["# perfboard against KiCad\n",
         f"`scripts/vs-kicad.sh`, perfboard `{commit}`, KiCad `{kicad}` with our patches, {rounds} alternating rounds, median of the last {rounds - 1}. "
         f"{machine['machine']['cpu']}, {machine['machine']['threads']} threads. "
         + ("Machine quiet." if not disturbed else "**Machine DISTURBED: these timings count for nothing.** " + "; ".join(machine["quiet"]["why"])) + "\n",
         "## Row 1: check after one small edit (One-Air-Max, warm)\n",
         "Fair, as far as it goes. Ours: one `Apply` of one op (a move, a turn or a flip) with the scoped check, over gRPC, the whole call. "
         "KiCad's: a warm whole-board DRC in the same process (`RunDrc`), because `kicad-cli pcb drc` has no scope option, so a whole board is "
         "its best case. It sets a partial check beside a whole one: it counts only beside exit check 3 (no silent miss), and only for the "
         "types the answer says it checked (row 6).\n"]
if is_bench_here:
    steps = bench["api_steps"]
    edit, drc = steps["grpc_apply_1op_scoped_drc"], steps["grpc_run_drc"]
    bench_quiet = "quiet" if not bench.get("quiet", {}).get("disturbed", True) else "DISTURBED"
    lines += ["| Ours, p50 / p99 | KiCad's warm full DRC, p50 | Ratio at p50 / at p99 | Its run |", "|---|---|---|---|",
              f"| {edit['median_ms']:.2f} / {edit['p99_ms']:.2f} ms | {drc['median_ms']:.1f} ms | "
              f"{drc['median_ms'] / edit['median_ms']:.1f} x / {drc['median_ms'] / edit['p99_ms']:.1f} x | "
              f"`scripts/bench.sh`, {edit['api_runs']} server processes, {edit['samples_per_run']} edits each, {bench_quiet} |", ""]
else:
    lines += ["Not measured in this run: `SCOPED_EDITS=1000 scripts/bench.sh` on One-Air-Max must run first, on this commit.\n"]
lines += ["## Row 2: whole-board DRC, the DRC alone\n",
         "Fair, and a tie is expected: KiCad's own timer around the same code, on both sides. It's a control. If it's off by more than 5 % and more than 5 ms, something else is wrong. 5 % of a 60 ms DRC is only 3 ms. This limit was set after seeing the numbers.",
         "Both leave out the `courtyard_clearance` step: it's about 50 ms longer in `kicad-cli`, very likely loading KiCad's stroke font, which our engine loads at start-up.\n",
         "| Board | Ours (`hello`) | `kicad-cli` | Difference |", "|---|---|---|---|"]
misses = []
for row in rows:
    diff = row["ours_drc_ms"] / row["kicad_drc_ms"] - 1
    if abs(diff) > 0.05 and abs(row["ours_drc_ms"] - row["kicad_drc_ms"]) > 5:
        misses.append(f"{row['board']} {diff * 100:+.1f} %")
    lines.append(f"| {row['board']} | {row['ours_drc_ms']:.1f} ms | {row['kicad_drc_ms']:.1f} ms | {diff * 100:+.1f} % |")
lines += ["", "## Row 3: open a board and run a full DRC, the whole job\n",
          "Shown, never claimed: each program's own start is in it, and the DRC itself is row 2. On the laptop (M5-T1) `kicad-cli` waited about 1.3 s "
          "before it opened the project, on every board (B260); on the build machine (M5-T13) the gap was about 0.05 s. Either way it isn't a DRC win.\n",
          "| Board | Ours (`hello`) | `kicad-cli pcb drc` | Gap |", "|---|---|---|---|"]
for row in rows:
    lines.append(f"| {row['board']} | {row['ours_job_ms'] / 1000:.2f} s | {row['kicad_job_ms'] / 1000:.2f} s | {(row['kicad_job_ms'] - row['ours_job_ms']) / 1000:.2f} s |")
lines += ["", "## Row 4: errors past KiCad's cut-off\n",
          "Fair. As shipped, KiCad stops at 199 findings of a type (499 for clearance and unconnected items). The right column shows that. "
          "With patch 0008's setting, `kicad-cli` must give our exact count, which proves our number. `kicad-cli` here is built from our pin, and an unpatched one can't lift it. "
          "'Not checked' (M5-T6): parts whose footprint library is in no table; kicad-cli counts each as a `lib_footprint_issues` finding, we don't, so for that type our number is the two columns together.\n",
          "| Board | Type | Ours | Ours not checked | `kicad-cli`, limit lifted | `kicad-cli`, as shipped |", "|---|---|---|---|---|---|"]
cut_off_misses = []
for row in cut_off_rows:
    not_checked = row.get("ours_not_checked", 0)
    if row["ours"] + not_checked != row["kicad_lifted"]:
        cut_off_misses.append(f"{row['board']} {row['type']}: ours {row['ours']} + {not_checked} not checked, kicad-cli {row['kicad_lifted']}")
    lines.append(f"| {row['board']} | `{row['type']}` | {row['ours']} | {not_checked} | {row['kicad_lifted']} | {row['kicad_shipped']} |")
lines += ["", "## Row 5: the same list every run\n",
          "Fair. Each side's DRC of the same board in two processes, every finding by type, text and items; how many one run lists "
          "and the other doesn't. KiCad as shipped stops listing a type at its cut-off, and which findings it lists inside such a type "
          "can change between runs (this `kicad-cli` carries our order patches, so it may be steadier than a stock one).\n",
          "| Board | Ours: findings, differing | `kicad-cli` as shipped: findings, differing |", "|---|---|---|"]
same_list_misses = []
for row in same_list_rows:
    if row["ours_differing"]:
        same_list_misses.append(f"{row['board']} {row['ours_differing']}")
    lines.append(f"| {row['board']} | {row['ours_findings']}, {row['ours_differing']} | {row['kicad_findings']}, {row['kicad_differing']} |")
lines += ["", "## Row 6: says what it didn't check\n",
          "Fair, but it's honesty, not a number. Every scoped answer lists the types it did not check, each with its reason, and every "
          "report says how old the copper pours are. `pcb drc` checks the saved pours unless told `--refill-zones` (off by default), and "
          "its report doesn't say."
          + (f" On One-Air-Max's edits ({bench_path.name}) the answer listed {len(bench['api_scoped_edits']['types_not_checked'])} types "
             f"as not checked{' and the findings with copper pours' if bench['api_scoped_edits']['pour_findings_not_checked'] else ''}."
             if is_bench_here and "api_scoped_edits" in bench else "") + "\n",
          "## Row 7: parts with no courtyard\n",
          "Fair, but ours is an estimate, not a rule. KiCad's courtyard check can't see a part with no courtyard, and `missing_courtyard` "
          "is off by default. Ours: such a part gets an estimated courtyard (its body and pads, plus a margin), and an overlap with one is a "
          "warning labelled \"estimated\" (since M5-T13 not for a part with no pad or one plated through pad: B600).\n",
          "| Board | Parts | Ours: with an estimated courtyard | `kicad-cli`: `missing_courtyard` findings |", "|---|---|---|---|"]
for row in courtyard_rows:
    lines.append(f"| {row['board']} | {row['parts']} | {row['estimated_courtyards']} | {row['kicad_missing_courtyard']} |")
lines += ["", "## Row 8: library checks\n",
          "We lose on KiCad's official libraries until M9, and say so in every report. Both sides read only the project's own library table "
          "(an empty config). A part whose library no table holds is a `lib_footprint_issues` finding for `kicad-cli`, \"not checked\" for us.\n",
          "| Board | Ours: library findings | Ours: parts not checked | `kicad-cli`: library findings |", "|---|---|---|---|"]
for row in library_rows:
    lines.append(f"| {row['board']} | {row['ours_library_findings']} | {row['ours_not_checked']} | {row['kicad_library_findings']} |")
lines += ["", "Row 9 (physics estimates) comes with M5-T18."]
if clock_steps:
    lines += ["", f"{clock_steps} run(s) were made again because the clock stepped during them (B274)."]
lines += [""]
text = "\n".join(lines)
(out / "table.md").write_text(text)
(out / "table.json").write_text(json.dumps({"commit": commit, "kicad_commit": kicad, "rounds": rounds, "clock_steps": clock_steps, "rows": rows, "cut_off_rows": cut_off_rows,
                                           "same_list_rows": same_list_rows, "courtyard_rows": courtyard_rows, "library_rows": library_rows,
                                           "row_1_from_bench": is_bench_here, **machine}, indent=2))
(out / "rows.json").unlink()
print(text)
if cut_off_misses:
    print("row 4 differs: " + "; ".join(cut_off_misses))
    sys.exit(1)
if same_list_misses:
    print("row 5: our list differs between two runs: " + "; ".join(same_list_misses))
    sys.exit(1)
if disturbed:
    sys.exit(3)
if misses:
    print("row 2 is off by more than 5 % and 5 ms: " + ", ".join(misses))
    sys.exit(1)
PY
