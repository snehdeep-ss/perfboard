"""The via sheet (M7c-T3): where Loom's vias come from, placement by placement, against Freerouting's and the
engineer's board, and gate GA's shares. The plan: docs/plan/milestones/M7c-loom-stage2.md ("The count's
items" 1 to 7, "Gate GA: the decision lines", the T3 row). It has two halves, kept apart, so the heavy half
runs on the cloud machine and the light half anywhere:

    scripts/loom-vias.sh make --label <name> [--boards one-air-max] [--placements control,1,2,3]
                              [--jobs N] [--engine PATH] [--no-freerouting | --freerouting-from DIR]
                              [--freerouting-file <board>-<placement>=PATH ...] [--kicad-cli PATH]
                              [--expect-sheet <count sheet label>] [--add]
    scripts/loom-vias.sh read --label <name>        (or --folder PATH)

**make** routes each placement with `perfboard-engine run` (the trace exists only there, not in `serve`), each
run in a fresh process, `--jobs` at a time, on the demo board in place (a board copied without its project
loses its rules):
- Loom three times: twice with `--loom-trace` and `--save-copy`, once with neither. The three track list
  hashes must be equal (else the sheet is VOID): the two traced runs show the route is the same every time,
  the plain one that the trace changes no route.
- Freerouting once, by name (`"router": "freerouting"`), with `--save-copy`, then kicad-cli's DRC of that
  copy (from our pin, `build/Release/kicad/kicad-cli`, as scripts/drc-crosscheck.sh runs it): the zones are
  refilled first (`--refill-zones`), so the connections it names as open are counted after a refill, as the
  engine's own "left" is. `--no-freerouting` skips it (it can't run on the cloud machine yet: the plan's X0
  note). A saved Freerouting run can be taken instead: the output of a `run` whose request file ends with a
  `journal` line. `--freerouting-file one-air-max-control=PATH` names one per placement (repeatable: the
  saved runs of build/m7-investigation-2026-11-11/fr/ are `oam0.out`, the engineer's placement, and
  `oam1.out`, seed 1); `--freerouting-from DIR` takes `DIR/<board>-<placement>.out` for the others (a folder
  laid out so, e.g. `one-air-max-seed1.out`). The tool replays it (`perfboard-engine replay ... --save-copy`:
  the session is imported again, Freerouting does not run) for the saved copy, then runs the DRC.
- Before anything starts it checks what the runs need: Freerouting where the engine looks for it (its build
  folder's tools/: `build/Release/tools/` for a kept engine), and kicad-cli with KiCad's `_pcbnew.kiface`
  beside it (`build/Release/pcbnew/`, as scripts/drc-crosscheck.sh builds it).
- The engine's `--save-copy` writes only under its own build folder (two folders above its own folder): with a
  kept engine (build/Release/kept/<label>/) the copy is made under build/Release/loom-vias-copies/ and moved
  into the run folder.
- Every request file is made at run time in the run folder (tests/integration/requests/ is never touched):
  the request lines of loom-ab (the heap and the placement job with its seed and the 1 mm gap for a seed,
  then the route), then `{"journal": {}}`, so the output keeps the track list or the session.
- Saved rows to compare with are written into made.json before anything runs: Freerouting's saved session
  hash and HPWL of each placement (countsheet.FREEROUTING_ROWS), and with `--expect-sheet` a count sheet's
  track list hashes (the measured run's, for gate GA's line 5: a hash that differs makes the sheet VOID).
- The held-out rows (boards.HELD_OUT_SEEDS: One-Air-Max's seeds 4 and 5, Q32 a) are refused by name before
  anything starts. `--add` routes into an existing folder only the runs it does not have yet (another
  placement, or Freerouting later).

**read** writes `sheet.md` and `sheet.json` from the run folder alone (no engine): items 1 to 7 for each
placement and gate GA's shares over every placement that has Freerouting's run and its DRC. Which vias a
connection carries comes from the final copper (viacount.py's header says why the trace alone can't tell),
with each via on no connection's path shown as "unassigned"; what the trace can say for sure (the stage of a
drawing that surely stands) is used, the rest is "stage not known". A trace from an engine with B438's new
lines names the line that drew each via and each connection's chain at the end: then every via has its stage,
and the self-check of those lines (viacount.new_line_problems) voids a placement they don't fit.
Placements are shown in the order the makes planned them. A placement with no Freerouting run (or no DRC of
it) is left out of gate GA's shares and shown with "—" for Freerouting, never as 0; a placement with an
unassigned via, or a drawn connection
with no path and no known fact, is named on the Check line and its shares are void (gate GA's line 5). With
any row left out or void, the gate is marked partial and no decision line applies.
No number on the sheet depends on the clock; no time is shown.

Output: build/loom-vias/<label>/ (made.json, runs.jsonl, sheet.md, sheet.json, and a folder per placement
with the request files, the outputs, the traces, the saved copies and the DRC report). Exit codes: 0 done, 1
VOID or a run failed or the self-check failed, 2 refused.
"""

from __future__ import annotations

import argparse
import functools
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
from collections.abc import Callable
from concurrent.futures import ThreadPoolExecutor, as_completed
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from d1demo.boardfile import BoardFileError, read_board_file
from d1demo.boards import BAR_BOARDS
from d1demo.countsheet import (
    DEFAULT_PLACEMENTS,
    Placement,
    RefusedError,
    earlier_sheet,
    freerouting_rows,
    is_freerouting_row,
    parse_placements,
    plan,
)
from d1demo.cycle import ROUTE_BUDGET_MS
from d1demo.demo import now_utc, provenance
from d1demo.loomab import request_lines
from d1demo.viacount import (
    CAUSE_WORDS,
    CAUSES,
    NEAR_NM,
    TOP_NETS,
    PlacementInput,
    RouteRun,
    ViaSheetError,
    ViaSumError,
    count_placement,
    gate_ga,
    read_drc,
    read_run_output,
    read_trace,
)
from perfboard_mcp.engine import default_engine_binary, repo_root

OUT_DIR = repo_root() / "build" / "loom-vias"
KICAD_CLI = repo_root() / "build" / "Release" / "kicad" / "kicad-cli"
DEFAULT_BOARDS = "one-air-max"
FREEROUTING_PROGRAM = "freerouting-2.5.0-linux-x64/bin/freerouting"  # under an engine's build folder/tools
KIFACE = "pcbnew/_pcbnew.kiface"  # beside our pinned kicad-cli's folder (build/Release/kicad/kicad-cli)
COPIES = "loom-vias-copies"  # under a kept engine's build folder, for --save-copy (moved into the run folder)
_LABEL_CHARS = frozenset("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")


@dataclass(frozen=True)
class RunSpec:
    """One run of a placement: its name (the files' stem), its router, and what it writes."""

    name: str
    router: str  # "loom" or "freerouting"
    is_traced: bool
    is_saved: bool


