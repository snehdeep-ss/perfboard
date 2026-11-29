"""The whole demo (D1-T18): for each board the three rows of exit check 13 (the engineer's board as shipped;
the same placement routed again by Freerouting from an empty board, the control; ours: the cycle),
multichannel's cycle timed over separate runs (exit check 14), the finished boards saved and checked with
kicad-cli (exit check 20), and the page. Every number is made again on each run (T18 decision 3)."""

from __future__ import annotations

import datetime
import hashlib
import json
import os
import platform
import shutil
import statistics
import subprocess
from collections.abc import Callable
from pathlib import Path
from typing import Any

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from d1demo import kicad_check
from d1demo.boards import BOARDS, TIMED_RUNS, DemoBoard
from d1demo.cycle import (
    CYCLE_STEPS,
    ROUTE_BUDGET_MS,
    CycleResult,
    board_numbers,
    drc_counts,
    job_result,
    open_connections,
    route_job,
    route_record,
    run_cycle,
)
from perfboard_mcp.answers import ROUTER_NAMES
from perfboard_mcp.engine import Engine, EngineProcess, default_engine_binary, repo_root

PAGE_DIR = repo_root() / "docs" / "demo" / "d1"
BUILD_DIR = repo_root() / "build" / "demo" / "d1"
# The finished board's files the page keeps: the board and its project (rules, net classes). Not the
# .kicad_prl: it only holds one person's view settings.
_SAVED_SUFFIXES = (".kicad_pcb", ".kicad_pro")


class FreshEngine:
    """A fresh `perfboard-engine serve` for one board's folder, with a client on it. `cross_check` (M7b-T9):
    the engine cross-checks every Loom route (`serve --loom-cross-check`), for count sheets only: it costs
    time, so never for a timed run (the M7b plan's rule for T6 to T10, point 8)."""

    def __init__(self, board_root: Path, *, cross_check: bool = False) -> None:
        extra = ["--loom-cross-check"] if cross_check else []
        self._process = EngineProcess(default_engine_binary(), board_root, extra)
        self.engine: Engine | None = None

    async def __aenter__(self) -> Engine:
        try:
            await self._process.wait_ready()
            self.engine = Engine(self._process.address)
            await self.engine.wait_ready(60)
        except BaseException:
            self._process.stop()
            raise
        return self.engine

    async def __aexit__(self, *_: object) -> None:
        try:
            if self.engine is not None:
                await self.engine.close()
        finally:
            self._process.stop()


def route_row(
    label: str, numbers: dict[str, Any], drc: dict[str, Any], route: dict[str, Any] | None
) -> dict[str, Any]:
    """One row of exit check 13's table: the board's numbers, its DRC, and the route's share, times and
    hashes."""
    row = {"label": label, **numbers, "drc": drc}
    if route is not None:
        row["routed"] = round(route.get("completion", 0.0), 4)
        row["router_s"] = round(route.get("router_ms", 0.0) / 1000.0, 1)
        row["step_ms"] = round(route.get("step_ms", 0.0), 1)  # the whole step (cycle.route_record)
        # Each stage (M7-T6): Freerouting's DSN export, or Loom's copy of the board; the router; the import,
        # with the refill in it.
        row["stages_ms"] = {
            stage: round(route.get(f"{stage}_ms", 0.0), 1)
            for stage in ("export", "router", "import", "refill")
        }
        # What Freerouting was given and what it gave back, so two runs can be told apart (BACKLOG B195:
        # before our build, D1c-T2c, the same DSN did not always give the same route); Loom's track list.
        row["dsn_sha256"] = route.get("dsn_sha256", "")
        row["session_sha256"] = route.get("session_sha256", "")
        row["tracks_sha256"] = route.get("tracks_sha256", "")
        if "loom" in route:  # M7b-T9: Loom's own counts (the proto's LoomCounts; zeros left out)
            row["loom"] = route["loom"]
        if "stacked_vias" in route:  # M7b-T4 (B363): set by every engine since, 0 too
            row["stacked_vias"] = route["stacked_vias"]
    return row


async def reference_row(
    engine: Engine,
    board: DemoBoard,
    *,
    control: bool,
    router: str = "freerouting",
    flags: Callable[[dict[str, Any]], dict[str, Any]] | None = None,
    loom_fallback: bool | None = None,
    route_budget_ms: int = ROUTE_BUDGET_MS,
    open_list: bool = False,
) -> dict[str, Any]:
    """The engineer's board as shipped, or (`control`) the same placement routed again by `router` from an
    empty board. `flags` makes more fields of the route's record, which the row then carries (the count
    sheet's clock-limit facts). `loom_fallback`: the route job's fallback switch (M7b-T8; None: the engine's
    default). `route_budget_ms`: the route's safety stop (the route bar's --budget-min). `open_list`: the row
    also holds the engine's unrouted view (`open_connections`), asked after the DRC (the route bar's
    --open-list)."""
    info = await engine.open_session(board.reference)
    branch = pb.BranchRef(session_id=info.session_id, branch_id=info.main_branch_id)
    try:
        route: dict[str, Any] | None = None
        numbers = board_numbers(info.metrics)
        if control:
            job = route_job(
                branch, "route the engineer's placement again", router, loom_fallback, route_budget_ms
            )
            done = await job_result(engine.route(job))
            route = route_record(done)
            numbers = board_numbers(done.apply_result.metrics)
        drc = drc_counts(await engine.run_drc(branch))
        connections = await open_connections(engine, branch) if open_list else None
    finally:
        await engine.close_session(info.session_id)
    routed_by = f"control: the same placement, routed by {ROUTER_NAMES[router]}"
    label = routed_by if control else "reference: as shipped"
    row = route_row(label, numbers, drc, route)
    if connections is not None:
        row["open_connections"] = connections
    if route is not None and flags is not None:
        row.update(flags(route))
    return row


