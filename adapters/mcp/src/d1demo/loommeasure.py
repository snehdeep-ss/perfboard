"""The measured run (M7b-T15): the steps that need Python, and the tables. The order of the whole run is in
scripts/loom-measure.sh; the rule is "The measured run (T15), its rule" in
docs/plan/milestones/M7b-loom-stage1.md. Nothing here gives a verdict: the tables show facts, and the
verdict on exit checks 1 to 8 is the lead's.

    python -m d1demo.loommeasure engine-commit      the engine's own commit, for the script's check
    python -m d1demo.loommeasure gate               wait until the machine has been quiet for 5 minutes
    python -m d1demo.loommeasure quiet <folder>     step 2: multichannel's four placements, 5 quiet runs each
    python -m d1demo.loommeasure bar <folder> [--board B]
                                                    step 3: the 12 placements (or one board's), one route each
    python -m d1demo.loommeasure busy <folder>      step 4: 10 runs per multichannel placement, 2 per other,
                                                    beside 8 busy loops, with the cross-check on
    python -m d1demo.loommeasure tables <folder>    step 5: tables.md from everything the folder holds

- Loom routes the 12 placements of the plan: the engineer's and seeds 1 to 3 of multichannel, One-Air-Max
  and kit-dev-coldfire (the plan had 13: one more board, no longer used since 2026-11, BACKLOG B947). The
  seeds of kit-dev-coldfire are held out until this run: the count sheet and the route bar refuse them, and
  this program is the one place that routes them (the rule's point 7). Its tables show them apart.
- The timed blocks (quiet, bar) run with no cross-check, one run at a time, in a fresh engine each. The busy
  block runs with the cross-check on. The cross-check's time is in a busy run's step: never a time to compare.
- A run that fails is written down as a row (`failed`) and the others go on. Every run is written to
  <folder>/runs.jsonl as it ends, with its block name.
- The engine is the one PERFBOARD_ENGINE names (a kept copy under build/Release/kept/, as the count sheet
  does); scripts/loom-measure.sh makes the copy.
"""

from __future__ import annotations

import argparse
import asyncio
import importlib.util
import json
import os
import re
import statistics
import sys
import tempfile
import time
from collections import Counter
from collections.abc import Callable, Coroutine
from dataclasses import dataclass, field
from pathlib import Path
from types import ModuleType
from typing import Any

from d1demo.bartable import copper, loom_cross_check, loom_drawn, loom_left, loom_left_differs, loom_refused
from d1demo.bartable import vias as vias_cell
from d1demo.boards import BAR_BOARDS, DemoBoard
from d1demo.countsheet import (
    Placement,
    RefusedError,
    SavedRows,
    earlier_sheet,
    freerouting_rows,
    one_run,
    saved_row_problem,
)
from d1demo.demo import EngineCommitError, engine_commit, now_utc, provenance
from d1demo.routebar import BusyLoops, with_dangling_checked
from perfboard_mcp.engine import default_engine_binary, repo_root

ROOT = repo_root()
OUT_DIR = ROOT / "build" / "loom-measure"
TIMING_RULE = ROOT / "scripts" / "timing-rule.py"
# The last count sheet: gate G3's, made with the tuning round's pick. Exit check 6 wants the nine visible
# placements' hashes equal to it.
LAST_SHEET = "loom-2.0-t14"

# The 12 placements, in the order the tables show them: board, then the seeds it has.
BOARD_SEEDS: tuple[tuple[str, tuple[int, ...]], ...] = (
    ("multichannel", (1, 2, 3)),
    ("one-air-max", (1, 2, 3)),
    ("kit-dev-coldfire", (1, 2, 3)),
)
# One run may not take longer than this (a hang would stall a run of hours with the machine idle): Loom's
# slowest placement took about 5 minutes quiet.
RUN_TIMEOUT_S = 90 * 60.0
QUIET_RUNS = 5  # exit check 3: multichannel's median of 5 quiet runs
BUSY_RUNS_MULTICHANNEL = 10  # exit check 6
BUSY_RUNS_OTHER = 2
BUSY_LOOPS = 8
# The rule: the 1-minute load under 1.0 for 5 minutes before the run starts.
QUIET_LOAD = 1.0
QUIET_FOR_S = 300.0
QUIET_GIVE_UP_S = 90 * 60.0
QUIET_EVERY_S = 10.0
# Order of the busy block: the fast boards first, so a long one at the end can't hide a problem in the others.
BUSY_ORDER = ("multichannel", "one-air-max", "kit-dev-coldfire")
# Freerouting's times as the plan's "Where we start" table gives them (M7a's T12 runs, quiet; copied by hand,
# and a test finds each in the plan). Exit check 3 compares Loom's step with them.
PLAN_FREEROUTING_S: dict[tuple[str, str], str] = {
    ("multichannel", "control"): "25.9",
    ("multichannel", "seed 1"): "14.5",
    ("multichannel", "seed 2"): "15.3",
    ("multichannel", "seed 3"): "15.1",
    ("one-air-max", "control"): "289-323",
    ("one-air-max", "seed 1"): "508",
    ("one-air-max", "seed 2"): "286",
    ("one-air-max", "seed 3"): "2,207",
}
BLOCKS = ("quiet", "bar", "busy")