LOOM_RUNS = (
    RunSpec("loom-1", "loom", is_traced=True, is_saved=True),
    RunSpec("loom-2", "loom", is_traced=True, is_saved=True),
    RunSpec("loom-3", "loom", is_traced=False, is_saved=False),
)
FREEROUTING = RunSpec("freerouting", "freerouting", is_traced=False, is_saved=True)


def slug(placement: Placement) -> str:
    """A placement's word in file names: "control", "seed1"."""
    return placement.name.replace(" ", "")


def placement_folder(folder: Path, key: str, placement: Placement) -> Path:
    return folder / f"{key}-{slug(placement)}"


def parse_name(name: str) -> Placement:
    """A placement from its name ("control", "seed 1")."""
    return Placement() if name == "control" else Placement(int(name.removeprefix("seed ")))


# --- make: the requests and one run ---


def freerouting_route() -> dict[str, Any]:
    """Freerouting's route line, by name (Loom is the default router since M7b-T16), with the demo's budget:
    One-Air-Max's seed 3 took 2,207 s on the laptop."""
    body = {"intent": "freerouting", "router": "freerouting", "clear_existing": True}
    return {"route": {**body, "time_budget_ms": ROUTE_BUDGET_MS}}


def run_requests(key: str, placement: Placement, router: str) -> tuple[Path, list[dict[str, Any]]]:
    """The board file and the request lines of one run: loom-ab's (the setup, the placement job with its seed
    and the gap, then Loom's route), the route swapped for Freerouting's if asked, then a journal line."""
    board_file, lines = request_lines(BAR_BOARDS[key], placement)
    if router == "freerouting":
        lines = [*lines[:-1], freerouting_route()]
    return board_file, [*lines, {"journal": {}}]


def copy_place(engine: Path, sub: Path, label: str) -> Path:
    """Where the engine may write a saved copy for the placement folder `sub`: `sub` itself if it is under the
    engine's build folder (two folders above its own: Main.cpp's BuildFolder), else a folder there."""
    build = engine.resolve().parents[2]
    if sub.resolve().is_relative_to(build):
        return sub
    return build / COPIES / label / sub.name


def _clear(folder: Path, stem: str) -> None:
    """Removes what an earlier try of a run left (the engine never writes over a file)."""
    for path in folder.glob(f"{stem}.*"):
        path.unlink()


def _move_copy(place: Path, sub: Path, stem: str) -> None:
    if place == sub:
        return
    for path in place.glob(f"{stem}.*"):
        shutil.move(str(path), sub / path.name)


def run_drc(kicad_cli: Path, sub: Path, stem: str) -> str:
    """kicad-cli's DRC of the saved copy `sub/<stem>.kicad_pcb`, on a copy of its files in a scratch folder
    (kicad-cli may write settings), zones refilled, into `sub/<stem>.drc.json`. "" if it worked, else why."""
    report, log = sub / f"{stem}.drc.json", sub / f"{stem}.drc.log"
    report.unlink(missing_ok=True)
    with tempfile.TemporaryDirectory(prefix="perfboard-loom-vias-") as scratch:
        board = Path(scratch) / "board"
        board.mkdir()
        for path in sub.glob(f"{stem}.kicad_*"):
            shutil.copy(path, board / path.name)
        env = {
            **os.environ,
            "KICAD_DRC_VIOLATION_LIMIT": "100000",
            "KICAD_CONFIG_HOME": f"{scratch}/config",
            "KICAD_CACHE_HOME": f"{scratch}/cache",
            "KICAD_DOCUMENTS_HOME": f"{scratch}/docs",
        }
        if kicad_cli.resolve().is_relative_to(repo_root() / "build"):
            env["KICAD_RUN_FROM_BUILD_DIR"] = "1"  # our pinned build: its kiface and data files are there
        command = [str(kicad_cli), "pcb", "drc", "--format", "json", "--severity-all"]
        command += ["--severity-exclusions", "--all-track-errors", "--refill-zones", "--units", "mm"]
        command += ["-o", str(report), str(board / f"{stem}.kicad_pcb")]
        with log.open("w") as out:
            code = subprocess.run(command, stdout=out, stderr=subprocess.STDOUT, env=env, check=False)
    if code.returncode != 0 or not report.exists():
        return f"kicad-cli exited {code.returncode} (see {log.name})"
    return ""


def _engine(command: list[str], out: Path) -> int:
    with out.open("w") as stdout, out.with_suffix(".err").open("w") as stderr:
        return subprocess.run(command, stdout=stdout, stderr=stderr, cwd=repo_root(), check=False).returncode


def _record(key: str, placement: Placement, spec: RunSpec, out: Path, code: int) -> dict[str, Any]:
    record: dict[str, Any] = {"board": key, "placement": placement.name, "run": spec.name, "exit_code": code}
    try:
        run = read_run_output(out.read_text(), out.name)
    except (ViaSheetError, OSError) as error:
        return {**record, "failed": str(error)}
    return {**record, **summary(run)}


def summary(run: RouteRun) -> dict[str, Any]:
    """What runs.jsonl keeps of a run (the read half reads the outputs again)."""
    return {
        "router": run.router,
        "vias": run.vias,
        "left": run.left,
        "tracks_sha256": run.tracks_sha256,
        "session_sha256": run.session_sha256,
        "hpwl_nm": run.hpwl_nm,
        "may_have_hit_time_limit": run.may_have_hit_time_limit,
    }


@dataclass(frozen=True)
class MakeJob:
    """What every run of one make shares."""

    folder: Path
    label: str
    engine: Path
    kicad_cli: Path


def run_one(job: MakeJob, key: str, placement: Placement, spec: RunSpec) -> dict[str, Any]:
    """One engine run of a placement into its folder, with its saved copy moved in and, for Freerouting, the
    DRC of the copy. Its record for runs.jsonl."""
    sub = placement_folder(job.folder, key, placement)
    board_file, _ = run_requests(key, placement, spec.router)
    requests = sub / f"requests-{spec.router}.jsonl"
    place = copy_place(job.engine, sub, job.label)
    place.mkdir(parents=True, exist_ok=True)
    _clear(sub, spec.name)
    _clear(place, spec.name)
    out = sub / f"{spec.name}.out"
    command = [str(job.engine), "run", str(board_file), str(requests)]
    if spec.is_traced:
        command += ["--loom-trace", str(sub / f"{spec.name}.trace.jsonl")]
    if spec.is_saved:
        command += ["--save-copy", str(place / f"{spec.name}.kicad_pcb")]
    code = _engine(command, out)
    _move_copy(place, sub, spec.name)
    record = _record(key, placement, spec, out, code)
    if spec.router == "freerouting" and "failed" not in record:
        record["drc_failed"] = run_drc(job.kicad_cli, sub, spec.name)
    return record