async def reference_rows(engine: Engine, board: DemoBoard) -> list[dict[str, Any]]:
    """The engineer's board as shipped, then the same placement routed again from an empty board (the
    control)."""
    return [
        await reference_row(engine, board, control=False),
        await reference_row(engine, board, control=True),
    ]


def _median_steps(cycles: list[CycleResult]) -> dict[str, float]:
    return {step: statistics.median(cycle.steps_ms[step] for cycle in cycles) for step in CYCLE_STEPS}


def now_utc() -> str:
    """The time now, as the demo and the route bar write it."""
    return datetime.datetime.now(datetime.UTC).strftime("%Y-%m-%d %H:%M:%S UTC")


def load_1m() -> float:
    """The machine's 1-minute load (a busy machine makes every step slower; before our Freerouting build,
    D1c-T2c, it also changed Freerouting's route: B195)."""
    return round(os.getloadavg()[0], 2)


async def timed_cycles(
    board: DemoBoard,
    runs: int,
    on_run: Callable[[dict[str, Any]], None] | None = None,
    router: str = "loom",
) -> dict[str, Any]:
    """Exit check 14: `runs` cycles, each in a fresh engine, so no run warms the next one's board. Each run
    records when it started, the machine's load then (a busy machine makes every step slower) and the router
    (M7b-T16: Loom, the engine's default; D1's page names Freerouting); `on_run` gets each run as it ends."""
    cycles, records = [], []
    for _ in range(runs):
        started, load = now_utc(), load_1m()
        async with FreshEngine(board.start.parent) as engine:
            cycle = await run_cycle(engine, board, for_page=False, router=router)
        cycles.append(cycle)
        record = {"started_utc": started, "load_1m": load, "router": router,
                  "wall_s": round(cycle.wall_ms / 1000.0, 2),
                  "steps_ms": cycle.steps_ms, "routed": cycle.route.get("completion"),
                  "drc_errors": cycle.drc["errors"]}  # fmt: skip
        records.append(record)
        if on_run is not None:
            on_run(record)
    totals = [record["wall_s"] for record in records]
    return {"runs": records, "runs_s": totals, "median_s": statistics.median(totals),
            "target_s": board.target_s, "steps_ms": _median_steps(cycles)}  # fmt: skip


def save_files(board: DemoBoard, files: dict[str, bytes]) -> Path:
    """The finished board's KiCad files in docs/demo/d1/boards/<key>/ (T18 decision 4: committed), replacing
    the last run's, under a new name (board.saved_stem) so they are never taken for the board KiCad ships."""
    folder = PAGE_DIR / "boards" / board.key
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True)
    for name, data in files.items():
        suffix = Path(name).suffix
        if suffix not in _SAVED_SUFFIXES:
            continue
        if suffix == ".kicad_pro":  # the project names its own file
            old, new = f'"filename": "{name}"', f'"filename": "{board.saved_stem}.kicad_pro"'
            data = data.replace(old.encode(), new.encode(), 1)
        (folder / f"{board.saved_stem}{suffix}").write_bytes(data)
    return folder


async def board_results(board: DemoBoard) -> tuple[dict[str, Any], dict[str, bytes]]:
    """One board's rows, its cycle for the page (with the pictures), its saved files and their kicad-cli
    check, and its timing if it is timed."""
    async with FreshEngine(board.start.parent) as engine:
        rows = await reference_rows(engine, board)
        cycle = await run_cycle(engine, board, for_page=True, router="freerouting")  # D1's page: Freerouting
    rows.append(
        route_row("ours: perfboard's placement, routed by Freerouting", cycle.board, cycle.drc, cycle.route)
    )
    folder = save_files(board, cycle.files)
    theirs = kicad_check.kicad_cli_counts(folder, f"{board.saved_stem}.kicad_pcb")
    result: dict[str, Any] = {
        "title": board.title,
        "credit": board.credit,
        "start_is_routed": board.start_is_routed,
        "rows": rows,
        "placement": cycle.placement,
        "page_run_ms": dict(cycle.steps_ms),  # the page's own cycle, in a warm engine: not exit check 14's
        "extra_ms": dict(cycle.extra_ms),
        "router": cycle.route.get("router", ""),
        "files": sorted(path.name for path in folder.iterdir()),
        "kicad_check": kicad_check.compare(cycle.drc["by_type"], theirs, cycle.drc["capped"]),
        "kicad_cli_left_out": kicad_check.left_out(theirs),
    }
    if board.is_timed:
        result["timing"] = await timed_cycles(board, TIMED_RUNS, router="freerouting")
    return result, cycle.pictures