Item = tuple[str, Placement, int]  # board key, placement, repeat


def measured_plan() -> list[tuple[str, Placement]]:
    """The 12 placements: each board's engineer's, then its seeds."""
    found: list[tuple[str, Placement]] = []
    for key, seeds in BOARD_SEEDS:
        found.append((key, Placement()))
        found += [(key, Placement(seed)) for seed in seeds]
    return found


def quiet_items() -> list[Item]:
    """Step 2: multichannel's four placements, QUIET_RUNS rounds (round by round, so a slow hour touches all
    four alike)."""
    return [
        (key, placement, repeat)
        for repeat in range(1, QUIET_RUNS + 1)
        for key, placement in measured_plan()
        if key == "multichannel"
    ]


def bar_items(board: str | None = None) -> list[Item]:
    """Step 3: every placement once (of one board, if named: the script gives each board its own timing
    window)."""
    return [(key, placement, 1) for key, placement in measured_plan() if board in (None, key)]


def busy_items() -> list[Item]:
    """Step 4: BUSY_RUNS_MULTICHANNEL runs of each multichannel placement, BUSY_RUNS_OTHER of the others."""
    plan = measured_plan()
    items: list[Item] = []
    for key in BUSY_ORDER:
        rounds = BUSY_RUNS_MULTICHANNEL if key == "multichannel" else BUSY_RUNS_OTHER
        items += [
            (board, placement, repeat)
            for repeat in range(1, rounds + 1)
            for board, placement in plan
            if board == key
        ]
    return items


def is_held_out_row(key: str, placement: Placement) -> bool:
    """The held-out rows (exit check 7): a seed of a board whose seeds were held out until this run (the
    boards flagged `seeds_held_out`: M7b's held-out boards)."""
    return placement.seed is not None and key in BAR_BOARDS and BAR_BOARDS[key].seeds_held_out


# --- the quiet check (the rule: load under 1.0 for 5 minutes before the run) ---


def _timing_rule() -> ModuleType:
    """scripts/timing-rule.py as a module (its busy-program list is the one this gate uses too)."""
    spec = importlib.util.spec_from_file_location("timing_rule", TIMING_RULE)
    if spec is None or spec.loader is None:
        raise RefusedError(f"cannot load {TIMING_RULE}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def wait_for_quiet(
    read_load: Callable[[], float],
    busy_programs: Callable[[], list[str]],
    sleep: Callable[[float], None] = time.sleep,
    clock: Callable[[], float] = time.monotonic,
    *,
    quiet_s: float = QUIET_FOR_S,
    give_up_s: float = QUIET_GIVE_UP_S,
    every_s: float = QUIET_EVERY_S,
    say: Callable[[str], None] = print,
) -> bool:
    """True when the 1-minute load has been under QUIET_LOAD, and none of the timing rule's busy programs has
    run, at every look (one each `every_s`) for `quiet_s` in a row; False if that has not happened within
    `give_up_s`. One bad look starts the count again."""
    started = clock()
    quiet_since: float | None = None
    last_said = started
    while True:
        now = clock()
        load, busy = read_load(), busy_programs()
        if load < QUIET_LOAD and not busy:
            quiet_since = now if quiet_since is None else quiet_since
            if now - quiet_since >= quiet_s:
                say(f"quiet: the load has been under {QUIET_LOAD} for {now - quiet_since:.0f} s (now {load})")
                return True
        else:
            quiet_since = None
            if now - last_said >= 60:
                why = f"busy: {', '.join(busy)}" if busy else f"load {load}"
                say(f"waiting for a quiet machine ({why})")
                last_said = now
        if now - started >= give_up_s:
            say(f"the machine was not quiet for {quiet_s:.0f} s within {give_up_s / 60:.0f} minutes")
            return False
        sleep(every_s)


def gate(quiet_s: float = QUIET_FOR_S) -> int:
    module = _timing_rule()
    ok = wait_for_quiet(module.load_now, module.busy_programs, quiet_s=quiet_s)
    return 0 if ok else 3


# --- the runs ---


def _failed(item: Item, error: Exception, seconds: float) -> dict[str, Any]:
    key, placement, repeat = item
    return {
        "board": key,
        "placement": placement.name,
        "repeat": repeat,
        "failed": {"code": type(error).__name__, "message": str(error)[:300], "after_s": round(seconds, 1)},
    }


