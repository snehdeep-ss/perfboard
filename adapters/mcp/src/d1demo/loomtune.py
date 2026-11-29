"""The one tuning round (M7b-T14): Loom's five prices, 16 settings, each once on the six tuning placements,
counts only. The frame is "The tuning round (T14), its rule's frame" and the grid is "The tuning grid for
T14" in docs/plan/milestones/M7b-loom-stage1.md; how this program counts is "T14 rule". The pick is the
frame's words and nothing else.

    scripts/loom-tune.sh --label <name> --engine <kept label> [--jobs N] [--settings 1,2,...]

- The grid is read from the plan file's table, so it can't drift from the committed one. Setting 1 must be
  the round's starting values (START); if it is not, the program refuses.
- The six placements are fixed: multichannel's and One-Air-Max's seeds 1 to 3 (the tuning set). Nothing
  else can be named: the engineers' placements and the held-out boards are never part of a tuning round.
- A run is `perfboard-engine run <board> <requests> --loom-via-prices <plan>,<search mm>
  --loom-pass-prices <pass mm>,<take-out mm>,<memory mm>` in a fresh process, the same requests as
  loom-ab's (the route job names no fallback: the engine's default, off, holds). It reads the connections
  left and the vias. Counts only: a time is never shown or kept for a result.
- Counts do not depend on the machine's load (the count-run rule, point 2), so several runs go at once
  (`--jobs`, default 3). No time is written to runs.jsonl.
- Freerouting's saved rows stand beside (countsheet.freerouting_rows), each checked to be the same
  placement (the same HPWL). If one can't stand, the pick is not made: the table says why.
- A round is void, and makes no pick, if a run may have hit a clock limit, a run had Loom's fallback on, or
  two settings were given different placements: its counts could not be trusted.
- The pick (`pick`): a setting that leaves a connection on a multichannel seed is out; so is a setting with a
  run that failed. Of the rest, the most lines of exit checks 1 and 2 passed on the six, then the fewest left
  summed, then the lowest sum of Loom's vias, then the fewest prices changed from setting 1, then the
  lowest setting number. The first three keys are the frame's own, the last two only break a tie.
  Check 1's line passes only with 0 left (see `lines_passed`).

Output: build/loom-tune/<label>/: runs.jsonl (one line per run), made.json, table.md (the table and the
pick), requests/ and raw/ (every run's engine output).
Exit codes: 0 done and no run failed (a whole-grid round has made its pick; a part of the grid makes none),
1 a run failed, or a whole-grid round could not make a pick, 2 refused, 130 stopped.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import threading
from collections.abc import Sequence
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from d1demo.boards import BAR_BOARDS
from d1demo.countsheet import (
    Placement,
    RefusedError,
    freerouting_rows,
    parse_placements,
    plan,
    saved_row_problem,
)
from d1demo.demo import now_utc, provenance
from d1demo.loomab import _sha256, engine_path, read_output, request_lines
from perfboard_mcp.engine import repo_root

OUT_DIR = repo_root() / "build" / "loom-tune"
# The grid's home: one of the project's own plans, which stay private. The public tree does not hold it, so
# there the program stops with a plain message (B952).
PLAN_FILE = repo_root() / "docs" / "plan" / "milestones" / "M7b-loom-stage1.md"
GRID_HEADING = "### The tuning grid for T14"
TUNING_BOARDS = ("multichannel", "one-air-max")
TUNING_SEEDS = "1,2,3"
DEFAULT_JOBS = 3
# The round's starting values: the code's own prices before M7b-T14's pick (kernel::LoomPrices): the plan's
# via, the search's via (mm), the pass, take-out and memory prices (mm). The grid's setting 1 must be these.
# (A test checks that the code now holds the pick's prices, setting 11.)
START = (900, 8, 5, 5, 5)
PRICE_NAMES = ("plan via", "search via (mm)", "pass (mm)", "take-out (mm)", "memory (mm)")
_LABEL = re.compile(r"[A-Za-z0-9_-][A-Za-z0-9._-]*")
_ROW = re.compile(r"^\|\s*(\d+)\s*\|(.*)\|\s*$")


@dataclass(frozen=True)
class Setting:
    """One row of the grid: its number and the five prices."""

    number: int
    prices: tuple[int, int, int, int, int]

    def flags(self) -> list[str]:
        """The engine's switches for this setting."""
        plan_via, search_mm, pass_mm, take_out_mm, memory_mm = self.prices
        return [
            "--loom-via-prices",
            f"{plan_via},{search_mm}",
            "--loom-pass-prices",
            f"{pass_mm},{take_out_mm},{memory_mm}",
        ]

    def changed(self) -> int:
        """How many of the five prices differ from the starting values."""
        return sum(1 for mine, start in zip(self.prices, START, strict=True) if mine != start)

    def words(self) -> str:
        return ", ".join(f"{name} {value}" for name, value in zip(PRICE_NAMES, self.prices, strict=True))