def take_freerouting(job: MakeJob, key: str, placement: Placement, found: Path) -> dict[str, Any]:
    """A saved Freerouting run instead of a new one: its output copied in, replayed for the saved copy (the
    journal's session is imported again; Freerouting does not run), then the DRC."""
    sub = placement_folder(job.folder, key, placement)
    name = FREEROUTING.name
    _clear(sub, name)
    shutil.copy(found, sub / f"{name}.out")
    place = copy_place(job.engine, sub, job.label)
    place.mkdir(parents=True, exist_ok=True)
    _clear(place, name)
    board_file, _ = run_requests(key, placement, "freerouting")
    command = [str(job.engine), "replay", str(board_file), str(sub / f"{name}.out")]
    code = _engine([*command, "--save-copy", str(place / f"{name}.kicad_pcb")], sub / f"{name}.replay")
    _move_copy(place, sub, name)
    record = {**_record(key, placement, FREEROUTING, sub / f"{name}.out", 0), "taken_from": str(found)}
    if code != 0 or not (sub / f"{name}.kicad_pcb").exists():
        return {**record, "failed": f"the replay for its saved copy exited {code} (see {name}.replay)"}
    return {**record, "drc_failed": run_drc(job.kicad_cli, sub, name)}


# --- make: the plan and the run ---


def saved_expectations(
    planned: list[tuple[str, Placement]], expect_sheet: str | None
) -> dict[str, dict[str, Any]]:
    """What each placement's runs are compared with, by "<board> <placement>": Freerouting's saved row
    (session hash, HPWL, file) and, with `expect_sheet`, that count sheet's track list hash."""
    earlier = earlier_sheet(expect_sheet) if expect_sheet else {}
    found: dict[str, dict[str, Any]] = {}
    for key, placement in planned:
        saved = freerouting_rows(key)
        row = saved.rows.get(placement.name)
        entry: dict[str, Any] = {}
        if row is not None and is_freerouting_row(row):
            entry["saved_session_sha256"] = row["session_sha256"]
            entry["saved_hpwl_mm"] = (row.get("placement") or {}).get("hpwl_after_mm")
            entry["saved_from"] = ", ".join(source.file for source in saved.sources)
        if (run := earlier.get((key, placement.name))) is not None:
            entry["expected_tracks_sha256"] = run.get("tracks_sha256", "")
            entry["expected_from"] = f"build/loom-count/{expect_sheet}/runs.jsonl"
        found[f"{key} {placement.name}"] = entry
    return found


def _done_runs(folder: Path) -> set[tuple[str, str, str]]:
    path = folder / "runs.jsonl"
    if not path.exists():
        return set()
    return {
        (r["board"], r["placement"], r["run"])
        for r in (json.loads(line) for line in path.read_text().splitlines() if line.strip())
        if "failed" not in r
    }


Work = Callable[[], dict[str, Any]]


def _write_made(
    job: MakeJob,
    planned: list[tuple[str, Placement]],
    freerouting: str,
    sources: dict[str, Path],
    expect_sheet: str | None,
) -> None:
    """made.json: what each placement is compared with and this make's provenance, written before any run
    (`--add` keeps what an earlier make wrote)."""
    made_path = job.folder / "made.json"
    made: dict[str, Any] = json.loads(made_path.read_text()) if made_path.exists() else {"label": job.label}
    expected = made.setdefault("expected", {})
    for name, entry in saved_expectations(planned, expect_sheet).items():
        expected.setdefault(name, {}).update(entry)  # --add keeps what an earlier make expected
    made.setdefault("makes", []).append(
        {
            **tree_provenance(),
            "started_utc": now_utc(),
            "engine_path": str(job.engine),
            "engine_sha256": file_sha256(job.engine),
            "kicad_cli": str(job.kicad_cli),
            "freerouting": freerouting
            if not sources
            else "taken from " + ", ".join(map(str, sources.values())),
            "placements": [f"{key} {placement.name}" for key, placement in planned],
        }
    )
    made_path.write_text(json.dumps(made, indent=2) + "\n")


def _work(
    job: MakeJob, planned: list[tuple[str, Placement]], freerouting: str, sources: dict[str, Path]
) -> list[tuple[str, Work]]:
    """The request files of each placement, written, and the runs not done yet."""
    done = _done_runs(job.folder)
    work: list[tuple[str, Work]] = []
    for key, placement in planned:
        sub = placement_folder(job.folder, key, placement)
        sub.mkdir(parents=True, exist_ok=True)
        for router in ("loom", "freerouting"):
            _, lines = run_requests(key, placement, router)
            (sub / f"requests-{router}.jsonl").write_text("".join(json.dumps(x) + "\n" for x in lines))
        specs = [*LOOM_RUNS, *([FREEROUTING] if freerouting == "run" else [])]
        for spec in specs:
            if (key, placement.name, spec.name) not in done:
                call = functools.partial(run_one, job, key, placement, spec)
                work.append((f"{key} {placement.name} {spec.name}", call))
        if freerouting == "take" and (key, placement.name, "freerouting") not in done:
            call = functools.partial(
                take_freerouting, job, key, placement, sources[f"{key}-{slug(placement)}"]
            )
            work.append((f"{key} {placement.name} freerouting", call))
    return work


def make(
    job: MakeJob,
    planned: list[tuple[str, Placement]],
    jobs: int,
    freerouting: str,
    sources: dict[str, Path],
    expect_sheet: str | None,
) -> list[dict[str, Any]]:
    """Routes what is planned and not done yet, `jobs` runs at a time, writing each record as it ends.
    `freerouting`: "run", "skip" or "take" (the saved run of each placement in `sources`, by
    "<board>-<placement>"). The records of this make."""
    work = _work(job, planned, freerouting, sources)
    _write_made(job, planned, freerouting, sources, expect_sheet)
    records: list[dict[str, Any]] = []
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        futures = {pool.submit(call): name for name, call in work}
        for future in as_completed(futures):
            record = future.result()
            records.append(record)
            with (job.folder / "runs.jsonl").open("a") as out:
                out.write(json.dumps(record) + "\n")
            said = record.get("failed") or (
                f"vias {record['vias']}, left {record['left']}, "
                f"hash {(record['tracks_sha256'] or record['session_sha256'])[:8]}"
            )
            print(f"[{len(records)}/{len(work)}] {futures[future]}: {said}", flush=True)
    return records


def tree_provenance() -> dict[str, Any]:
    """demo.provenance with its commit named for what it is: the checkout's (the tree's), not the kept
    engine's (the engine's own commit is in its journal header; its sha256 is recorded beside)."""
    found = provenance()
    found["tree_commit"] = found.pop("engine_commit")
    found["tree_dirty"] = found.pop("engine_dirty")
    return found


