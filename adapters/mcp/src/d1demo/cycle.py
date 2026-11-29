"""One D1 cycle over gRPC (the D1 plan, "What 'in a minute' means"; exit check 14): open the board, place it
(the search), route it (from an empty board, then the zone refill; Loom, the engine's default since M7b-T16,
or Freerouting by name, as D1's demo page does), a full DRC, and two pictures
(the board, and the ground net highlighted), each step timed on its own, and the whole cycle timed by one
clock too (so the gaps between steps count). The page asks for two more pictures (before and after placing)
and the saved files; their time is kept apart, never in the cycle's, as is the decoupling view read after
placing (its median loop). The placement job keeps 1 mm between parts (D1c-T5, boards.GAP_NM); D1c's route
bar puts fields into it (`job_fields`, for example a seed, or a gap of 0 for D1's job)."""

from __future__ import annotations

import json
import statistics
import time
from collections import Counter
from collections.abc import AsyncIterator
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from google.protobuf import json_format
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from d1demo.boards import GAP_NM, DemoBoard
from perfboard_mcp.engine import Engine, EngineError

# A safety stop for Freerouting. With our build a busy machine makes a route slower, not another one
# (D1c-T2c), so the stop only decides whether a route comes back. One-Air-Max's slowest placement with the
# 1 mm gap (seed 3) took 2,207 s on a quiet machine and up to 3,241 s on a busy one, and the 60-minute stop
# cut it off at load 30, so the stop is now 2 hours (B206).
ROUTE_BUDGET_MS = 2 * 60 * 60 * 1000
# The most the engine takes for a route's stop: a day (k_maxRouteBudgetMs in RouteRequest.hpp).
MAX_ROUTE_BUDGET_MS = 24 * 60 * 60 * 1000
# The steps that make up the cycle, in order.
CYCLE_STEPS = ("open", "place", "route", "drc", "picture_board", "picture_ground")
# The decoupling view lists every pair up to this many (its default cap is 200; One-Air-Max has fewer).
_DECOUPLING_ITEMS = 1000
# The most connections the open list (the route bar's --open-list) asks for. The engine has no upper limit on
# `max_items` (0 means its default cap of 200). The only limit is its message size of 64 MiB
# (EngineService's maxMessageBytes; a bigger view fails with VIEW_TOO_BIG). A connection is about 80 bytes of
# JSON, so 100,000 is about 8 MB: far above any board here (kit-dev-coldfire has 538 connections) and far
# below the limit.
OPEN_LIST_ITEMS = 100_000


def request_bodies(path: Path, kind: str) -> list[dict[str, Any]]:
    """The bodies of the `kind` lines ("apply", "optimize_placement") of a `perfboard-engine run` request
    file."""
    bodies = []
    for line in path.read_text().splitlines():
        if line.startswith("{"):
            request = json.loads(line)
            if kind in request:
                bodies.append(request[kind])
    return bodies


async def job_done(events: AsyncIterator[pb.JobEvent]) -> pb.JobDone:
    """A placement or route job's JobDone, also when it committed nothing (a refused placement's report says
    why); an error event or no result is an EngineError."""
    done: pb.JobDone | None = None
    async for event in events:
        if event.HasField("error"):
            raise EngineError(event.error.code, event.error.message, event.error.hint)
        if event.HasField("done"):
            done = event.done
    if done is None:
        raise EngineError("NO_RESULT", "the job ended without a result")
    return done


def not_committed(done: pb.JobDone) -> EngineError:
    """The error of a job that committed nothing: its transaction's error, as the engine gave it."""
    error = done.apply_result.transaction_error
    return EngineError(
        error.code or "NOT_COMMITTED", error.message or "the job committed nothing", error.hint
    )


async def job_result(events: AsyncIterator[pb.JobEvent]) -> pb.JobDone:
    """A placement or route job's JobDone; an error event, no result or nothing committed is an
    EngineError."""
    done = await job_done(events)
    if not done.apply_result.committed:
        raise not_committed(done)
    return done


def route_record(done: pb.JobDone) -> dict[str, Any]:
    """A route job's report (the proto's names) and `step_ms`: the engine's own time for the whole step, from
    its ApplyResult (M7-T6: Loom's whole step, a later plan stage included)."""
    report = json_format.MessageToDict(done.route_report, preserving_proto_field_name=True)
    return {**report, "step_ms": done.apply_result.duration_us / 1000.0}


def merged(base: dict[str, Any], extra: dict[str, Any]) -> dict[str, Any]:
    """`base` with `extra`'s fields put in: a field that is an object in both is merged the same way, any
    other field of `extra` replaces `base`'s."""
    out = dict(base)
    for key, value in extra.items():
        if isinstance(value, dict) and isinstance(out.get(key), dict):
            out[key] = merged(out[key], value)
        else:
            out[key] = value
    return out


