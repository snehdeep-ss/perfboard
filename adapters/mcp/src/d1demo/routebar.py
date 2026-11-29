"""The route bar (D1c, BACKLOG B196): does perfboard's placement, routed by Freerouting, route more
connections than the engineer's placement routed by the same Freerouting?

    scripts/route-bar.sh <board> [--runs N] [--control-runs N] [--job JSON] [--label NAME] [--no-control]
                         [--jobs N] [--busy N] [--budget-min N] [--router freerouting|loom] [--control-only]
                         [--open-list]

- The control: the engineer's board, its tracks cleared, routed by Freerouting N times (--control-runs M
  makes it M times instead, for a board whose route takes hours); the board as shipped is checked once too
  (its copper errors are the bar's limit).
- Ours: the demo's placement job with job seeds 1 to N (D1c Q1 a: N placements from the same job, each routed
  once), keeping 1 mm between parts since D1c-T5 (boards.GAP_NM); --job puts fields into that job (the proto's
  JSON names, for example '{"score":{"weights":{"decap_distance":0.5}}}', or '{"gap_nm":0}' for D1's job
  with no gap).
- The bar (D1c decision 7): ours' median routes at least 1 more connection than the control's median (its
  median unrouted count is at least 1 lower), and no run of ours has more errors of a copper type than the
  board as shipped (dangling tracks and vias counted at any severity since M7-T12p: bartable.py). It is judged
  only when all N runs of ours are there and the control's runs give one session.

Every run has its own fresh engine. Our Freerouting build counts work instead of reading the clock (D1c-T2c,
patch FR-2), so a board gives the same route on a busy machine too (B195): --jobs N runs N at a time, and
--busy N keeps N busy threads beside the runs, to show that the routes don't move. Freerouting gets up to 2
hours a route (B206; --budget-min N sets another stop, 1 to 1440 minutes, for the control's runs and ours);
a run that fails (a route that runs out of time) is written down, and the others go on.
Two sessions among the control's runs would mean Freerouting gave two routes for one board. The machine's load
is written down every 30 s and at each run's end, and shown, not judged: Freerouting's and the search's times
compare only between runs made one at a time on a quiet machine. Output, in build/route-bar/<board>/: control/
(runs.jsonl, shipped.json, made.json) and <label>/ (runs.jsonl, table.md; the label is "ours" unless named).
--no-control keeps the control of an earlier run, and the table says when and from which commit it came.

--router loom (M7-T6) routes every run, the control's too, with Loom, our own router, from the cleared
board: its control is in control-loom/, our runs in loom/ unless --label names a folder, and the table shows
Loom's whole route step with its stages (copy, drawing, import with the refill) and its track list's hash.
Freerouting's rows stay as they are (M7's "How we measure").

--control-only (M7b-T4) routes the engineer's placement only, no job seeds, and touches no file of seeds. A
board whose seeds are held out from Loom until M7b's measured run (kit-dev-coldfire;
boards.DemoBoard.seeds_held_out) takes --router loom only with it. --router loom is
refused too when --runs would reach a held-out row (boards.HELD_OUT_SEEDS: One-Air-Max's seeds 4 and 5, M7c's
Q32 a); Freerouting may route them (their rows are wanted).

--open-list (Q45) puts the engine's list of the connections the route left open into every routed row, under
`open_connections`: the unrouted view as the engine gives it (docs/design/ai-views.md), asked after the DRC.
Its `more` key shows a cut list (the cap is cycle.OPEN_LIST_ITEMS). The table does not change; made.json says
`"open_list": true`, and has no such key without the option.

The engine is the one scripts/build.sh makes, or the one PERFBOARD_ENGINE names (a kept copy under
build/Release/kept/<label>/, for a long run). The table and made.json give its path and its own commit (from
its journal header), which can differ from the checkout's HEAD.
The verdict and the table are in bartable.py.
"""

from __future__ import annotations

import argparse
import asyncio
import contextlib
import dataclasses
import functools
import json
import re
import shutil
import subprocess
import sys
import tempfile
import time
from collections.abc import Awaitable, Callable
from pathlib import Path
from typing import Any

from google.protobuf import json_format

from d1demo.bartable import ANY_SEVERITY_TYPES, run_name, share, table
from d1demo.boards import BAR_BOARDS, DemoBoard, held_out_message, is_held_out_seed
from d1demo.cycle import MAX_ROUTE_BUDGET_MS, ROUTE_BUDGET_MS, placement_job, run_cycle
from d1demo.demo import (
    EngineCommitError,
    FreshEngine,
    engine_commit,
    load_1m,
    now_utc,
    provenance,
    reference_row,
    route_row,
)
from perfboard_mcp.answers import ROUTER_NAMES
from perfboard_mcp.engine import EngineError, default_engine_binary, repo_root