def file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


# --- read: the folder ---


@dataclass
class FolderRead:
    made: dict[str, Any]
    placements: list[dict[str, Any]]
    void: list[str]
    checks: list[str]
    waiting: list[str]
    left_out: list[str] = field(default_factory=list)  # placements of boards not in today's set


def _placements_of(folder: Path, made: dict[str, Any]) -> list[tuple[str, Placement]]:
    """The placements of a folder in a fixed order, so the same runs give the same sheet: the order the makes
    planned them (made.json), then any other placement in runs.jsonl, sorted."""
    path = folder / "runs.jsonl"
    if not path.exists():
        raise ViaSheetError(f"no runs.jsonl in {folder}: make the runs first")
    planned = [name for one in made.get("makes", []) for name in one.get("placements", [])]
    found = {
        f"{r['board']} {r['placement']}"
        for r in (json.loads(line) for line in path.read_text().splitlines() if line.strip())
    }
    names = [n for n in dict.fromkeys(planned) if n in found] + sorted(found - set(planned))
    return [(name.split(" ", 1)[0], parse_name(name.split(" ", 1)[1])) for name in names]


def _loom_runs(sub: Path, name: str, void: list[str], waiting: list[str]) -> list[RouteRun] | None:
    runs = []
    for spec in LOOM_RUNS:
        out = sub / f"{spec.name}.out"
        if not out.exists():
            waiting.append(f"{name} {spec.name}")
            return None
        try:
            runs.append(read_run_output(out.read_text(), f"{name} {spec.name}"))
        except ViaSheetError as error:
            void.append(str(error))
            return None
    hashes = [run.tracks_sha256 for run in runs]
    if "" in hashes or len(set(hashes)) > 1:
        void.append(
            f"{name}: the three Loom runs gave track lists {' / '.join(h[:8] or 'none' for h in hashes)}"
        )
    return runs


def read_placement(
    folder: Path, key: str, placement: Placement, made: dict[str, Any], result: FolderRead
) -> dict[str, Any] | None:
    """One placement's count from its folder, or None if its Loom runs are not all there or can't be read
    (said in `result`). ViaSumError if the self-check fails."""
    name = f"{key} {placement.name}"
    sub = placement_folder(folder, key, placement)
    runs = _loom_runs(sub, name, result.void, result.waiting)
    if runs is None:
        return None
    traces = []
    for spec in LOOM_RUNS[:2]:
        path = sub / f"{spec.name}.trace.jsonl"
        if not path.exists():
            result.void.append(f"{name}: no trace {path.name}")
            return None
        traces.append(read_trace(path.read_text()))
    if traces[0].tracks_sha256 != runs[0].tracks_sha256:
        result.void.append(f"{name}: the trace's track list hash is not its run's")
    if traces[0].finals != traces[1].finals:
        result.checks.append(f"{name}: the two traces give other copper per connection")
    try:
        loom_board = read_board_file(sub / "loom-1.kicad_pcb")
        engineer = read_board_file(BAR_BOARDS[key].reference)
    except (BoardFileError, OSError) as error:
        result.void.append(f"{name}: {error}")
        return None
    fr, open_items = _freerouting(sub, name, result)
    data = PlacementInput(name, key, traces[0], runs[0], loom_board, engineer, fr, open_items)
    count = count_placement(data)
    expected = made.get("expected", {}).get(name, {})
    locked = sum(1 for via in loom_board.vias if via.locked)
    count["runs"] = _run_facts(runs, fr, expected, result, name, locked)
    if count["void_reasons"]:
        reasons = "; ".join(count["void_reasons"])
        result.checks.append(f"{name}: {reasons}: its shares are VOID (left out of gate GA, line 5)")
    return count


def _freerouting(sub: Path, name: str, result: FolderRead) -> tuple[RouteRun | None, Any]:
    out = sub / "freerouting.out"
    if not out.exists():
        return None, None
    try:
        run = read_run_output(out.read_text(), f"{name} freerouting")
    except ViaSheetError as error:
        result.checks.append(f"{name}: Freerouting's run can't be read ({error})")
        return None, None
    drc = sub / "freerouting.drc.json"
    if not drc.exists():
        result.checks.append(
            f"{name}: no DRC of Freerouting's saved copy, so item 3 and gate GA leave it out"
        )
        return run, None
    return run, read_drc(drc.read_text())


def _run_facts(
    runs: list[RouteRun],
    fr: RouteRun | None,
    expected: dict[str, Any],
    result: FolderRead,
    name: str,
    locked: int,
) -> dict[str, Any]:
    """The runs' hashes against each other and against the saved rows, and the route line's via count
    against the track list's; a hash that is not the expected one voids the sheet (gate GA's line 5), the
    rest goes into the Check line."""
    checks = result.checks
    in_list = sum(1 for track in runs[0].tracks if track.kind == "via")
    facts: dict[str, Any] = {
        "loom_tracks_sha256": [run.tracks_sha256 for run in runs],
        "expected_tracks_sha256": expected.get("expected_tracks_sha256"),
        "freerouting_session_sha256": fr.session_sha256 if fr else None,
        "saved_session_sha256": expected.get("saved_session_sha256"),
        "engine_commit": runs[0].engine_commit,
        "kicad_commit": runs[0].kicad_commit,
        "route_line_vias": runs[0].vias,
        "track_list_vias": in_list,
        "board_locked_vias": locked,
    }
    want = facts["expected_tracks_sha256"]
    if want and want != runs[0].tracks_sha256:
        result.void.append(
            f"{name}: Loom's track list `{runs[0].tracks_sha256[:8]}` is not the measured run's `{want[:8]}` "
            "(gate GA's line 5)"
        )
    if runs[0].vias is not None and runs[0].vias - locked != in_list:
        checks.append(
            f"{name}: the route line says {runs[0].vias} vias, the track list has {in_list} and the board's "
            f"own locked vias are {locked}: {runs[0].vias - locked - in_list} not accounted for"
        )
    saved = facts["saved_session_sha256"]
    if fr is not None and saved and saved != fr.session_sha256:
        checks.append(f"{name}: Freerouting's session is not the saved row's ({saved[:8]})")
    hpwl = {run.hpwl_nm for run in [*runs, *([fr] if fr else [])]}
    if len(hpwl) > 1:
        checks.append(f"{name}: the runs were not given the same placement (HPWL differs)")
    saved_hpwl, mine = expected.get("saved_hpwl_mm"), runs[0].hpwl_nm
    if saved_hpwl is not None and mine is not None and abs(saved_hpwl - mine / 1e6) > 0.05:
        checks.append(
            f"{name}: the saved Freerouting row was made on another placement (HPWL {saved_hpwl} mm)"
        )
    if any(run.may_have_hit_time_limit for run in runs):
        checks.append(f"{name}: a clock limit may have fired in a Loom run")
    return facts