def _append(path: Path, record: dict[str, Any]) -> None:
    with path.open("a") as out:
        out.write(json.dumps(record) + "\n")


def _said(record: dict[str, Any]) -> str:
    where = f"{record['board']} {record['placement']} run {record['repeat']}"
    if "failed" in record:
        return f"{where}: failed ({record['failed']['code']})"
    step = record.get("step_ms", 0.0) / 1000
    return f"{where}: left {record['unrouted']}, vias {record['vias']}, step {step:,.1f} s"


async def _made(block: str, board: DemoBoard, engine_path: Path, extra: dict[str, Any]) -> dict[str, Any]:
    commits = await engine_commit(board)
    checkout = provenance()
    return {
        **checkout,
        **commits,  # the binary's own commits replace the checkout's
        "checkout_head": checkout["engine_commit"],
        "checkout_dirty": checkout["engine_dirty"],
        "engine_path": str(engine_path),
        "block": block,
        "started_utc": now_utc(),
        **extra,
    }


async def run_block(block: str, items: list[Item], folder: Path, *, cross_check: bool, busy: int) -> int:
    """Routes `items` one at a time, beside `busy` busy loops, writing each run as it ends. 0, or 1 if a run
    failed."""
    engine_path = default_engine_binary()
    folder.mkdir(parents=True, exist_ok=True)
    runs_path = folder / "runs.jsonl"
    failed = 0
    with tempfile.TemporaryDirectory(prefix="perfboard-loom-measure-") as scratch:
        boards: dict[str, DemoBoard] = {}
        turned_on: dict[str, list[str]] = {}
        for key in dict.fromkeys(key for key, _, _ in items):
            boards[key], turned_on[key] = with_dangling_checked(BAR_BOARDS[key], Path(scratch) / key)
        made = await _made(
            block,
            boards[items[0][0]],
            engine_path,
            {"cross_check": cross_check, "busy_loops": busy, "boards_with_dangling_turned_on": turned_on},
        )
        (folder / f"made-{block}.json").write_text(json.dumps(made) + "\n")
        with BusyLoops(busy):
            for item in items:
                key, placement, repeat = item
                started = time.monotonic()
                try:
                    record = await asyncio.wait_for(
                        one_run(boards[key], placement, repeat, None, cross_check), RUN_TIMEOUT_S
                    )
                except TimeoutError:
                    record = _failed(item, TimeoutError(f"no end after {RUN_TIMEOUT_S:.0f} s"), RUN_TIMEOUT_S)
                except Exception as error:  # a crash is a row; the other runs of a long block go on
                    record = _failed(item, error, time.monotonic() - started)
                record = {**record, "block": block, "held_out": is_held_out_row(key, placement)}
                _append(runs_path, record)
                failed += "failed" in record
                print(_said(record), flush=True)
        (folder / f"made-{block}.json").write_text(json.dumps({**made, "finished_utc": now_utc()}) + "\n")
    return 1 if failed else 0


# --- reading the folder ---


def read_runs(folder: Path) -> list[dict[str, Any]]:
    path = folder / "runs.jsonl"
    if not path.exists():
        return []
    return [json.loads(line) for line in path.read_text().splitlines() if line.strip()]


def read_json(path: Path) -> dict[str, Any] | None:
    return json.loads(path.read_text()) if path.exists() else None


@dataclass(frozen=True)
class Data:
    """Everything the tables are made from."""

    runs: list[dict[str, Any]]
    made: dict[str, dict[str, Any]] = field(default_factory=dict)  # by block
    timing: dict[str, dict[str, Any]] = field(
        default_factory=dict
    )  # "loom-quiet", "bar-<board>": timing-rule state
    smoke: dict[str, Any] | None = None  # exit, seconds, tail
    saved: dict[str, SavedRows] = field(default_factory=dict)  # Freerouting's saved rows by board
    last: dict[tuple[str, str], dict[str, Any]] = field(default_factory=dict)  # the last count sheet


def load_data(folder: Path) -> Data:
    made = {name: m for name in BLOCKS if (m := read_json(folder / f"made-{name}.json")) is not None}
    timing = {
        path.stem.removeprefix("timing-"): json.loads(path.read_text())
        for path in sorted(folder.glob("timing-*.json"))
    }
    smoke = read_json(folder / "smoke.json")
    if smoke is not None and (folder / "smoke.log").exists():
        smoke = {**smoke, "tail": (folder / "smoke.log").read_text().splitlines()[-14:]}
    keys = [key for key, _ in BOARD_SEEDS]
    try:
        last = earlier_sheet(LAST_SHEET)
    except RefusedError:
        last = {}
    return Data(read_runs(folder), made, timing, smoke, {key: freerouting_rows(key) for key in keys}, last)


# --- the tables ---