# --- the grid ---


def parse_grid(text: str) -> list[Setting]:
    """The settings of the plan's tuning grid table (the rows after GRID_HEADING, up to the next heading), in
    its order. RefusedError if the heading or the table is missing, a number repeats or is out of order, a row
    does not have five whole prices, or setting 1 is not START."""
    if GRID_HEADING not in text:
        raise RefusedError(f"the plan has no section `{GRID_HEADING}`")
    section = text.split(GRID_HEADING, 1)[1].split("\n### ", 1)[0]
    settings: list[Setting] = []
    for line in section.splitlines():
        found = _ROW.match(line)
        if not found:
            continue
        cells = [cell.strip() for cell in found.group(2).split("|")]
        if len(cells) != 5 or not all(cell.isascii() and cell.isdigit() for cell in cells):
            raise RefusedError(f"grid row {found.group(1)}: five whole prices are needed, got {cells}")
        number = int(found.group(1))
        if number != len(settings) + 1:
            raise RefusedError(f"grid row {number}: rows must be numbered 1, 2, 3, ... in order")
        prices = tuple(int(cell) for cell in cells)
        settings.append(Setting(number, prices))  # type: ignore[arg-type]
    if not settings:
        raise RefusedError("the plan's tuning grid table has no rows")
    if settings[0].prices != START:
        raise RefusedError(f"grid setting 1 is {settings[0].prices}, not the starting values {START}")
    return settings


def choose_settings(grid: list[Setting], text: str | None) -> list[Setting]:
    """The settings to run: all of the grid, or the numbers in `text` ("1,2,5"). RefusedError for a number
    the grid does not have. (A part of the grid is for trying the script out: it makes no pick.)"""
    if text is None:
        return grid
    try:
        wanted = [int(word) for word in text.split(",")]
    except ValueError as error:
        raise RefusedError(f"--settings is numbers, like 1,2,5 (got `{text}`)") from error
    have = {setting.number: setting for setting in grid}
    missing = [n for n in wanted if n not in have]
    if missing or len(set(wanted)) != len(wanted) or not wanted:
        raise RefusedError(f"--settings: each number once, from 1 to {len(grid)} (got `{text}`)")
    return [have[n] for n in wanted]


# --- the pick ---


@dataclass(frozen=True)
class Reference:
    """Freerouting's saved row for one placement: connections left and vias."""

    left: int
    vias: int


def lines_passed(
    runs: Sequence[dict[str, Any]], references: dict[tuple[str, str], Reference]
) -> tuple[int, int]:
    """The lines of exit checks 1 and 2 a setting's runs pass, and how many there are (two for each run).
    Check 1: nothing left (0). Exit check 1 asks for 0 on multichannel, and on One-Air-Max for nothing but
    islands of a pour; a count can't tell an island, so the strict reading stands: 0, which is also at most
    Freerouting's. Check 2: vias are at most Freerouting's."""
    passed = 0
    for run in runs:
        reference = references[(run["board"], run["placement"])]
        passed += int(run["left"] == 0)
        passed += int(run["vias"] <= reference.vias)
    return passed, 2 * len(runs)


def out_reason(runs: Sequence[dict[str, Any]]) -> str | None:
    """Why a setting is out, or None if it is not: a run that failed, or a connection left on a multichannel
    placement (the frame's first rule)."""
    for run in runs:
        if "failed" in run:
            return f"{run['board']} {run['placement']} failed ({run['failed']})"
    for run in runs:
        if run["board"] == "multichannel" and run["left"] > 0:
            return f"{run['left']} left on multichannel {run['placement']}"
    return None