OUT_DIR = repo_root() / "build" / "route-bar"
# How often the load is written down while a run goes on.
LOAD_EVERY_S = 30.0
_LABEL = re.compile(r"[A-Za-z0-9_-]+")


class LoadLog:
    """The machine's 1-minute load every LOAD_EVERY_S seconds while a run goes on, and once at its end:
    [seconds from the start, load] pairs."""

    def __init__(self, read_load: Callable[[], float] = load_1m) -> None:
        self._read = read_load
        self.samples: list[list[float]] = []
        self._start = 0.0
        self._task: asyncio.Task[None] | None = None

    async def __aenter__(self) -> LoadLog:
        self._start = time.monotonic()
        self.samples.append([0.0, self._read()])
        self._task = asyncio.create_task(self._sample())
        return self

    async def _sample(self) -> None:
        while True:
            await asyncio.sleep(LOAD_EVERY_S)
            self.samples.append([round(time.monotonic() - self._start, 1), self._read()])

    async def __aexit__(self, *_: object) -> None:
        if self._task is not None:
            self._task.cancel()
            with contextlib.suppress(asyncio.CancelledError):
                await self._task
        self.samples.append([round(time.monotonic() - self._start, 1), self._read()])


class BusyLoops:
    """`count` busy threads (one Python process each, killed with this program) while a block runs."""

    def __init__(self, count: int) -> None:
        self._count = count
        self._processes: list[subprocess.Popen[bytes]] = []

    def __enter__(self) -> BusyLoops:
        command = ["setpriv", "--pdeathsig", "KILL", sys.executable, "-c", "while True: pass"]
        self._processes = [subprocess.Popen(command) for _ in range(self._count)]
        return self

    def __exit__(self, *_: object) -> None:
        for process in self._processes:
            process.kill()
            process.wait()


async def in_parallel(
    runs: list[Callable[[], Awaitable[dict[str, Any]]]], jobs: int, done: Callable[[dict[str, Any]], None]
) -> None:
    """Runs `runs`, at most `jobs` at a time, and hands each result to `done` as it ends. If one raises, the
    others are stopped (a run the engine fails is not raised: `logged` writes it down)."""
    gate = asyncio.Semaphore(jobs)

    async def one(run: Callable[[], Awaitable[dict[str, Any]]]) -> None:
        async with gate:
            result = await run()
        done(result)

    async with asyncio.TaskGroup() as group:
        for run in runs:
            group.create_task(one(run))


async def logged(record: dict[str, Any], work: Callable[[], Awaitable[dict[str, Any]]]) -> dict[str, Any]:
    """`record` with what `work` gave, or how the engine failed it (`failed`: code, message, seconds), and its
    start and the load during it."""
    started, start = now_utc(), time.monotonic()
    async with LoadLog() as log:
        try:
            record = {**record, **await work()}
        except EngineError as error:
            after = round(time.monotonic() - start, 1)
            record = {**record, "failed": {"code": error.code, "message": error.message, "after_s": after}}
    return {**record, "started_utc": started, "loads": log.samples}


async def control_run(
    board: DemoBoard,
    run: int,
    router: str = "freerouting",
    route_budget_ms: int = ROUTE_BUDGET_MS,
    open_list: bool = False,
) -> dict[str, Any]:
    """The engineer's placement, routed once by `router` (run `run` of the control) in a fresh engine, with
    a stop after `route_budget_ms`. `open_list`: the row also holds the connections the route left open."""

    async def route() -> dict[str, Any]:
        async with FreshEngine(board.start.parent) as engine:
            return await reference_row(
                engine,
                board,
                control=True,
                router=router,
                route_budget_ms=route_budget_ms,
                open_list=open_list,
            )

    return await logged({"kind": "control", "run": run}, route)