@dataclass(frozen=True)
class Rows:
    """The runs of one placement, by block; failed runs apart."""

    quiet: list[dict[str, Any]]
    bar: list[dict[str, Any]]
    busy: list[dict[str, Any]]
    failed: list[dict[str, Any]]

    @property
    def loom(self) -> list[dict[str, Any]]:
        return [*self.quiet, *self.bar, *self.busy]

    @property
    def primary(self) -> dict[str, Any] | None:
        """The run the counts are read from: the bar's, else a quiet one, else a busy one."""
        for runs in (self.bar, self.quiet, self.busy):
            if runs:
                return runs[0]
        return None


def gather(runs: list[dict[str, Any]], key: str, placement: Placement) -> Rows:
    mine = [run for run in runs if run["board"] == key and run["placement"] == placement.name]
    good = [run for run in mine if "failed" not in run]

    def block(name: str) -> list[dict[str, Any]]:
        return sorted((run for run in good if run.get("block") == name), key=lambda run: run["repeat"])

    return Rows(
        block("quiet"),
        block("bar"),
        block("busy"),
        [run for run in mine if "failed" in run],
    )


def _hash(run: dict[str, Any]) -> str:
    return str(run.get("tracks_sha256") or "")


def _of(found: int, expected: int) -> str:
    """ "5 runs", or "4 of 5 runs" when a run failed or is missing."""
    return f"{found} runs" if found == expected else f"{found} of {expected} runs"


def expected_quiet(key: str) -> int:
    """Runs a placement should have in the timed blocks: multichannel's block of QUIET_RUNS and the bar's
    one; the bar's one on the others."""
    return QUIET_RUNS + 1 if key == "multichannel" else 1


def expected_quiet_block(key: str) -> int:
    """Runs a placement should have in step 2's block: QUIET_RUNS on multichannel, none on the others (their
    quiet run is the bar's)."""
    return QUIET_RUNS if key == "multichannel" else 0


def expected_busy(key: str) -> int:
    return BUSY_RUNS_MULTICHANNEL if key == "multichannel" else BUSY_RUNS_OTHER


def _hashes(runs: list[dict[str, Any]], expected: int) -> str:
    """ "5 runs, 1 track list `7e7dd611`" or "4 of 5 runs, 2 track lists: `a` x3, `b` x1"."""
    if not runs:
        return f"— (0 of {expected} runs)"
    counts = Counter(_hash(run)[:8] or "none" for run in runs)
    if len(counts) == 1:
        return f"{_of(len(runs), expected)}, 1 track list `{next(iter(counts))}`"
    said = ", ".join(f"`{name}` x{n}" for name, n in counts.most_common())
    return f"{_of(len(runs), expected)}, {len(counts)} track lists: {said}"


def _step_s(run: dict[str, Any]) -> float:
    return float(run["step_ms"]) / 1000


def _secs(values: list[float]) -> str:
    return " / ".join(f"{value:,.1f}" for value in values) if values else "—"


def _fr_saved(
    data: Data, key: str, placement: Placement, run: dict[str, Any] | None
) -> dict[str, Any] | None:
    """Freerouting's saved row for a placement, if it may stand beside Loom's run; None if not."""
    saved = data.saved.get(key)
    row = saved.rows.get(placement.name) if saved else None
    if row is None or run is None or saved_row_problem(placement, row, run):
        return None
    return row


def _fr_load(row: dict[str, Any]) -> str:
    loads = row.get("loads") or []
    return f"{max(sample[1] for sample in loads):.1f}" if loads else "?"


def _fr_step_s(row: dict[str, Any]) -> float:
    """A saved Freerouting row's whole step: its `step_ms`, or, in a row made before that was saved, its
    router's time."""
    return float(row["step_ms"]) / 1000 if row.get("step_ms") else float(row.get("router_s", 0.0))


def _placement_cells(key: str, placement: Placement) -> str:
    held = "yes" if is_held_out_row(key, placement) else ""
    return f"| {key} | {placement.words} | {held} |"


def _na(rows: Rows) -> str | None:
    """The line's words if the placement has no runs or only failed ones."""
    if rows.primary is not None:
        return None
    return "failed" if rows.failed else "not run"


def _line(key: str, placement: Placement, rows: Rows, width: int, cells: Callable[[], list[str]]) -> str:
    prefix = _placement_cells(key, placement)
    if (said := _na(rows)) is not None:
        return f"{prefix} {said} |" + " |" * (width - 1)
    return f"{prefix} " + " | ".join(cells()) + " |"


def _ratio(mine: float, theirs: float) -> str:
    return f"{mine / theirs:.2f}" if theirs else "—"