def placement_job(board: DemoBoard, job_fields: dict[str, Any]) -> pb.PlacementJob:
    """The board's placement job: its request file's `optimize_placement` line with D1c's gap between parts
    (GAP_NM), then `job_fields` put in (`merged`: the proto's JSON names). json_format.ParseError if they
    don't make one."""
    (body,) = request_bodies(board.job_requests, "optimize_placement")
    return json_format.ParseDict(merged(merged(body, {"gap_nm": GAP_NM}), job_fields), pb.PlacementJob())


def decoupling_median_mm(items_json: bytes) -> float | None:
    """The median decoupling loop of the decoupling view's pairs, guesses left out (D1 exit check 8's measure;
    docs/design/ai-views.md); None if no pair is left, or if the view's cap cut the list (`more_pairs`)."""
    view = json.loads(items_json)
    if view.get("more_pairs"):
        return None
    loops = [pair["loop_mm"] for pair in view.get("pairs", []) if not pair.get("guess")]
    return round(statistics.median(loops), 2) if loops else None


async def open_connections(engine: Engine, branch: pb.BranchRef) -> dict[str, Any]:
    """The engine's unrouted view of `branch`, as it gives it: every connection the route left open (`a`, `b`,
    `len_mm`, `net`), with `count`, and `more` if the cap (OPEN_LIST_ITEMS) cut the list; see
    docs/design/ai-views.md. Not re-shaped, so a cut list shows in the row."""
    view = await engine.query(pb.QueryRequest(branch=branch, unrouted=True, max_items=OPEN_LIST_ITEMS))
    answer = json.loads(view.items_json)
    if not isinstance(answer, dict):
        raise EngineError("BAD_VIEW", f"the unrouted view is not a JSON object: {view.summary}")
    return answer


def drc_counts(report: pb.CheckReport) -> dict[str, Any]:
    """A DRC report as counts: errors, warnings, every finding by type (for kicad-cli's check), the errors
    alone by type (exit check 13's column), and the types KiCad stopped counting."""
    by_type = Counter(finding.type for finding in report.findings)
    errors = Counter(f.type for f in report.findings if f.severity == pb.Finding.SEVERITY_ERROR)
    return {
        "errors": report.errors,
        "warnings": report.warnings,
        "by_type": dict(sorted(by_type.items())),
        "errors_by_type": dict(sorted(errors.items(), key=lambda kv: (-kv[1], kv[0]))),
        "capped": sorted(report.capped_types),
    }


def board_numbers(metrics: pb.DesignMetrics) -> dict[str, Any]:
    """What exit check 13's rows show of a board: unrouted connections, track length, vias."""
    return {
        "unrouted": metrics.unrouted_connections,
        "track_mm": round(metrics.routed_length_nm / 1e6, 1),
        "vias": metrics.via_count,
    }


@dataclass
class CycleResult:
    """One cycle: its time, each step's time, what it made, and the pictures and files the page asked for."""

    wall_ms: float = 0.0  # from opening the board to the last picture, less extra_ms (exit check 14)
    steps_ms: dict[str, float] = field(default_factory=dict)  # the cycle's own steps (CYCLE_STEPS)
    extra_ms: dict[str, float] = field(default_factory=dict)  # setup, the decoupling view, the page's extras
    placement: dict[str, Any] = field(default_factory=dict)
    route: dict[str, Any] = field(default_factory=dict)
    board: dict[str, Any] = field(default_factory=dict)  # board_numbers after the route
    drc: dict[str, Any] = field(default_factory=dict)
    # The unrouted view after the route (run_cycle's open_list); None when it was not asked for.
    open_connections: dict[str, Any] | None = None
    pictures: dict[str, bytes] = field(default_factory=dict)  # SVG: "before", "placed", "routed", "ground"
    files: dict[str, bytes] = field(default_factory=dict)  # the finished board as KiCad files (for the page)


class _Timer:
    """Times one step into `into[name]`."""

    def __init__(self, into: dict[str, float], name: str) -> None:
        self._into, self._name = into, name

    def __enter__(self) -> None:
        self._start = time.perf_counter()

    def __exit__(self, *_: object) -> None:
        self._into[self._name] = round((time.perf_counter() - self._start) * 1000.0, 1)


def _svg(branch: pb.BranchRef, highlight: str | None = None) -> pb.RenderRequest:
    request = pb.RenderRequest(branch=branch, format=pb.RenderRequest.FORMAT_SVG)
    if highlight:
        request.highlight_nets.append(highlight)
    return request