def read_folder(folder: Path) -> FolderRead:
    """Every placement's count in a run folder (ViaSumError if a self-check fails). A placement of a board
    the bar no longer has (one was dropped in 2026-11, BACKLOG B947) is left out and named in `left_out`:
    its engineer's board is not read any more."""
    made_path = folder / "made.json"
    made = json.loads(made_path.read_text()) if made_path.exists() else {}
    result = FolderRead(made, [], [], [], [])
    for key, placement in _placements_of(folder, made):
        if key not in BAR_BOARDS:
            result.left_out.append(f"{key} {placement.name}")
            continue
        if (count := read_placement(folder, key, placement, made, result)) is not None:
            result.placements.append(count)
    return result


# --- read: the sheet ---


def _pct(value: float) -> str:
    return f"{100 * value:.1f} %"


def _num(value: float | None) -> str:
    return "—" if value is None else f"{value:,.1f}" if isinstance(value, float) else f"{value:,}"


def _gap(value: int | None) -> str:
    return "—" if value is None else f"{value:+d}"


def _mm_cell(lengths: dict[str, float]) -> str:
    return ", ".join(f"{layer} {mm:,.0f}" for layer, mm in lengths.items()) or "—"


EXPLAIN = [
    "## What the numbers are",
    "",
    "- **Vias** of a router are counted on its own output: Loom's track list in the journal, Freerouting's "
    "session text in the journal. The engineer's are the board file as shipped. One run of each counts; Loom "
    "routes three times and its three track list hashes must be equal.",
    "- **A connection's vias** come from the final copper, not the trace: the tool joins the net's tracks "
    "and vias as the engine does (copper that overlaps on a shared layer, by the journal's widths; a piece "
    "and a pad's box), walks them from one of its pads to the other, and gives each via to the first "
    "connection (in the order they were first drawn) whose path uses it. A via on no path is **unassigned**. "
    "So per net the vias add up to the track list's. Of several paths as short, the tool takes one fixed "
    "way, the same every run, which can differ from the engine's own choice where the net's copper has a "
    "loop: **loop choice** counts the connections where the other choice gives other vias. The trace's own "
    "count (its last kept try's vias) is not the copper: a try counts only the path it drew, a re-draw keeps "
    "old copper, and a take-out names nets, not connections. **Trace equals copper** says on how many "
    "connections the two agree: a cross-check, not a gate.",
    "- **Gate GA's line 5, the self-check:** a placement with any unassigned via, or a drawn connection with "
    "no path and no known fact, is named on the Check line and its shares are **VOID**: left out of gate GA.",
    "- **Stage not known:** the trace says for sure how a connection was drawn only when it was drawn once, "
    "that drawing can't have been undone (the passes and a repair put back their best drawing at the end, "
    "silently, when connections are still left), and nothing later could have touched its net's copper "
    "unseen (a take-out of its net, a clean-up of its net, a thermal repair, the fallback). Every other "
    'connection is "stage not known" in item 4. In gate GA it is a bucket only for vias that are not (c): '
    "(c) is read by shape alone, whatever the stage; (b), (d) and other need the stage.",
    "- **Item 1, the floor:** a connection whose two pads share no routable copper layer needs a via; a net "
    "whose pads don't all share one routable layer needs at least one. So the floor is the least vias any "
    "router needs, not a target. A routable layer is a copper layer that is not a power plane.",
    "- **Item 3, like for like:** the nets Freerouting left open are read from kicad-cli's DRC of its saved "
    "copy. Matching an open item to a Loom connection works only where the item names both pads; shown, not "
    "used by gate GA.",
    "- **Item 4, by stage:** how each connection's final copper was drawn, where that is sure. **Planned "
    "vias against final vias "
    "are not here:** no output of a route has the plan's vias (BACKLOG B433, a question at gate GA).",
    f"- **Item 5, by shape:** a connection's vias here are those on its path in the final copper (shared "
    "vias count for each connection whose path uses them). A down and up pair is a connection with 2 vias "
    "whose pads share a layer. "
    "**Hops over is a stand-in:** the other nets' track pieces that cross the straight line between two vias "
    "of a connection, on the layer it left. A detour round them is not seen; it is a guide, not a fact. "
    f"Item 6 counts vias within {NEAR_NM / 1e6:.0f} mm of the named chips' pad boxes.",
    "- **Gate GA:** each net's excess is Loom's vias minus Freerouting's on that net, if more. A net with a "
    "pour goes to (a), a signal net Freerouting left open to (e), the rest is shared over the net's "
    "connections by their vias and each connection's cause, read in this order: (c) if its pads share a "
    "layer, it has 2 or more vias and no via pair hops over another net, or 3 or more vias where its pads "
    "share none, whatever drew it; then stage not known, if the drawing that stands is not sure; (b) a "
    "pair that hops over others, drawn by the passes or drawn again at once; (d) the rest drawn by the first "
    "pass; other (thermal repair, clean-up, fallback, passes' vias with no hopping pair); unassigned (a "
    "net's excess shared to its vias on no path); unread (a pad not found). The lines below are the plan's "
    "arithmetic only; the lead reads them and decides.",
]


def _ga_head(ga: dict[str, Any]) -> list[str]:
    """What the shares are over, and the partial banner when rows are left out or void."""
    lines = []
    if ga["partial"]:
        lines += [
            f"**partial: {ga['rows_used']} of the {ga['rows_needed']} rows the gate needs; no decision line "
            "applies yet.** The lines below say only what they would say if these rows were all.",
            "",
        ]
    said = f"Over {len(ga['placements'])} placement(s): {', '.join(ga['placements']) or 'none'}."
    if ga["left_out"]:
        said += f" Left out (no Freerouting run or DRC): {', '.join(ga['left_out'])}."
    for name, reasons in ga["void"].items():
        said += f" VOID (line 5): {name}: {'; '.join(reasons)}."
    return [*lines, said, ""]


def _ga_lines(ga: dict[str, Any]) -> list[str]:
    lines = ["## Gate GA: the shares", "", *_ga_head(ga)]
    if not ga["placements"]:
        return [*lines, "No shares yet.", ""]
    would = "would say (on these rows alone)" if ga["partial"] else "says"
    lines += [f"| Cause | Excess vias | Share of E | Decision line 3 {would} |", "|---|---|---|---|"]
    for cause in CAUSES:
        said = ga["line3"].get(cause, "shown, not a candidate")
        lines.append(
            f"| {CAUSE_WORDS[cause]} | {ga['causes'][cause]:,.1f} | {_pct(ga['shares'][cause])} | {said} |"
        )
    stopped = "**yes: GA is ⛔ by line 4**" if ga["line4_stopped"] else "no"
    if ga["partial"]:
        stopped = f"not decided (partial); on these rows alone: {'yes' if ga['line4_stopped'] else 'no'}"
    lines += [
        "",
        f"E (the excess, summed) = **{ga['excess']:,.1f}**; the gap (Loom's vias minus Freerouting's, all "
        f"nets) = {ga['gap']:,}. Of (a), {ga['a_on_nets_freerouting_left_open']:,.0f} sit on nets "
        f"Freerouting left open. (a) to (d) together: {_pct(ga['candidates_share'])}. No single cause "
        f"(line 4): {stopped}.",
        "",
    ]
    return lines