def table_left_and_vias(data: Data) -> list[str]:
    """Exit checks 1 and 2."""
    head = [
        "| Board | Placement | Held out | Loom left (KiCad, after the refill) | Loom's own count | "
        "Freerouting left "
        "| Loom vias | Freerouting vias | Loom vias / Freerouting vias |",
        "|---|---|---|---|---|---|---|---|---|",
    ]
    lines = []
    for key, placement in measured_plan():
        rows = gather(data.runs, key, placement)

        def cells(key: str = key, placement: Placement = placement, rows: Rows = rows) -> list[str]:
            run = rows.primary
            assert run is not None
            fr = _fr_saved(data, key, placement, run)
            ratio = _ratio(run["vias"], fr["vias"]) if fr else "—"
            return [
                str(run["unrouted"]),
                loom_left(run),
                str(fr["unrouted"]) if fr else "—",
                vias_cell(run),
                str(fr["vias"]) if fr else "—",
                ratio,
            ]

        lines.append(_line(key, placement, rows, 6, cells))
    return [*head, *lines]


def table_time(data: Data) -> list[str]:
    """Exit check 3."""
    head = [
        "| Board | Placement | Held out | Quiet block: step (s) per run | Median (s) | Bar run (s) "
        "| Freerouting (s): the plan's start table | Freerouting (s): saved row (machine load, peak) "
        "| Loom / Freerouting |",
        "|---|---|---|---|---|---|---|---|---|",
    ]
    lines = []
    for key, placement in measured_plan():
        rows = gather(data.runs, key, placement)

        def cells(key: str = key, placement: Placement = placement, rows: Rows = rows) -> list[str]:
            quiet = [_step_s(run) for run in rows.quiet]
            bar = [_step_s(run) for run in rows.bar]
            median = f"{statistics.median(quiet):,.1f}" if quiet else "—"
            if len(quiet) < expected_quiet_block(key):
                median += f" ({len(quiet)} of {expected_quiet_block(key)} runs)"
            saved = _fr_saved(data, key, placement, rows.primary)
            saved_text = f"{_fr_step_s(saved):,.1f} (load {_fr_load(saved)})" if saved else "—"
            plan = PLAN_FREEROUTING_S.get((key, placement.name), "—")
            # The ratio's two numbers: Loom's median (multichannel) or its one bar run, and the plan's single
            # number.
            loom_s = statistics.median(quiet) if quiet else (bar[0] if bar else None)
            theirs = _plain_number(plan)
            ratio = _ratio(loom_s, theirs) if loom_s is not None and theirs else "—"
            return [
                _secs(quiet),
                median,
                _secs(bar),
                plan,
                saved_text,
                ratio,
            ]

        lines.append(_line(key, placement, rows, 6, cells))
    return [*head, *lines]


def _plain_number(text: str) -> float | None:
    """A single number such as "14.5" or "2,207"; None for a range or a dash."""
    try:
        return float(text.replace(",", ""))
    except ValueError:
        return None


def _cross_check_text(runs: list[dict[str, Any]]) -> str:
    """The cross-check over the runs that had it on (the busy runs): differences of pieces in all of them."""
    checked = [run for run in runs if (run.get("loom") or {}).get("cross_check") is not None]
    if not checked:
        return "not run"
    errors = [run for run in checked if (run["loom"]["cross_check"]).get("error")]
    if errors:
        return f"could not run in {len(errors)} of {len(checked)} runs: {loom_cross_check(errors[0])}"
    differences = sum(int(run["loom"]["cross_check"].get("differences", 0)) for run in checked)
    pieces = max(int(run["loom"]["cross_check"].get("pieces", 0)) for run in checked)
    return f"{differences} differences in {len(checked)} runs of {pieces} pieces"


def _own_count_text(runs: list[dict[str, Any]]) -> str:
    differ = sum(loom_left_differs(run) for run in runs)
    return f"equal in all {len(runs)} runs" if not differ else f"NOT KiCad's in {differ} of {len(runs)} runs"


def _stacked_text(runs: list[dict[str, Any]]) -> str:
    counts = [int(run["stacked_vias"]) for run in runs if "stacked_vias" in run]
    return str(max(counts)) if counts else "n/a"


def table_clean(data: Data) -> list[str]:
    """Exit check 4."""
    head = [
        "| Board | Placement | Held out | Copper findings (bar run) | Findings the same in every run "
        "| Stacked vias (most in any run) | Cross-check (busy runs) | Loom's own count of what is left "
        "| Paths refused by our check (bar run) |",
        "|---|---|---|---|---|---|---|---|---|",
    ]
    lines = []
    for key, placement in measured_plan():
        rows = gather(data.runs, key, placement)

        def cells(rows: Rows = rows) -> list[str]:
            run = rows.primary
            assert run is not None
            findings = {copper(r) for r in rows.loom}
            return [
                copper(run),
                "yes" if len(findings) == 1 else "NO: " + "; ".join(sorted(findings)),
                _stacked_text(rows.loom),
                _cross_check_text(rows.busy),
                _own_count_text(rows.loom),
                loom_refused(run),
            ]

        lines.append(_line(key, placement, rows, 6, cells))
    return [*head, *lines]