async def our_run(
    board: DemoBoard,
    seed: int,
    job_fields: dict[str, Any],
    router: str = "freerouting",
    route_budget_ms: int = ROUTE_BUDGET_MS,
    open_list: bool = False,
) -> dict[str, Any]:
    """The demo's placement job with job seed `seed` (and `job_fields`), placed and routed once by `router`
    in a fresh engine, with a stop after `route_budget_ms`. `open_list`: the row also holds the connections
    the route left open."""

    async def place_and_route() -> dict[str, Any]:
        async with FreshEngine(board.start.parent) as engine:
            fields = {**job_fields, "seed": seed}
            cycle = await run_cycle(
                engine,
                board,
                for_page=False,
                job_fields=fields,
                router=router,
                route_budget_ms=route_budget_ms,
                open_list=open_list,
            )
        row = route_row(f"ours, seed {seed}", cycle.board, cycle.drc, cycle.route)
        if cycle.open_connections is not None:
            row["open_connections"] = cycle.open_connections
        return {**row, "placement": cycle.placement}

    return await logged({"kind": "ours", "seed": seed, "job_fields": job_fields}, place_and_route)


def _severities(settings: dict[str, Any]) -> dict[str, str]:
    """A project's DRC severities by type; empty if it sets none (KiCad's defaults then apply: both dangling
    types and co-located holes are warnings)."""
    found: dict[str, str] = settings.get("board", {}).get("design_settings", {}).get("rule_severities", {})
    return found


def _projects(board: DemoBoard) -> list[Path]:
    """The project files of the boards the bar opens (a board without one gets KiCad's defaults)."""
    projects = {path.with_suffix(".kicad_pro") for path in (board.reference, board.start)}
    return sorted(project for project in projects if project.exists())


def ignored_dangling(board: DemoBoard) -> list[str]:
    """The types of ANY_SEVERITY_TYPES that a project of `board` ignores (M7-T12p)."""
    ignored = set()
    for project in _projects(board):
        severities = _severities(json.loads(project.read_text()))
        ignored |= {kind for kind in ANY_SEVERITY_TYPES if severities.get(kind) == "ignore"}
    return sorted(ignored)


def with_dangling_checked(board: DemoBoard, scratch: Path) -> tuple[DemoBoard, list[str]]:
    """`board`, or, if a project of it ignores a type of ANY_SEVERITY_TYPES, a copy of its folder in `scratch`
    whose projects report those types as warnings (M7-T12p: One-Air-Max's ignores both dangling types, so no
    router's dangling copper was ever seen there; M7-T12j added co-located holes to the types); and the types
    turned on. Nothing else in the copy changes, so the
    routes don't either."""
    turned_on = ignored_dangling(board)
    if not turned_on:
        return board, []
    if board.start.parent != board.reference.parent:
        raise ValueError(f"{board.key}: the board the cycle opens is in another folder than the reference")
    folder = scratch / board.reference.parent.name
    shutil.copytree(board.reference.parent, folder)
    for project in _projects(board):
        settings = json.loads(project.read_text())
        severities = _severities(settings)
        for kind in turned_on:
            if severities.get(kind) == "ignore":
                severities[kind] = "warning"
        (folder / project.name).write_text(json.dumps(settings, indent=2) + "\n")
    copy = dataclasses.replace(
        board, reference=folder / board.reference.name, start=folder / board.start.name
    )
    return copy, turned_on


def control_checked_otherwise(board: DemoBoard, router: str) -> bool:
    """Whether the saved control by `router` was checked with other dangling types turned on than a run now
    would be (one made before M7-T12p turned none on): its rows can't be compared with new ones."""
    made = json.loads((control_folder(board, router) / "made.json").read_text())
    return sorted(made.get("dangling_turned_on", [])) != ignored_dangling(board)


def _read_runs(path: Path) -> list[dict[str, Any]]:
    return [json.loads(line) for line in path.read_text().splitlines()] if path.exists() else []


def _append(path: Path, record: dict[str, Any]) -> None:
    with path.open("a") as out:
        out.write(json.dumps(record) + "\n")


async def run_bar(
    board: DemoBoard,
    runs: int,
    job_fields: dict[str, Any],
    label: str,
    *,
    control: bool,
    ours: bool = True,
    jobs: int = 1,
    busy: int = 0,
    router: str = "freerouting",
    control_runs: int | None = None,
    route_budget_ms: int = ROUTE_BUDGET_MS,
    open_list: bool = False,
) -> Path:
    """The runs by `router`, `jobs` at a time (next to `busy` busy threads), each written as it ends, and the
    table after each, on the board or a copy that reports dangling copper (with_dangling_checked). Not
    `ours`: the control's runs only (--control-only). `runs` is the number of our job seeds and, unless
    `control_runs` says another number, of the control's runs. Each route stops after `route_budget_ms`.
    `open_list`: each routed row also holds the engine's list of the connections the route left open
    (--open-list). The table's path."""
    with tempfile.TemporaryDirectory(prefix="perfboard-route-bar-") as scratch:
        checked, turned_on = with_dangling_checked(board, Path(scratch))
        return await _run_bar(
            checked, runs, job_fields, label, control=control, ours=ours, jobs=jobs, busy=busy,
            router=router, turned_on=turned_on, control_runs=control_runs, route_budget_ms=route_budget_ms,
            open_list=open_list,
        )  # fmt: skip