def setting_key(
    setting: Setting, runs: Sequence[dict[str, Any]], references: dict[tuple[str, str], Reference]
) -> tuple[int, int, int, int, int]:
    """The pick's order for a setting that is not out: smaller is better. Lines passed (more is better, so
    negated), left summed, vias summed, prices changed from setting 1, the setting's number."""
    passed, _ = lines_passed(runs, references)
    return (
        -passed,
        sum(run["left"] for run in runs),
        sum(run["vias"] for run in runs),
        setting.changed(),
        setting.number,
    )


def pick(
    settings: Sequence[Setting],
    runs_by_setting: dict[int, list[dict[str, Any]]],
    references: dict[tuple[str, str], Reference],
) -> Setting | None:
    """The frame's pick, or None if every setting is out."""
    standing = [s for s in settings if out_reason(runs_by_setting[s.number]) is None]
    if not standing:
        return None
    return min(standing, key=lambda s: setting_key(s, runs_by_setting[s.number], references))


# --- Freerouting's rows ---


def reference_for(
    board: str, placement: Placement, run: dict[str, Any]
) -> tuple[Reference | None, str | None]:
    """Freerouting's saved row for `placement` on `board`, if it can stand beside `run`; else None and why."""
    saved = freerouting_rows(board).rows.get(placement.name)
    if saved is None:
        return None, "no saved Freerouting row"
    facts = None
    if run.get("placement_hpwl_nm") is not None:
        facts = {"hpwl_after_mm": run["placement_hpwl_nm"] / 1_000_000.0}
    problem = saved_row_problem(placement, saved, {"placement_facts": facts} if facts else {})
    if problem is not None:
        return None, problem
    if facts is None and placement.seed is not None:
        return None, "this run has no placement HPWL to match the saved row with"
    counts = (saved.get("unrouted"), saved.get("vias"))
    if not all(isinstance(count, int) and not isinstance(count, bool) for count in counts):
        return None, "the saved row has no counts"
    return Reference(int(saved["unrouted"]), int(saved["vias"])), None


# --- the verdict ---


@dataclass(frozen=True)
class Verdict:
    """What the round decides: Freerouting's rows (and why one can't stand), the pick, why there is none."""

    references: dict[tuple[str, str], Reference]
    reference_problems: list[str]
    picked: Setting | None
    no_pick_reason: str | None


def references_for(
    planned: list[tuple[str, Placement]], runs_by_setting: dict[int, list[dict[str, Any]]]
) -> tuple[dict[tuple[str, str], Reference], list[str]]:
    """Freerouting's row for each placement, matched against the first run of it (of any setting) that did
    not fail, and the reasons for the rows that can't stand."""
    references: dict[tuple[str, str], Reference] = {}
    reasons: list[str] = []
    for key, placement in planned:
        run = next(
            (
                r
                for runs in runs_by_setting.values()
                for r in runs
                if (r["board"], r["placement"]) == (key, placement.name) and "failed" not in r
            ),
            {},
        )
        ref, why = reference_for(key, placement, run)
        if ref is None:
            reasons.append(f"{key} {placement.name}: Freerouting's row can't stand ({why})")
        else:
            references[(key, placement.name)] = ref
    return references, reasons


def decide(
    planned: list[tuple[str, Placement]],
    settings: Sequence[Setting],
    runs_by_setting: dict[int, list[dict[str, Any]]],
    whole_grid: bool,
) -> Verdict:
    """The pick, or the reason there is none. Only a whole-grid round with every run in, every Freerouting row
    standing and no void reason makes a pick."""
    references, reference_problems = references_for(planned, runs_by_setting)
    picked: Setting | None = None
    reason: str | None
    if not whole_grid:
        reason = "only a part of the grid was run"
    elif any(len(runs_by_setting[s.number]) != len(planned) for s in settings):
        reason = "a run is missing"
    elif reference_problems:
        reason = "Freerouting's rows could not all stand (see the Check line)"
    elif void := void_reasons(runs_by_setting):
        reason = "the round is void: " + "; ".join(void)
    else:
        picked = pick(settings, runs_by_setting, references)
        reason = "every setting is out" if picked is None else None
    return Verdict(references, reference_problems, picked, reason)


# --- the table ---


def fmt_cell(run: dict[str, Any]) -> str:
    return "FAILED" if "failed" in run else f"{run['left']} / {run['vias']}"