def route_job(
    branch: pb.BranchRef,
    intent: str,
    router: str,
    loom_fallback: bool | None = None,
    route_budget_ms: int = ROUTE_BUDGET_MS,
) -> pb.RouteJob:
    """A route job from an empty board with the demo's time budget, or `route_budget_ms` (only the route bar
    sets another). `loom_fallback` (M7b-T8, Loom only): the fallback on or off; None leaves the field unset,
    so the engine's default holds."""
    job = pb.RouteJob(
        branch=branch, clear_existing=True, intent=intent, time_budget_ms=route_budget_ms, router=router
    )
    if loom_fallback is not None:
        job.loom_fallback = loom_fallback
    return job


async def run_cycle(
    engine: Engine,
    board: DemoBoard,
    *,
    for_page: bool,
    job_fields: dict[str, Any] | None = None,
    router: str = "loom",
    loom_fallback: bool | None = None,
    route_budget_ms: int = ROUTE_BUDGET_MS,
    open_list: bool = False,
) -> CycleResult:
    """One cycle on `board` (the engine's board root must hold it). `for_page`: also the pictures before and
    after placing, and the finished board's files. `job_fields` go into the board's placement job (the proto's
    JSON names, `merged`), for example {"seed": 2} (D1c's route bar). `router`: the route job's (M7-T6);
    `loom_fallback`: its fallback switch (M7b-T8; None: the engine's default). `route_budget_ms`: the route's
    safety stop (the route bar's --budget-min). `open_list`: also the unrouted view after the DRC, kept in
    `open_connections` (the route bar's --open-list); its time is kept apart, in `extra_ms`."""
    result = CycleResult()
    steps, extra = result.steps_ms, result.extra_ms
    start = time.perf_counter()
    with _Timer(steps, "open"):
        info = await engine.open_session(board.start)
    branch = pb.BranchRef(session_id=info.session_id, branch_id=info.main_branch_id)
    try:
        if board.setup_requests is not None:
            with _Timer(extra, "setup"):
                for body in request_bodies(board.setup_requests, "apply"):
                    transaction = json_format.ParseDict(body, pb.Transaction())
                    transaction.branch.CopyFrom(branch)
                    applied = await engine.apply(transaction)
                    if not applied.committed:
                        raise EngineError(applied.transaction_error.code, applied.transaction_error.message)
        if for_page:
            with _Timer(extra, "picture_before"):
                result.pictures["before"] = (await engine.render(_svg(branch))).image
        job = placement_job(board, job_fields or {})
        job.branch.CopyFrom(branch)
        with _Timer(steps, "place"):
            placed = await job_result(engine.place(job))
        report = placed.placement_report
        result.placement = {
            "parts_placed": report.movable,
            "legal": report.legal,
            "hpwl_before_mm": round(report.before.hpwl_nm / 1e6, 1),
            "hpwl_after_mm": round(report.after.hpwl_nm / 1e6, 1),
            "search_ms": round(report.search_ms, 1),
            "seed": job.seed if job.HasField("seed") else 1,  # the job's seed (unset: 1)
            "gap_mm": job.gap_nm / 1e6,
            "seeds_legal": sum(seed.legal for seed in report.seeds),
            "seeds": len(report.seeds),
        }
        with _Timer(extra, "decoupling"):
            view = await engine.query(
                pb.QueryRequest(branch=branch, decoupling=True, max_items=_DECOUPLING_ITEMS)
            )
            result.placement["decoupling_median_mm"] = decoupling_median_mm(view.items_json)
        if for_page:
            with _Timer(extra, "picture_placed"):
                result.pictures["placed"] = (await engine.render(_svg(branch))).image
        job_to_route = route_job(branch, "route the placed board", router, loom_fallback, route_budget_ms)
        with _Timer(steps, "route"):
            routed = await job_result(engine.route(job_to_route))
        result.route = route_record(routed)
        result.board = board_numbers(routed.apply_result.metrics)
        with _Timer(steps, "drc"):
            result.drc = drc_counts(await engine.run_drc(branch))
        if open_list:
            with _Timer(extra, "open_list"):
                result.open_connections = await open_connections(engine, branch)
        with _Timer(steps, "picture_board"):
            result.pictures["routed"] = (await engine.render(_svg(branch))).image
        with _Timer(steps, "picture_ground"):
            result.pictures["ground"] = (await engine.render(_svg(branch, board.ground))).image
        elapsed_ms = (time.perf_counter() - start) * 1000.0
        result.wall_ms = round(elapsed_ms - sum(extra.values()), 1)
        if for_page:
            with _Timer(extra, "export"):
                result.files = dict((await engine.export_kicad(branch)).files)
    finally:
        await engine.close_session(info.session_id)
    return result