async def _run_bar(
    board: DemoBoard,
    runs: int,
    job_fields: dict[str, Any],
    label: str,
    *,
    control: bool,
    ours: bool,
    jobs: int,
    busy: int,
    router: str,
    turned_on: list[str],
    control_runs: int | None = None,
    route_budget_ms: int = ROUTE_BUDGET_MS,
    open_list: bool = False,
) -> Path:
    controls = runs if control_runs is None else control_runs
    commits = await engine_commit(board)  # first: an engine that names no commit leaves no folder behind
    checkout = provenance()
    made = {
        **checkout,
        **commits,  # the binary's own commits replace the checkout's
        "checkout_head": checkout["engine_commit"],
        "engine_path": str(default_engine_binary()),
        "jobs": jobs,
        "busy": busy,
        "router": router,
        "dangling_turned_on": turned_on,
        "route_budget_ms": route_budget_ms,
        "control_runs": controls if control else 0,  # the number really run
    }
    if open_list:
        made["open_list"] = True  # only when asked: an older made.json has no such key
    folder, control_dir = OUT_DIR / board.key / label, control_folder(board, router)
    folder.mkdir(parents=True, exist_ok=True)
    control_dir.mkdir(parents=True, exist_ok=True)
    (folder / "made.json").write_text(json.dumps(made) + "\n")  # this run's, whatever the control's
    shipped_path, control_path = control_dir / "shipped.json", control_dir / "runs.jsonl"
    made_path, ours_path = control_dir / "made.json", folder / "runs.jsonl"
    work: list[Callable[[], Awaitable[dict[str, Any]]]] = []
    if control:
        made_path.write_text(json.dumps(made) + "\n")
        async with FreshEngine(board.start.parent) as engine:
            shipped_path.write_text(json.dumps(await reference_row(engine, board, control=False)) + "\n")
        control_path.write_text("")
        work += [
            functools.partial(control_run, board, run, router, route_budget_ms, open_list)
            for run in range(1, controls + 1)
        ]
    if ours:
        ours_path.write_text("")
        work += [
            functools.partial(our_run, board, seed, job_fields, router, route_budget_ms, open_list)
            for seed in range(1, runs + 1)
        ]

    def done(record: dict[str, Any]) -> None:
        _append(control_path if record["kind"] == "control" else ours_path, record)
        if failure := record.get("failed"):
            said = f"failed ({failure['code']}) after {failure['after_s']:,.0f} s"
        else:
            said = f"{share(record['routed'])}, {record['vias']} vias"
        print(f"{run_name(record)}: {said}", flush=True)
        control_made, shipped = json.loads(made_path.read_text()), json.loads(shipped_path.read_text())
        text = table(
            board.key, label, runs, made, control_made, shipped, _read_runs(control_path),
            _read_runs(ours_path) if ours else [], ours_planned=ours,
        )  # fmt: skip
        (folder / "table.md").write_text(text)

    with BusyLoops(busy):
        await in_parallel(work, jobs, done)
    return folder / "table.md"


def job_error(board: DemoBoard, job_fields: Any) -> str | None:
    """Why `job_fields` don't make the board's placement job, found before any engine starts (a mistake found
    only after the control's runs would cost them); None if they do."""
    if not isinstance(job_fields, dict) or "seed" in job_fields:
        return "--job is a JSON object without `seed` (the runs set the seed)"
    try:
        placement_job(board, {**job_fields, "seed": 1})
    except json_format.ParseError as error:
        return f"--job doesn't make a placement job: {error}"
    return None


def default_label(router: str) -> str:
    """The folder for our runs when --label names none: ours (Freerouting's, as since D1c), or the router's
    name."""
    return "ours" if router == "freerouting" else router


def control_folder(board: DemoBoard, router: str) -> Path:
    """Where the control's runs by `router` go: control/ for Freerouting (as since D1c), control-<router>/
    for another."""
    return OUT_DIR / board.key / ("control" if router == "freerouting" else f"control-{router}")