def table(
    planned: list[tuple[str, Placement]],
    settings: Sequence[Setting],
    runs_by_setting: dict[int, list[dict[str, Any]]],
    references: dict[tuple[str, str], Reference],
    picked: Setting | None,
) -> str:
    """The Markdown table: a row per setting, its prices, left / vias on each placement, the lines passed,
    the sums and whether it is out; the picked setting in bold."""
    head = ["#", *PRICE_NAMES]
    head += [f"{board} {placement.name}" for board, placement in planned]
    head += ["Lines passed", "Left (sum)", "Vias (sum)", "Out?"]
    rows = ["| " + " | ".join(head) + " |", "|" + "|".join("---" for _ in head) + "|"]
    freerouting = [
        "Freerouting",
        *["" for _ in PRICE_NAMES],
        *[
            (f"{ref.left} / {ref.vias}" if (ref := references.get((board, placement.name))) else "—")
            for board, placement in planned
        ],
        "",
        "",
        str(sum(r.vias for r in references.values())) if len(references) == len(planned) else "—",
        "",
    ]
    rows.append("| " + " | ".join(freerouting) + " |")
    for setting in settings:
        runs = runs_by_setting[setting.number]
        by_place = {(r["board"], r["placement"]): r for r in runs}
        cells = [str(setting.number), *[str(price) for price in setting.prices]]
        cells += [fmt_cell(by_place[(b, p.name)]) if (b, p.name) in by_place else "—" for b, p in planned]
        good = len(runs) == len(planned) and all("failed" not in r for r in runs)
        if good and len(references) == len(planned):
            passed, total = lines_passed(runs, references)
            lines = f"{passed} of {total}"
        else:
            lines = "—"
        total_left = str(sum(r["left"] for r in runs)) if good else "—"
        total_vias = str(sum(r["vias"] for r in runs)) if good else "—"
        reason = out_reason(runs) if runs else None
        cells += [lines, total_left, total_vias, reason or "no"]
        if picked is not None and setting.number == picked.number:
            cells = [f"**{cell}**" for cell in cells]
        rows.append("| " + " | ".join(cells) + " |")
    return "\n".join(rows) + "\n"


def void_reasons(runs_by_setting: dict[int, list[dict[str, Any]]]) -> list[str]:
    """What makes the round void, so that no pick is made: a run whose fallback was on, a run that may have
    hit a clock limit (the counts then may not be the engine's own), placements given other HPWLs by two
    runs. A failed run is not one of these: it only puts its setting out."""
    found: list[str] = []
    hpwl: dict[tuple[str, str], set[int]] = {}
    for number, runs in runs_by_setting.items():
        for run in runs:
            if "failed" in run:
                continue
            if run["loom_fallback"]:
                found.append(f"setting {number} {run['board']} {run['placement']}: the fallback was on")
            if run["may_have_hit_time_limit"]:
                found.append(
                    f"setting {number} {run['board']} {run['placement']}: a clock limit may have fired"
                )
            if run["placement_hpwl_nm"] is not None:
                hpwl.setdefault((run["board"], run["placement"]), set()).add(run["placement_hpwl_nm"])
    for (board, placement), values in hpwl.items():
        if len(values) > 1:
            found.append(f"{board} {placement}: the settings were not given the same placement")
    return found


def problems(runs_by_setting: dict[int, list[dict[str, Any]]], reference_problems: list[str]) -> list[str]:
    """Everything to look at, for the table's Check line: the saved rows that can't stand, the runs that
    failed, and what makes the round void."""
    found = list(reference_problems)
    for number, runs in runs_by_setting.items():
        found += [
            f"setting {number} {run['board']} {run['placement']}: {run['failed']}"
            for run in runs
            if "failed" in run
        ]
    return found + void_reasons(runs_by_setting)


def table_md(
    label: str,
    made: dict[str, Any],
    planned: list[tuple[str, Placement]],
    settings: Sequence[Setting],
    runs_by_setting: dict[int, list[dict[str, Any]]],
    verdict: Verdict,
) -> str:
    """The whole table.md: what it is, the Check line, the table and the pick or why there is none."""
    lines = [
        f"# Loom tuning round: {label}",
        "",
        f"Made {made['started_utc']}, commit `{made['engine_commit']}`, engine `{made['engine']}` "
        f"(sha256 `{made['engine_sha256'][:16]}`). {len(settings)} setting(s) on {len(planned)} placements, "
        "each once; counts only (no time is kept as a result). A cell is connections left / vias.",
        "",
    ]
    if found := problems(runs_by_setting, verdict.reference_problems):
        lines += ["**Check:** " + "; ".join(found) + ".", ""]
    lines.append(table(planned, settings, runs_by_setting, verdict.references, verdict.picked))
    if verdict.picked is None:
        lines.append(f"**No pick:** {verdict.no_pick_reason}.")
    else:
        lines.append(
            f"**Pick: setting {verdict.picked.number}** ({verdict.picked.words()}), by the frame's order: "
            "lines passed, left, vias, prices changed, number."
        )
    return "\n".join(lines) + "\n"