def _loom_number(run: dict[str, Any], name: str) -> int:
    return int((run.get("loom") or {}).get(name, 0))


def table_one_engine(data: Data) -> list[str]:
    """Exit check 5."""
    head = [
        "| Board | Placement | Held out | Connections (Loom's plan) | Drawn: first pass + passes + "
        "fallback (tries) "
        "| KiCad's router drew (most in any run) | 1 % of the connections, rounded down |",
        "|---|---|---|---|---|---|---|",
    ]
    lines = []
    for key, placement in measured_plan():
        rows = gather(data.runs, key, placement)

        def cells(rows: Rows = rows) -> list[str]:
            run = rows.primary
            assert run is not None
            planned = _loom_number(run, "planned")
            fallback = max((_loom_number(r, "drawn_fallback") for r in rows.loom), default=0)
            return [str(planned), loom_drawn(run), str(fallback), str(planned // 100)]

        lines.append(_line(key, placement, rows, 4, cells))
    return [*head, *lines]


def _flag_text(runs: list[dict[str, Any]], name: str) -> str:
    """How many of the runs have the route report's flag `name` set."""
    return f"{sum(bool(run.get(name)) for run in runs)} of {len(runs)} runs" if runs else "—"


def table_same_route(data: Data) -> list[str]:
    """Exit check 6 (the smoke part is under its own heading)."""
    head = [
        "| Board | Placement | Held out | Quiet runs (the block, then the bar) | Busy runs "
        "| Last count sheet's hash | All runs equal each other and the last sheet "
        "| `may_have_hit_time_limit` set | `rip_up_cut_short` set |",
        "|---|---|---|---|---|---|---|---|---|",
    ]
    lines = []
    for key, placement in measured_plan():
        rows = gather(data.runs, key, placement)

        def cells(key: str = key, placement: Placement = placement, rows: Rows = rows) -> list[str]:
            earlier = data.last.get((key, placement.name))
            last = _hash(earlier)[:8] if earlier else ""
            every = {_hash(run) for run in rows.loom}
            if not last:
                same = "equal to each other" if len(every) == 1 else "NO: the runs differ"
                last_text = "— (held out: no earlier sheet)" if data.last else "— (THE LAST SHEET IS MISSING)"
            else:
                same = "yes" if earlier is not None and every == {_hash(earlier)} else "NO"
                last_text = f"`{last}`"
            return [
                _hashes([*rows.quiet, *rows.bar], expected_quiet(key)),
                _hashes(rows.busy, expected_busy(key)),
                last_text,
                same,
                _flag_text(rows.loom, "may_have_hit_time_limit"),
                _flag_text(rows.loom, "rip_up_cut_short"),
            ]

        lines.append(_line(key, placement, rows, 6, cells))
    return [*head, *lines]


def table_held_out(data: Data) -> list[str]:
    """Exit check 7: the held-out rows apart."""
    head = [
        "| Board | Placement | Loom left | Loom's own count | Loom vias (stacked) | Step (s) | Copper "
        "findings "
        "| Cross-check (busy runs) | Track lists (all runs) |",
        "|---|---|---|---|---|---|---|---|---|",
    ]
    lines = []
    for key, placement in measured_plan():
        if not is_held_out_row(key, placement):
            continue
        rows = gather(data.runs, key, placement)
        run = rows.primary
        if run is None:
            lines.append(
                f"| {key} | {placement.words} | {'failed' if rows.failed else 'not run'} |" + " |" * 6
            )
            continue
        lines.append(
            f"| {key} | {placement.words} | {run['unrouted']} | {loom_left(run)} | {vias_cell(run)} "
            f"| {_step_s(run):,.1f} | {copper(run)} | {_cross_check_text(rows.busy)} "
            f"| {_hashes(rows.loom, expected_quiet(key) + expected_busy(key))} |"
        )
    return [*head, *lines]


def _failed_lines(data: Data) -> list[str]:
    failed = [run for run in data.runs if "failed" in run]
    return [
        f"- {run['block']} block: {run['board']} {run['placement']} run {run['repeat']} failed "
        f"({run['failed']['code']}: {run['failed']['message']})"
        for run in failed
    ] or ["- none"]


def _block_lines(data: Data) -> list[str]:
    lines = []
    for block in BLOCKS:
        runs = [run for run in data.runs if run.get("block") == block]
        if not runs:
            continue
        peak = max((s[1] for run in runs for s in run.get("loads", [])), default=0.0)
        made = data.made.get(block, {})
        times = f"started {made.get('started_utc', '?')}, finished {made.get('finished_utc', 'not recorded')}"
        extra = f", {made['busy_loops']} busy loops" if made.get("busy_loops") else ""
        checked = ", cross-check on" if made.get("cross_check") else ", no cross-check"
        lines.append(
            f"- {block}: {len(runs)} runs{extra}{checked}; {times}; the load's peak at any sample {peak:.2f}."
        )
    return lines or ["- no runs"]


def _timing_lines(data: Data) -> list[str]:
    """One line per timing-rule window the folder holds (loom-quiet, bar-<board>..., freerouting)."""
    if not data.timing:
        return ["- no timing-rule state in the folder."]
    lines = []
    for name, state in data.timing.items():
        quiet = state["quiet"]
        sticks = state["yardsticks"]
        verdict = (
            "machine: quiet"
            if not quiet.get("disturbed")
            else "machine: DISTURBED: " + "; ".join(quiet.get("why", []))
        )
        lines.append(
            f"- window `{name}` (`scripts/timing-rule.py`): **{verdict}**. Load at the start "
            f"{quiet['load_start']}, at the end {quiet.get('load_end', '?')}; busy programs seen during: "
            f"{', '.join(quiet.get('busy_during', [])) or 'none'}. Yardsticks at the start "
            f"{json.dumps(sticks.get('start'))}, at the end {json.dumps(sticks.get('end'))}."
        )
    return lines


def _smoke_lines(data: Data) -> list[str]:
    if data.smoke is None:
        return ["- smoke: not run."]
    smoke = data.smoke
    state = "passed (exit 0)" if smoke["exit"] == 0 else f"FAILED (exit {smoke['exit']})"
    lines = [
        f"- `scripts/smoke.sh`: **{state}**, {smoke['seconds'] / 60:.1f} minutes. Its last lines:",
        "",
        "```",
    ]
    lines += smoke.get("tail", [])
    lines.append("```")
    if smoke.get("engine_changed"):
        lines += [
            "",
            "- **NOTE: build/Release/bin/perfboard-engine changed while smoke ran** (it built something); "
            "the runs after it used the kept copy made before smoke.",
        ]
    return lines


def _provenance_lines(data: Data) -> list[str]:
    sheet = f"- The last count sheet the hashes are read against: `build/loom-count/{LAST_SHEET}/`" + (
        "." if data.last else " — **NOT FOUND, so no hash could be compared**."
    )
    made = next(iter(data.made.values()), None)
    if made is None:
        return ["- no engine provenance in the folder.", sheet]
    dirty = " (with changes not committed)" if made.get("checkout_dirty") else ""
    return [
        f"- Machine: {made['machine']}.",
        f"- Engine: `{made['engine_path']}`, commit `{made['engine_commit']}` (its journal header), KiCad "
        f"`{made['kicad_commit']}`. Checkout's HEAD when the run was made: `{made['checkout_head']}`{dirty}.",
        sheet,
    ]


def tables_md(data: Data, label: str = "") -> str:
    """tables.md: the tables of the measured run. Facts only; no verdict."""
    title = f"# The measured run (M7b-T15){': ' + label if label else ''}"
    sections: list[tuple[str, list[str]]] = [
        ("Exit checks 1 and 2: connections left, and vias", table_left_and_vias(data)),
        ("Exit check 3: the route step's time", table_time(data)),
        ("Exit check 4: clean", table_clean(data)),
        ("Exit check 5: one engine", table_one_engine(data)),
        ("Exit check 6: the same route every time", table_same_route(data)),
        ("Exit check 7: the held-out rows (kit-dev-coldfire's seeds)", table_held_out(data)),
    ]
    lines = [title, "", NOT_A_VERDICT, ""]
    for heading, table in sections:
        lines += [f"## {heading}", "", *table, "", *NOTES[heading.split(":")[0]], ""]
    lines += ["## Exit check 6 and 8: smoke", "", *_smoke_lines(data), ""]
    lines += ["## The machine", "", *_timing_lines(data), "", *_block_lines(data), ""]
    lines += ["## Runs that failed", "", *_failed_lines(data), ""]
    lines += ["## Provenance", "", *_provenance_lines(data)]
    return "\n".join(lines) + "\n"


NOT_A_VERDICT = (
    "Facts only. No cell says pass or miss: the verdict on exit checks 1 to 8 is the lead's. Freerouting's "
    "counts are its saved rows (T12p's); kit-dev-coldfire has no "
    "Freerouting row (Q16 a)."
)
_HASH_NOTE = "A track list's hash names the route: equal hashes are the same route."
NOTES: dict[str, list[str]] = {
    "Exit checks 1 and 2": [
        "**Left** is KiCad's count after the refill; **Loom's own count** must equal it (check 4). "
        "Freerouting's "
        "cells are its saved row for the same placement (same HPWL for a seed), or — if none can stand here."
    ],
    "Exit check 3": [
        "Times are the whole route step (plan, routing, import, refill) with no cross-check, one run at a "
        "time. "
        "The **quiet block** is multichannel's 5 runs per placement; the **bar run** is every placement's "
        "one run "
        "of step 3 (for the other 8 placements, their quiet run). Whether the block was quiet is under *The "
        "machine*. Freerouting: the plan's start table (M7a's T12, copied by hand); the saved row's own step "
        "with the peak machine load when it was made. The ratio is Loom's median (multichannel) or bar run "
        "over the plan's single number; none for a range or no number."
    ],
    "Exit check 4": [
        "**Copper findings** are bartable.py's types from a full DRC with the zones refilled (errors, and "
        "dangling tracks, dangling vias and co-located holes at any severity); One-Air-Max's own are on "
        "every "
        "sheet. **Cross-check:** pieces of the finished route that KiCad's router's own check refuses, in "
        "the busy "
        "runs (the engine ran with `--loom-cross-check` only there)."
    ],
    "Exit check 5": [
        "The fallback is off by default (Q18 a), so KiCad's router should draw nothing; the 1 % column is "
        "the "
        "limit the check names."
    ],
    "Exit check 6": [
        _HASH_NOTE
        + " The **Quiet runs** cell holds multichannel's 5 block runs and every placement's bar run; the "
        "**Busy "
        "runs** cell the runs beside 8 busy loops (10 per multichannel placement, 2 per other). The last "
        "count "
        "sheet's hash is read for the nine visible placements; the held-out rows have none."
    ],
    "Exit check 7": ["These three rows were never routed by Loom before this run."],
}


# --- the commands ---


def _folder(text: str) -> Path:
    path = Path(text).resolve()
    if path.parent != OUT_DIR.resolve():
        raise RefusedError(f"the folder must be directly under {OUT_DIR}")
    return path


def _run(command: Callable[[], Coroutine[Any, Any, int]]) -> int:
    try:
        return asyncio.run(command())
    except (RefusedError, EngineCommitError) as error:
        print(f"loom-measure: {error}", file=sys.stderr)
        return 2


def _earlier_runs(folder: Path) -> list[Path]:
    """The runs.jsonl of every other run folder: the held-out rows may be routed once (the rule's point 7),
    so a second folder with runs in it is a second measured run, which needs the user's word."""
    return [
        path
        for path in sorted(OUT_DIR.glob("*/runs.jsonl"))
        if path.parent.resolve() != folder.resolve() and path.stat().st_size > 0
    ]


def _check_may_route(folder: Path, parser: argparse.ArgumentParser) -> None:
    """Refuses a step that routes unless scripts/loom-measure.sh made the folder (it writes engine.sha256
    after its own checks) and no other run folder holds runs."""
    if not (folder / "engine.sha256").exists():
        parser.error(f"{folder} has no engine.sha256: only scripts/loom-measure.sh may start a measured run")
    if earlier := _earlier_runs(folder):
        parser.error(
            f"another measured run has runs already ({earlier[0]}): a second one needs the user's word "
            f"(if the user says yes, move that folder out of {OUT_DIR})"
        )
    if not re.search(r"/kept/[^/]+/perfboard-engine$", os.environ.get("PERFBOARD_ENGINE", "")):
        parser.error(
            "PERFBOARD_ENGINE must name a kept copy of the engine (scripts/loom-measure.sh makes it)"
        )


async def _print_engine_commit() -> int:
    """The engine's own commit (its journal header), for the script's check against HEAD."""
    found = await engine_commit(BAR_BOARDS["multichannel"])
    print(found["engine_commit"])
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="loommeasure", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("step", choices=["gate", "engine-commit", "quiet", "bar", "busy", "tables"])
    parser.add_argument("folder", nargs="?", help=f"the run's folder, directly under {OUT_DIR}")
    parser.add_argument(
        "--quiet-s", type=float, default=QUIET_FOR_S, help="gate: seconds of quiet needed (default 300)"
    )
    parser.add_argument("--board", choices=[key for key, _ in BOARD_SEEDS], help="bar: one board only")
    args = parser.parse_args(argv)
    if args.step == "gate":
        return gate(args.quiet_s)
    if args.step == "engine-commit":
        return _run(_print_engine_commit)
    if args.folder is None:
        parser.error("this step needs the run's folder")
    try:
        folder = _folder(args.folder)
    except RefusedError as error:
        parser.error(str(error))
    if args.step == "tables":
        (folder / "tables.md").write_text(tables_md(load_data(folder), folder.name))
        print(folder / "tables.md")
        return 0
    _check_may_route(folder, parser)
    steps = {
        "quiet": ("quiet", quiet_items(), False, 0),
        "bar": ("bar", bar_items(args.board), False, 0),
        "busy": ("busy", busy_items(), True, BUSY_LOOPS),
    }
    block, items, cross_check, busy = steps[args.step]
    return _run(lambda: run_block(block, items, folder, cross_check=cross_check, busy=busy))


if __name__ == "__main__":
    sys.exit(main())