def has_control(board: DemoBoard, router: str = "freerouting") -> bool:
    """Whether an earlier run left a whole control by `router` for `--no-control`."""
    folder = control_folder(board, router)
    files = all((folder / name).exists() for name in ("shipped.json", "made.json"))
    return files and bool(_read_runs(folder / "runs.jsonl"))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="route-bar", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("board", choices=sorted(BAR_BOARDS))
    parser.add_argument(
        "--runs",
        type=int,
        default=3,
        help="control runs (unless --control-runs), and our job seeds 1 to N (default 3)",
    )
    parser.add_argument("--job", default="{}", help="JSON fields put into the demo's placement job")
    parser.add_argument(
        "--label", default=None, help="the folder for our runs (default: ours, or loom with --router loom)"
    )
    parser.add_argument("--no-control", action="store_true", help="keep the control of an earlier run")
    parser.add_argument(
        "--control-only",
        action="store_true",
        help="route only the engineer's placement, no job seeds (a board whose seeds are held out, M7b)",
    )
    parser.add_argument("--jobs", type=int, default=1, help="runs at the same time (default 1)")
    parser.add_argument("--busy", type=int, default=0, help="busy threads beside the runs (default 0)")
    parser.add_argument(
        "--router",
        choices=sorted(ROUTER_NAMES),  # the engine's names
        default="freerouting",
        help="the router (default freerouting)",
    )
    parser.add_argument(
        "--control-runs",
        type=int,
        default=None,
        help="how many times the engineer's placement is routed (default: the same as --runs)",
    )
    parser.add_argument(
        "--budget-min",
        type=int,
        default=ROUTE_BUDGET_MS // 60_000,
        help="the safety stop of each route, in minutes, 1 to 1440 (default 120)",
    )
    parser.add_argument(
        "--open-list",
        action="store_true",
        help="every routed row also holds the engine's list of the connections the route left open",
    )
    args = parser.parse_args(argv)
    board = BAR_BOARDS[args.board]
    label = args.label or default_label(args.router)
    if args.runs < 1:
        parser.error("--runs is at least 1")
    if args.jobs < 1 or args.busy < 0:
        parser.error("--jobs is at least 1, --busy at least 0")
    if not 1 <= args.budget_min <= MAX_ROUTE_BUDGET_MS // 60_000:
        parser.error(
            f"--budget-min is 1 to {MAX_ROUTE_BUDGET_MS // 60_000} (the engine refuses more than a day)"
        )
    if args.control_runs is not None and args.control_runs < 1:
        parser.error("--control-runs is at least 1")
    if args.control_runs is not None and args.no_control:
        parser.error("--control-runs means nothing with --no-control (no control is routed)")
    try:
        job_fields = json.loads(args.job)
    except json.JSONDecodeError as error:
        parser.error(f"--job is not JSON: {error}")
    if (problem := job_error(board, job_fields)) is not None:
        parser.error(problem)
    if not _LABEL.fullmatch(label) or label.startswith("control"):
        parser.error("--label is letters, digits, - and _, and doesn't start with `control`")
    if args.control_only and args.no_control:
        parser.error("--control-only with --no-control leaves nothing to run")
    if args.router == "loom" and board.seeds_held_out and not args.control_only:
        parser.error(
            f"{board.key}'s job seeds are held out from Loom until the measured run (M7b's count-run rule, "
            "point 7): add --control-only"
        )
    held = [seed for seed in range(1, args.runs + 1) if is_held_out_seed(board.key, seed)]
    if args.router == "loom" and not args.control_only and held:
        parser.error(held_out_message(board.key, f"seed {held[0]}") + " Lower --runs, or add --control-only.")
    if args.no_control and not has_control(board, args.router):
        parser.error(f"--no-control: no {args.router} control for {board.key} yet; run once without it")
    if args.no_control and control_checked_otherwise(board, args.router):
        parser.error(
            "--no-control: the saved control's dangling copper was checked another way (before M7-T12p?); "
            "run it again"
        )
    try:
        path = asyncio.run(
            run_bar(
                board,
                args.runs,
                job_fields,
                label,
                control=not args.no_control,
                ours=not args.control_only,
                jobs=args.jobs,
                busy=args.busy,
                router=args.router,
                control_runs=args.control_runs,
                route_budget_ms=args.budget_min * 60_000,
                open_list=args.open_list,
            )
        )
    except EngineCommitError as error:
        parser.error(str(error))
    print(path.read_text(), end="")
    return 0


if __name__ == "__main__":
    sys.exit(main())