def _runs_lines(p: dict[str, Any]) -> list[str]:
    runs = p["runs"]
    hashes = runs["loom_tracks_sha256"]
    same = "equal" if len(set(hashes)) == 1 and hashes[0] else "NOT equal"
    expected = runs["expected_tracks_sha256"]
    want = (
        "; not compared with the measured run (no --expect-sheet)"
        if not expected
        else f"; the measured run's `{expected[:8]}`: {'equal' if expected == hashes[0] else 'NOT equal'}"
    )
    lines = [
        f"Loom: {p['loom_vias']} vias, {p['loom_left']} left; track lists `{hashes[0][:8]}` x3 {same}{want} "
        f"(engine `{runs['engine_commit']}`, KiCad `{runs['kicad_commit']}`). "
        f"Connections in the trace: {p['connections']} (the route line says {p['trace_connection_count']}).",
        f"Vias: the route line {_num(runs['route_line_vias'])} = the track list {runs['track_list_vias']} "
        f"+ the board's own locked vias {runs['board_locked_vias']}"
        + (
            ""
            if runs["route_line_vias"] is None
            or runs["route_line_vias"] == runs["track_list_vias"] + runs["board_locked_vias"]
            else " (NOT equal: see the Check line)"
        )
        + ".",
    ]
    session, saved = runs["freerouting_session_sha256"], runs["saved_session_sha256"]
    if session is None:
        lines.append("Freerouting: no run in this folder.")
    else:
        compare = (
            "" if not saved else f"; the saved row's `{saved[:8]}`: {'equal' if saved == session else 'NOT'}"
        )
        lines.append(
            f"Freerouting: {p['freerouting_vias']} vias, {p['freerouting_left']} left; session "
            f"`{session[:8]}`{compare}."
        )
    lines.append(f"The engineer's board: {p['engineer_vias']} vias.")
    return lines


def _items_lines(p: dict[str, Any]) -> list[str]:
    floor, by_net, like = p["item1_floor"], p["item2_by_net"], p["item3_like_for_like"]
    lines = [
        "",
        f"**1. The floor** (routable layers: {', '.join(floor['routable_layers'])}): "
        f"{floor['connections_sharing_no_layer']} connections share no routable layer (on "
        f"{floor['on_nets']} nets); {floor['nets_needing_a_via']} nets need at least one via "
        f"({floor['nets_needing_a_via_pour']} with a pour, {floor['nets_needing_a_via_signal']} signal): "
        "the least vias is "
        f"{floor['nets_needing_a_via']}. Pads not found in the saved copy: {floor['pads_not_found']}.",
        "",
        f"**2. Net by net**, the {TOP_NETS} nets with the largest gap (with no Freerouting run: the most "
        "Loom vias; track mm by layer):",
        "",
        "| Net | Pour | Loom vias | Freerouting vias | Engineer's vias | Gap | Loom track mm | Freerouting "
        "track mm |",
        "|---|---|---|---|---|---|---|---|",
    ]
    rows = {r["net"]: r for r in by_net["rows"]}
    for net in by_net["top"]:
        r = rows[net]
        lines.append(
            f"| {net} | {'yes' if r['pour'] else ''} | {r['loom_vias']} | {_num(r['freerouting_vias'])} | "
            f"{r['engineer_vias']} | {_gap(r['gap'])} | {_mm_cell(r['loom_mm'])} | "
            f"{_mm_cell(r['freerouting_mm'])} |"
        )
    totals = by_net["totals"]
    lines += [
        "",
        "Totals, nets with a pour / signal nets: Loom "
        f"{totals['loom_vias']['pour']} / {totals['loom_vias']['signal']}, Freerouting "
        f"{_num(totals['freerouting_vias']['pour'])} / {_num(totals['freerouting_vias']['signal'])}, "
        "**7. the engineer's board** "
        f"{totals['engineer_vias']['pour']} / {totals['engineer_vias']['signal']}.",
        "",
    ]
    if like is None:
        lines.append("**3. Like for like:** no DRC of Freerouting's saved copy here.")
    else:
        lines.append(
            f"**3. Like for like:** Freerouting left {like['open_items']} connections open, on "
            f"{len(like['open_nets'])} nets ({', '.join(f'{n} {k}' for n, k in like['open_by_net'].items())})"
            ". "
            f"On those nets Loom has {like['loom_vias_on_open_nets']} vias, Freerouting "
            f"{like['freerouting_vias_on_open_nets']}. The gap {like['gap']:+d}; with those nets taken out "
            f"{like['gap_without_open_nets']:+d}. By connection (shown, not used): "
            f"{like['matched_to_a_loom_connection']} of {like['open_items_with_two_pads']} two-pad open "
            f"items are Loom connections, with {like['loom_vias_on_matched_connections']} Loom vias."
        )
    return lines


def _pour_words(p: dict[str, Any]) -> str:
    """The sheet's words on the join vias (B711): those a fill joins ("down to a pour"), those the fill check
    kept as routing though no fill joins them, and the most one pad's join left standing; nothing with none.
    Each list names the nets by name, then the count, as the unassigned list does."""
    joined, kept = p["pour_vias"], p["pour_vias_kept_unjoined"]
    if not joined and not kept:
        return ""

    def nets(by_net: dict[str, int]) -> str:
        return f" ({', '.join(f'{net} {n}' for net, n in sorted(by_net.items()))})" if by_net else ""

    return (
        f"; vias down to a pour (a join's, a fill joins it; counted apart, in no connection's count) {joined}"
        f"{nets(p['pour_vias_by_net'])}"
        f"; join vias kept though no fill joins them (counted apart too) {kept}"
        f"{nets(p['pour_vias_kept_unjoined_by_net'])}"
        f", at most {p['pour_vias_per_pad_max']} for one pad"
    )