class EngineCommitError(RuntimeError):
    """The engine's journal header does not name its commits, so a run could not say what made it."""


def _find_header(node: Any) -> dict[str, Any]:
    """The object holding "engine_commit" somewhere in the journal's first line; empty if none."""
    if isinstance(node, dict):
        if "engine_commit" in node:
            return node
        for value in node.values():
            if found := _find_header(value):
                return found
    return {}


async def engine_commit(board: DemoBoard) -> dict[str, str]:
    """The engine binary's own commits (its journal header): what built the program the runs use, which is
    not always the checkout's HEAD (a kept copy, PERFBOARD_ENGINE). EngineCommitError if the header names
    none: the rule is that every sheet prints the commit."""
    async with FreshEngine(board.start.parent) as engine:
        info = await engine.open_session(board.start)
        try:
            blob = await engine.journal(info.session_id)
        finally:
            await engine.close_session(info.session_id)
    lines = blob.splitlines()
    header = _find_header(json.loads(lines[0])) if lines else {}
    found = {key: str(header.get(key, "")) for key in ("engine_commit", "kicad_commit")}
    missing = [key for key, value in found.items() if value in ("", "unknown")]
    if missing:
        raise EngineCommitError(
            f"the engine's journal header has no {' and no '.join(missing)} (engine: "
            f"{default_engine_binary()}): the commit must be printed, so this engine can't be used"
        )
    return found


def _git(*args: str) -> str:
    done = subprocess.run(["git", "-C", str(repo_root()), *args], capture_output=True, text=True, check=False)
    return done.stdout.strip()


def _has_changes(*paths: str) -> bool:
    return bool(_git("status", "--porcelain", "--ignore-submodules=dirty", "--", *paths))


def _cpu() -> str:
    try:
        for line in Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("model name"):
                return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return platform.processor() or "unknown CPU"


def provenance() -> dict[str, Any]:
    """What made the numbers: the engine's commit, whether the engine or the demo code had changes not yet
    committed, the KiCad patches, the Freerouting jar (its sha256; D1c-T2b, T2c) and its patches, the machine
    and the time (BACKLOG B29)."""
    jar = repo_root() / "build/tools/freerouting-2.5.0-linux-x64/lib/app/freerouting-executable.jar"
    return {
        "made": datetime.datetime.now(datetime.UTC).strftime("%Y-%m-%d %H:%M UTC"),
        "engine_commit": _git("rev-parse", "--short", "HEAD"),
        "engine_dirty": _has_changes("src", "apps", "proto", "patches"),
        "demo_dirty": _has_changes("adapters", "scripts"),
        "kicad_commit": _git("-C", "third_party/kicad", "rev-parse", "--short", "HEAD"),
        "patches": sorted(path.name for path in (repo_root() / "patches").glob("*.patch")),
        "freerouting_jar": hashlib.sha256(jar.read_bytes()).hexdigest() if jar.exists() else "",
        "freerouting_patches": sorted(
            path.name for path in (repo_root() / "patches/freerouting").glob("*.patch")
        ),
        "machine": f"{_cpu()}, {os.cpu_count()} threads, {platform.system()} {platform.release()}",
    }


def keep_pictures(pictures: dict[str, dict[str, bytes]]) -> None:
    """The pictures in build/demo/d1/pictures/<board>-<name>.svg, so the page can be made again without the
    engine."""
    folder = BUILD_DIR / "pictures"
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True)
    for key, named in pictures.items():
        for name, svg in named.items():
            (folder / f"{key}-{name}.svg").write_bytes(svg)


class MissingPicturesError(RuntimeError):
    """The page can't be made again: the last demo run's pictures aren't there."""


def kept_pictures(names: list[str]) -> dict[str, dict[str, bytes]]:
    """The pictures keep_pictures saved, by board and name; every board must have each of `names`."""
    pictures: dict[str, dict[str, bytes]] = {key: {} for key in BOARDS}
    for path in sorted((BUILD_DIR / "pictures").glob("*.svg")):
        key, name = path.stem.rsplit("-", 1)
        pictures[key][name] = path.read_bytes()
    missing = [f"{key}-{name}" for key in BOARDS for name in names if name not in pictures[key]]
    if missing:
        raise MissingPicturesError(
            f"no picture {', '.join(missing)} in {BUILD_DIR / 'pictures'}: the pictures are kept only in "
            "build/, so run scripts/d1-demo.sh"
        )
    return pictures


async def run_demo() -> tuple[dict[str, Any], dict[str, dict[str, bytes]]]:
    """Every board's results and pictures, and where they came from."""
    results: dict[str, Any] = {"provenance": provenance(), "boards": {}}
    pictures: dict[str, dict[str, bytes]] = {}
    for key, board in BOARDS.items():
        results["boards"][key], pictures[key] = await board_results(board)
    return results, pictures