# --- the run ---


class Children:
    """The engine processes running now, so a stop can end them."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._alive: list[subprocess.Popen[bytes]] = []
        self.is_stopped = False

    def start(self, command: list[str], out: Any, err: Any) -> subprocess.Popen[bytes] | None:
        """Starts `command`; None if a stop was asked for already."""
        with self._lock:
            if self.is_stopped:
                return None
            process = subprocess.Popen(command, stdout=out, stderr=err, cwd=repo_root())
            self._alive.append(process)
            return process

    def stop(self) -> None:
        """Ends every engine now and starts no other."""
        with self._lock:
            self.is_stopped = True
            alive = list(self._alive)
        for process in alive:
            process.terminate()
        for process in alive:
            process.wait()


def _run_one(
    children: Children, binary: Path, board_file: Path, requests: Path, raw: Path, setting: Setting
) -> dict[str, Any]:
    """One run in a fresh engine process; the engine's output is kept in `raw` (and `raw`.err). A time is
    dropped from the record: the round keeps counts only."""
    command = [str(binary), "run", str(board_file), str(requests), *setting.flags()]
    with raw.open("w") as out, raw.with_suffix(".err").open("w") as err:
        process = children.start(command, out, err)
        if process is None:
            return {"failed": "stopped before it started"}
        code = process.wait()
    record = read_output(raw.read_text())
    record.pop("step_s", None)
    if children.is_stopped:
        record["failed"] = "stopped by the user"
    elif code != 0 and "failed" not in record:
        record["failed"] = f"the engine exited with {code}"
    elif "failed" not in record and not all(isinstance(record.get(k), int) for k in ("left", "vias")):
        record["failed"] = "the route line has no counts of what is left and the vias"
    if code != 0:
        record["engine_exit_code"] = code
    return record


def _write_requests(
    folder: Path, planned: list[tuple[str, Placement]]
) -> dict[tuple[str, str], tuple[Path, Path]]:
    """The request file of each placement, in folder/requests/, with the board file to open."""
    (folder / "requests").mkdir(parents=True, exist_ok=True)
    (folder / "raw").mkdir(exist_ok=True)
    requests: dict[tuple[str, str], tuple[Path, Path]] = {}
    for key, placement in planned:
        board_file, lines = request_lines(BAR_BOARDS[key], placement)
        path = folder / "requests" / f"{key}-{placement.name.replace(' ', '')}.jsonl"
        path.write_text("".join(json.dumps(line) + "\n" for line in lines))
        requests[(key, placement.name)] = (board_file, path)
    return requests


def _run_all(
    folder: Path, binary: Path, work: list[tuple[Setting, str, Placement, Path, Path]], jobs: int
) -> dict[int, list[dict[str, Any]]] | None:
    """Runs every item, `jobs` at a time, writing each record to runs.jsonl as it is done. The records by
    setting number, in the order the runs finished; None if the user stopped the round (the engines running
    are ended, no other starts)."""
    runs_by_setting: dict[int, list[dict[str, Any]]] = {item[0].number: [] for item in work}
    children = Children()
    lock = threading.Lock()
    done = 0

    def one(item: tuple[Setting, str, Placement, Path, Path]) -> None:
        nonlocal done
        setting, key, placement, board_file, path = item
        raw = folder / "raw" / f"s{setting.number}-{key}-{placement.name.replace(' ', '')}.out"
        record = {
            "setting": setting.number,
            "prices": list(setting.prices),
            "board": key,
            "placement": placement.name,
            **_run_one(children, binary, board_file, path, raw, setting),
        }
        with lock:
            runs_by_setting[setting.number].append(record)
            with (folder / "runs.jsonl").open("a") as out:
                out.write(json.dumps(record) + "\n")
            done += 1
            said = (
                f"FAILED ({record['failed']})"
                if "failed" in record
                else f"left {record['left']}, vias {record['vias']}, track list {record['tracks_sha256'][:8]}"
            )
            print(f"[{done}/{len(work)}] setting {setting.number} {key} {placement.name}: {said}", flush=True)

    pool = ThreadPoolExecutor(max_workers=jobs)
    futures = [pool.submit(one, item) for item in work]
    try:
        for future in futures:
            future.result()
    except BaseException as error:
        # A stop by the user, or a worker that crashed: no other run may start, the ones running end.
        pool.shutdown(wait=False, cancel_futures=True)
        children.stop()
        if isinstance(error, KeyboardInterrupt):
            return None
        raise
    pool.shutdown()
    return runs_by_setting


def run_round(label: str, engine: str, settings: Sequence[Setting], whole_grid: bool, jobs: int) -> int:
    """Runs every setting on the six placements and writes the files. The exit code."""
    binary = engine_path(engine)
    folder = OUT_DIR / label
    if (folder / "runs.jsonl").exists():
        print(f"loom-tune: build/loom-tune/{label}/ already has a run; pick another --label", file=sys.stderr)
        return 2
    planned = plan(BAR_BOARDS, list(TUNING_BOARDS), parse_placements(TUNING_SEEDS))
    requests = _write_requests(folder, planned)
    work = [
        (setting, key, placement, *requests[(key, placement.name)])
        for setting in settings
        for key, placement in planned
    ]
    checkout = provenance()
    made: dict[str, Any] = {
        "label": label,
        "started_utc": now_utc(),
        "engine_commit": checkout["engine_commit"],
        "machine": checkout["machine"],
        "engine": engine,
        "engine_sha256": _sha256(binary),
        "settings": [s.number for s in settings],
        "whole_grid": whole_grid,
        "jobs": jobs,
    }
    (folder / "made.json").write_text(json.dumps(made, indent=2) + "\n")
    (folder / "runs.jsonl").write_text("")
    print(
        f"loom-tune {label}: engine {engine}; {len(settings)} setting(s) x {len(planned)} placements = "
        f"{len(work)} runs, {jobs} at a time",
        flush=True,
    )
    runs_by_setting = _run_all(folder, binary, work, jobs)
    if runs_by_setting is None:
        print("loom-tune: stopped; the files hold the runs done so far", file=sys.stderr)
        return 130
    # In the planned order, whatever order the runs finished in.
    order = {(key, p.name): i for i, (key, p) in enumerate(planned)}
    for runs in runs_by_setting.values():
        runs.sort(key=lambda r: order[(r["board"], r["placement"])])
    verdict = decide(planned, settings, runs_by_setting, whole_grid)
    text = table_md(label, made, planned, settings, runs_by_setting, verdict)
    (folder / "table.md").write_text(text)
    print(text, end="")
    failed = any("failed" in r for runs in runs_by_setting.values() for r in runs)
    return 1 if failed or (whole_grid and verdict.picked is None) else 0


def read_plan(plan_file: Path = PLAN_FILE) -> str:
    """The plan's text, where the grid is. RefusedError where the plan is not there (the public tree)."""
    if not plan_file.is_file():
        raise RefusedError(
            f"no {plan_file.name}: the tuning grid is read from the project's own plan, which only the "
            "private repo holds"
        )
    return plan_file.read_text()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="loom-tune", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--label", required=True, help="the output folder: build/loom-tune/<label>/")
    parser.add_argument("--engine", required=True, metavar="KEPT", help="a kept engine's label")
    parser.add_argument(
        "--jobs", type=int, default=DEFAULT_JOBS, help=f"runs at once (default {DEFAULT_JOBS})"
    )
    parser.add_argument(
        "--settings", default=None, help="only these grid numbers, e.g. 1,2 (no pick is made)"
    )
    args = parser.parse_args(argv)
    if not _LABEL.fullmatch(args.label):
        parser.error("--label is letters, digits, - _ and . (not first)")
    if args.jobs < 1:
        parser.error("--jobs is at least 1")
    try:
        grid = parse_grid(read_plan())
        settings = choose_settings(grid, args.settings)
        engine_path(args.engine)
    except RefusedError as error:
        print(f"loom-tune: refused: {error}", file=sys.stderr)
        return 2
    return run_round(args.label, args.engine, settings, len(settings) == len(grid), args.jobs)


if __name__ == "__main__":
    sys.exit(main())