def _shape_lines(p: dict[str, Any]) -> list[str]:
    stage, shape, place = p["item4_by_stage"], p["item5_by_shape"], p["item6_by_place"]
    new = p.get("new_lines")
    if new is None:
        heading = "each connection's final copper; planned vias: not in this trace, B433"
    else:
        heading = (
            "each via by the line that drew it, from the trace's new lines (B438); the plan's vias: "
            f"{new['planned_vias']}"
        )
    lines = [
        "",
        f"**4. By stage** ({heading}): "
        + "; ".join(f"{how} {v['connections']} connections, {v['vias']} vias" for how, v in stage.items())
        + ".",
        "",
        "**5. By shape:** connections with 0 / 1 / 2 / 3 or more vias on their path / no path: "
        + " / ".join(str(v) for v in shape["connections_by_vias"].values())
        + f". Down and up pairs: {shape['down_and_up']}, hopping over 0 / 1 / 2 / 3 or more other-net pieces "
        "(the stand-in) / not read: "
        + " / ".join(str(v) for v in shape["down_and_up_by_hops"].values())
        + f". All via pairs read: {shape['via_pairs_read']}, {shape['via_pairs_hopping_nothing']} hop over "
        "nothing; connections with 2 or more vias not read: "
        f"{shape['connections_with_2_or_more_vias_not_read']}.",
        "",
    ]
    if place is None:
        lines.append("**6. By place:** no fine-pitch chips named for this board.")
    else:
        fr = place["freerouting"]
        fr_text = "—" if fr is None else f"{fr[0]} near, {fr[1]} elsewhere"
        lines.append(
            f"**6. By place** (within {NEAR_NM / 1e6:.0f} mm of the pad boxes of "
            f"{', '.join(place['parts'])}): "
            f"Loom {place['loom'][0]} near, {place['loom'][1]} elsewhere; Freerouting {fr_text}; the "
            f"engineer's board {place['engineer'][0]} near, {place['engineer'][1]} elsewhere."
        )
    cross, unknown = p["trace_against_copper"], p["stage_not_known"]
    lines += [
        "",
        f"**The split's own numbers:** unassigned vias {sum(p['unassigned'].values())}"
        + (f" ({', '.join(f'{n} {k}' for n, k in p['unassigned'].items())})" if p["unassigned"] else "")
        + _pour_words(p)
        + f"; stage not known: {unknown['connections']} connections with {unknown['vias']} vias; unread "
        f"vias {p['unread_vias']}. Trace equals copper on {cross['trace_equals_path']} of "
        f"{cross['joined']} "
        f"joined connections ({cross['stage_known_trace_equals_path']} of the {cross['stage_known']} whose "
        f"stage is known); {cross['no_path']} drawn connections have no path in the final copper"
        + _no_path_words(p["no_path"])
        + f"; loop choice: {p['loop_choice']} connections; the trace's own count "
        f"misses the track list on {p['trace_nets_differ']} nets." + _new_lines_words(new),
    ]
    if (ga := p.get("gate_ga")) is not None:
        lines += [
            "",
            f"**Gate GA on this placement:** excess {ga['excess']:,.1f} (gap {ga['gap']:+,}): "
            + ", ".join(
                f"({c}) {v:,.1f}" if len(c) == 1 else f"{c} {v:,.1f}" for c, v in ga["causes"].items()
            )
            + ".",
        ]
    return lines


def _new_lines_words(new: dict[str, Any] | None) -> str:
    if new is None:
        return " The trace has no `final` lines (an engine before B438): the stage is read the old way."
    return (
        f" The new lines (B438): {new['with_a_maker']} of {new['final_vias']} final vias have the line that "
        f"drew them; {new['connections']} connections have a `final` line; the paths are the engine's own "
        f"chains (their hops too), and the tool's walk would differ on {new['walk_differs']} connections "
        f"with {new['walk_differs_vias']} vias."
    )


def _no_path_words(rows: list[dict[str, Any]]) -> str:
    if not rows:
        return ""
    return " (" + ", ".join(f"c{r['c']} {r['net']}: {r['fact'] or 'no known fact'}" for r in rows) + ")"


def left_out_line(names: list[str]) -> str:
    """The line that names what a saved folder holds but today's set does not."""
    return f"left out (not in today's set): {', '.join(names)}"


def sheet_md(label: str, result: FolderRead, ga: dict[str, Any]) -> str:
    """The sheet as Markdown: what voids it or is not complete, the provenance, the plain words, gate GA's
    shares, then each placement's items 1 to 7."""
    lines = [f"# Loom via sheet: {label}", ""]
    if result.void:
        lines += [f"**VOID: {'; '.join(result.void)}.**", ""]
    if result.checks:
        lines += [f"**Check: {'; '.join(result.checks)}.**", ""]
    if result.waiting:
        lines += [f"**Not complete: still waiting for {', '.join(result.waiting)}.**", ""]
    if result.left_out:
        lines += [left_out_line(result.left_out), ""]
    for made in result.made.get("makes", []):
        tree = made.get("tree_commit", made.get("engine_commit", "?"))
        lines.append(
            f"Made {made.get('made', '?')}, {made.get('machine', '?')}; engine "
            f"`{made.get('engine_path', '?')}` "
            f"(sha256 `{made.get('engine_sha256', '')[:12]}`; the tree's commit then `{tree}`, not the "
            "engine's: "
            "the engine's own is in each placement's line); "
            f"Freerouting: {made.get('freerouting', '?')}."
        )
    lines += ["No time is shown: no number here depends on the clock.", "", *EXPLAIN, "", *_ga_lines(ga)]
    for p in result.placements:
        lines += [f"## {p['name']}", "", *_runs_lines(p), *_items_lines(p), *_shape_lines(p), ""]
    return "\n".join(lines) + "\n"


def write_sheet(folder: Path, label: str) -> tuple[Path, list[str]]:
    """Reads the folder, writes sheet.md and sheet.json; the sheet's path and what voids it."""
    result = read_folder(folder)
    if result.left_out:
        print(left_out_line(result.left_out), file=sys.stderr)
    ga = gate_ga(result.placements)
    (folder / "sheet.md").write_text(sheet_md(label, result, ga))
    data: dict[str, Any] = {"label": label, "void": result.void, "checks": result.checks}
    data["waiting"] = result.waiting
    if result.left_out:
        data["left_out"] = result.left_out
    data |= {"placements": result.placements, "gate_ga": ga}
    (folder / "sheet.json").write_text(json.dumps(data, indent=1, sort_keys=True) + "\n")
    return folder / "sheet.md", result.void


# --- the command line ---


def _label(parser: argparse.ArgumentParser, label: str) -> str:
    if not label or label[0] == "." or not set(label) <= _LABEL_CHARS:
        parser.error("--label is letters, digits, - _ and . (not first)")
    return label


def _make_main(parser: argparse.ArgumentParser, args: argparse.Namespace) -> int:
    label = _label(parser, args.label)
    if args.jobs < 1:
        parser.error("--jobs is at least 1")
    try:
        boards = [key.strip() for key in args.boards.split(",")]
        planned = plan(BAR_BOARDS, boards, parse_placements(args.placements) if args.placements else None)
        if args.expect_sheet:
            earlier_sheet(args.expect_sheet)
    except RefusedError as error:
        print(f"loom-vias: {error}", file=sys.stderr)
        return 2
    if not planned:
        parser.error("nothing to route")
    folder = OUT_DIR / label
    if (folder / "runs.jsonl").exists() and not args.add:
        parser.error(f"build/loom-vias/{label}/ already has runs: pick another --label, or --add")
    engine = Path(args.engine).resolve() if args.engine else default_engine_binary()
    if not engine.is_file():
        parser.error(f"no engine at {engine}: run scripts/build.sh, or name one with --engine")
    kicad_cli = Path(args.kicad_cli).resolve() if args.kicad_cli else KICAD_CLI
    try:
        sources = freerouting_sources(planned, args.freerouting_from, args.freerouting_file or [])
    except RefusedError as error:
        parser.error(str(error))
    freerouting = "skip" if args.no_freerouting else "take" if sources else "run"
    if missing := missing_tools(engine, kicad_cli, freerouting):
        parser.error("not ready: " + "; ".join(missing))
    folder.mkdir(parents=True, exist_ok=True)
    job = MakeJob(folder, label, engine, kicad_cli)
    records = make(job, planned, args.jobs, freerouting, sources, args.expect_sheet)
    failed = any("failed" in r for r in records)
    return max(_read_main(folder, label), 1 if failed else 0)


def freerouting_sources(
    planned: list[tuple[str, Placement]], folder: str | None, files: list[str]
) -> dict[str, Path]:
    """The saved Freerouting run of each planned placement, by "<board>-<placement>": `files`
    ("one-air-max-control=PATH") first, then `folder`/<board>-<placement>.out. Empty if neither is given;
    RefusedError if a placement has none, a file is not there, or a name is not a planned placement."""
    if folder is None and not files:
        return {}
    names = [f"{key}-{slug(p)}" for key, p in planned]
    found: dict[str, Path] = {}
    for given in files:
        name, sep, path = given.partition("=")
        if not sep or name not in names:
            raise RefusedError(f"--freerouting-file {given}: give <board>-<placement>=PATH, one of {names}")
        found[name] = Path(path).resolve()
    for name in names:
        if name not in found and folder is not None:
            found[name] = Path(folder).resolve() / f"{name}.out"
    if missing := [
        f"{n}: {found[n]}" if n in found else n for n in names if not found.get(n, Path()).is_file()
    ]:
        raise RefusedError(f"no saved Freerouting run for {', '.join(missing)}")
    return found


def missing_tools(engine: Path, kicad_cli: Path, freerouting: str) -> list[str]:
    """What the runs need and is not there, checked before any route: Freerouting where this engine looks for
    it (its build folder's tools/, Main.cpp's DefaultRouterLauncher; for a kept engine build/Release/tools/,
    as scripts/loom-measure.sh checks), and kicad-cli with KiCad's _pcbnew.kiface beside it (our pinned build;
    a kicad-cli outside the repo's build folder is taken as installed whole)."""
    missing = []
    program = engine.resolve().parents[2] / "tools" / FREEROUTING_PROGRAM
    if freerouting == "run" and not os.access(program, os.X_OK):
        missing.append(
            f"Freerouting is not at {program} (run scripts/get-freerouting.sh, then link "
            f"build/tools/freerouting-2.5.0-linux-x64 into {program.parents[2]}/)"
        )
    if freerouting != "skip":
        if not kicad_cli.is_file():
            missing.append(
                f"no kicad-cli at {kicad_cli} (needed for Freerouting's DRC: build the targets kicad-cli and "
                "pcbnew_kiface as scripts/drc-crosscheck.sh does, or name one with --kicad-cli)"
            )
        elif (
            kicad_cli.is_relative_to(repo_root() / "build") and not (kicad_cli.parents[1] / KIFACE).is_file()
        ):
            missing.append(
                f"no {kicad_cli.parents[1] / KIFACE} beside kicad-cli (build the target pcbnew_kiface, as "
                "scripts/drc-crosscheck.sh does)"
            )
    return missing


def _read_main(folder: Path, label: str) -> int:
    try:
        path, void = write_sheet(folder, label)
    except ViaSumError as error:
        print(f"loom-vias: stopped, no sheet: {error}", file=sys.stderr)
        return 1
    except ViaSheetError as error:
        print(f"loom-vias: {error}", file=sys.stderr)
        return 2
    print(path.read_text(), end="")
    if void:
        print(f"VOID: {'; '.join(void)}", file=sys.stderr)
        return 1
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="loom-vias", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    halves = parser.add_subparsers(dest="half", required=True)
    making = halves.add_parser("make", help="route the placements (the heavy half), then read")
    making.add_argument("--label", required=True, help="the run folder: build/loom-vias/<label>/")
    making.add_argument(
        "--boards", default=DEFAULT_BOARDS, help=f"comma-separated (default {DEFAULT_BOARDS})"
    )
    making.add_argument(
        "--placements",
        default=None,
        help=f"control and seed numbers (default {DEFAULT_PLACEMENTS}; on a board flagged seeds_held_out: "
        "control)",
    )
    making.add_argument("--jobs", type=int, default=4, help="runs at the same time (default 4)")
    making.add_argument("--engine", default=None, help="the perfboard-engine (default: the usual build)")
    fr = making.add_mutually_exclusive_group()
    fr.add_argument("--no-freerouting", action="store_true", help="Loom only (Freerouting later, with --add)")
    fr.add_argument("--freerouting-from", metavar="DIR", help="saved runs: DIR/<board>-<placement>.out")
    making.add_argument(
        "--freerouting-file",
        action="append",
        metavar="BOARD-PLACEMENT=PATH",
        help="a saved run for one placement, e.g. one-air-max-control=build/.../oam0.out (repeatable)",
    )
    making.add_argument("--kicad-cli", default=None, help=f"kicad-cli for the DRC (default {KICAD_CLI})")
    making.add_argument(
        "--expect-sheet", metavar="LABEL", help="a count sheet whose track list hashes to expect"
    )
    making.add_argument("--add", action="store_true", help="add the runs an existing folder lacks")
    reading = halves.add_parser("read", help="write the sheet from a run folder (no engine)")
    where = reading.add_mutually_exclusive_group(required=True)
    where.add_argument("--label", help="build/loom-vias/<label>/")
    where.add_argument("--folder", help="any run folder")
    args = parser.parse_args(argv)
    if args.half == "make":
        return _make_main(parser, args)
    folder = Path(args.folder).resolve() if args.folder else OUT_DIR / _label(parser, args.label)
    return _read_main(folder, folder.name)


if __name__ == "__main__":
    sys.exit(main())
