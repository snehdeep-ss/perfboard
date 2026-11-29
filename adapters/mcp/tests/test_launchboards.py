"""The launch board bar (L1-T8, L1-T8b) with fake engines: a hung run reads hung and the next run still goes;
a routed row writes what the lines need; the table of made-up runs and of the first run's saved data; the
held-out seeds are never in the plan. No real engine."""

from __future__ import annotations

import asyncio
import contextlib
import dataclasses
import functools
import json
import time
from collections.abc import AsyncIterator, Awaitable, Callable
from pathlib import Path
from typing import Any

import pytest
from launch_examples import aio, finding, hung, refused, run, shipped, with_cli
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from d1demo import barlines, boards, launchboards
from d1demo.launchboards import FileFacts, LaunchBoard
from d1demo.routebar import in_parallel
from d1demo.runstop import RunStop, StoppableProcess
from perfboard_mcp import answers
from perfboard_mcp.engine import EngineError

ENG, OURS = "engineer's", "ours"
FIRST_RUN = Path(__file__).resolve().parents[3] / "build" / "launch-boards-fetched" / "l1t8-r1"
DEMO = LaunchBoard("demo", Path("demo.kicad_pcb"), "test", "none", None, "a made-up board")
FACTS = FileFacts(20241229, "9.0", {"GND": ["F.Cu"]}, [], [], [], False)


# --- the held-out seeds ---


def all_boards() -> list[LaunchBoard]:
    return launchboards.m7b_boards() + launchboards.read_open_list()


def test_the_held_out_seeds_are_one_air_maxs_4_and_5() -> None:
    assert {"one-air-max": frozenset({4, 5})} == boards.HELD_OUT_SEEDS


def test_the_bar_places_with_one_seed_and_it_is_never_held_out() -> None:
    assert launchboards.PLACE_SEED == 1
    branch = pb.BranchRef(session_id="s", branch_id="b")
    assert launchboards.placement_job(branch).seed == 1
    assert "one-air-max" in {board.key for board in all_boards()}
    assert not any(boards.is_held_out_seed(board.key, launchboards.PLACE_SEED) for board in all_boards())


def test_the_plan_has_only_three_kinds_of_run_and_50_runs() -> None:
    plan = launchboards.work_plan(all_boards())
    assert len(all_boards()) == 10 and len(plan) == 10 + 10 * 2 * 2
    assert {placement for _, placement, _ in plan} == {"as shipped", ENG, OURS}
    assert sum(1 for key, placement, _ in plan if key == "one-air-max" and placement == OURS) == 2


def test_the_bar_refuses_a_placement_seed_that_is_held_out(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    monkeypatch.setattr(launchboards, "OUT_DIR", tmp_path)
    monkeypatch.setitem(boards.HELD_OUT_SEEDS, "multichannel", frozenset({1}))
    with pytest.raises(SystemExit):
        launchboards.main(["--label", "t8b-x", "--machine", "alone", "--boards", "multichannel"])
    assert not (tmp_path / "t8b-x").exists()  # refused before anything started


# --- a stop per run ---


class StuckEngine:
    """An engine whose calls wait until its process is gone, then fail as a gRPC call to a dead one does."""

    def __init__(self, process: StoppableProcess) -> None:
        self.process = process


def stuck_starter(made: list[StoppableProcess]) -> launchboards.EngineStarter:
    @contextlib.asynccontextmanager
    async def starter(board_root: Path, stop: RunStop) -> AsyncIterator[tuple[Any, Callable[[Path], Path]]]:
        process = StoppableProcess(["sleep", "300"], board_root / f"engine-{len(made)}.log")
        made.append(process)
        stop.register(process.stop, process.log_tail)
        try:
            yield StuckEngine(process), lambda path: path
        finally:
            await process.stop(term_wait_s=1)

    return starter


async def fake_shipped_row(engine: StuckEngine, board: Path) -> dict[str, Any]:
    if board.name == "hang.kicad_pcb":
        while engine.process.is_running():
            await asyncio.sleep(0.05)
        raise EngineError("UNAVAILABLE", "Stream removed (Socket closed)")
    return shipped()


def test_a_hung_run_reads_hung_and_the_next_run_still_goes(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    monkeypatch.setattr(launchboards, "shipped_row", fake_shipped_row)
    processes: list[StoppableProcess] = []
    starter = stuck_starter(processes)
    results: list[dict[str, Any]] = []

    async def go() -> None:
        work: list[Callable[[], Awaitable[dict[str, Any]]]] = [
            functools.partial(
                launchboards.one_run, starter, DEMO, tmp_path / name, "as shipped", 1, "", limit
            )
            for name, limit in (("hang.kicad_pcb", 0.3), ("fine.kicad_pcb", 30.0))
        ]
        await in_parallel(work, 1, results.append)  # one at a time: the second waits for the first

    aio(go())
    first, second = results
    assert "hung" in first and "failed" not in first
    assert first["hung"]["limit_s"] == 0.3 and first["hung"]["engine_ended"] == "left on SIGTERM"
    assert barlines.run_kind(first) == "hung"
    assert "parts" in second and barlines.run_kind(second) == "ok"
    assert len(processes) == 2 and not any(process.is_running() for process in processes)


def test_an_engine_error_within_the_limit_is_failed_not_hung(tmp_path: Path) -> None:
    async def failing(engine: Any, board: Path) -> dict[str, Any]:
        raise EngineError("UNAVAILABLE", "gone")

    with pytest.MonkeyPatch.context() as patch:
        patch.setattr(launchboards, "shipped_row", failing)
        record = aio(
            launchboards.one_run(stuck_starter([]), DEMO, tmp_path / "x.kicad_pcb", "as shipped", 1, "", 30.0)
        )
    assert record["failed"]["code"] == "UNAVAILABLE" and "hung" not in record


def test_a_hung_row_reads_hung_in_the_table_and_the_lines() -> None:
    rows = [shipped(), hung(ENG, 1), hung(ENG, 2), run(OURS, 1), run(OURS, 2)]
    summary = launchboards.board_summary(DEMO, FACTS, rows, {})
    measured = "\n".join(launchboards.table_lines([summary]))
    assert "HUNG (stopped at 660 s)" in measured and "failed" not in measured
    lines = summary["placements"][ENG]["lines"]
    assert lines["a"]["status"] == barlines.MISS and "hung" in lines["a"]["note"]
    assert summary["placements"][OURS]["lines"]["a"]["status"] == barlines.PASS
    problems = launchboards.problems_of(rows, [summary])
    assert "demo engineer's run 1 hung" in problems and "demo engineer's: line 2a misses (a)" in problems


# --- a routed row, with a fake engine ---


class FakeEngine:
    """The calls `routed_row` and `shipped_row` make, answering what a small routed board would."""

    def __init__(self, refuse: str = "", analyze_error: str = "", refusal: pb.JobDone | None = None) -> None:
        self.refuse = refuse
        # A refusal the engine's way: a JobDone that committed nothing, with its placement report (B859).
        self.refusal = refusal
        self.analyze_error = analyze_error
        self.closed = False
        self.drcs = 0
        self.analyzed: list[pb.AnalyzeRequest] = []
        self.calls: list[str] = []

    async def analyze(self, request: pb.AnalyzeRequest) -> pb.AnalyzeResult:
        self.analyzed.append(request)
        self.calls.append("analyze")
        if self.analyze_error:
            raise EngineError(self.analyze_error, "it broke")
        loops = pb.AnalysisReport(kind=pb.ANALYSIS_KIND_LOOP_AREA, heuristics=["pin names"])
        loops.power_loops.hot_loops.add()
        gaps = pb.AnalysisReport(kind=pb.ANALYSIS_KIND_RETURN_PATH)
        gaps.sources.add(kind="paper", title="a book", locator="p. 1")
        gaps.return_path.gaps.add()
        gaps.return_path.layer_changes.add()
        gaps.return_path.gap_count, gaps.return_path.layer_change_count = 5, 1  # 2 listed of 6
        gaps.fills_stale = True
        thin = pb.AnalysisReport(kind=pb.ANALYSIS_KIND_TOO_THIN)
        thin.too_thin.SetInParent()
        return pb.AnalyzeResult(reports=[gaps, loops, thin], revision=3)

    async def open_session(self, board: Path) -> pb.SessionInfo:
        return pb.SessionInfo(session_id="s", main_branch_id="b", copper_layer_count=2)

    async def close_session(self, session_id: str) -> None:
        self.closed = True

    async def journal(self, session_id: str) -> bytes:
        return b'{"engine_commit": "abc1234", "kicad_commit": "137344c0"}\n'

    async def place(self, job: pb.PlacementJob) -> AsyncIterator[pb.JobEvent]:
        if self.refuse:
            yield pb.JobEvent(error=pb.ErrorInfo(code=self.refuse, message="no legal placement"))
            return
        if self.refusal is not None:
            yield pb.JobEvent(done=self.refusal)
            return
        done = pb.JobDone(
            apply_result=pb.ApplyResult(committed=True),
            placement_report=pb.PlacementReport(legal=True, repeatable=True, parts=10, movable=8),
        )
        yield pb.JobEvent(done=done)

    async def route(self, job: pb.RouteJob) -> AsyncIterator[pb.JobEvent]:
        self.calls.append("route")
        metrics = pb.DesignMetrics(unrouted_connections=2, routed_length_nm=100_000_000, via_count=3)
        report = pb.RouteReport(
            router="loom 2.0", connections=200, unrouted_after=2, completion=0.99, tracks_sha256="ab" * 32
        )
        done = pb.JobDone(
            apply_result=pb.ApplyResult(committed=True, metrics=metrics, duration_us=7_000_000),
            route_report=report,
        )
        yield pb.JobEvent(done=done)

    async def run_drc(self, branch: pb.BranchRef) -> pb.CheckReport:
        self.drcs += 1
        error, warning = pb.Finding.SEVERITY_ERROR, pb.Finding.SEVERITY_WARNING
        unconnected = [
            pb.Finding(type="unconnected_items", severity=warning, nets=["GND", "GND"]),
            pb.Finding(type="unconnected_items", severity=warning, nets=["+3V3", "+3V3"]),
        ]
        unconnected[0].items.add(refdes="C1")
        unconnected[0].items.add(refdes="U1")
        unconnected[1].items.add(refdes="U1")
        unconnected[1].items.add(uuid="via-1")
        findings = [*unconnected]
        if self.drcs == 1:  # the first DRC of a placed board (ours): a short between two parts
            short = pb.Finding(type="shorting_items", severity=error)
            short.items.add(refdes="R31")
            short.items.add(refdes="U5")
            findings.append(short)
        return pb.CheckReport(
            findings=findings, counts=[pb.FindingCount(type="unconnected_items", warnings=2)], warnings=2
        )

    async def query(self, request: pb.QueryRequest) -> pb.QueryResponse:
        kind = request.WhichOneof("q")
        if kind == "unrouted":
            views: dict[str, Any] = {
                "unrouted": [
                    {"a": "C1.2", "b": "U1.4", "len_mm": 1.5, "net": "GND"},
                    {"a": "U1.1", "b": "via@12.5,30.1", "len_mm": 2.5, "net": "+3V3"},
                ],
                "count": 2,
            }
        elif kind == "decoupling":
            views = {"rails": [{"net": "GND", "role": "ground"}, {"net": "+3V3", "role": "power"}]}
        else:
            views = {"footprints": [{"ref": "U1", "at": [1, 2]}]}
        return pb.QueryResponse(items_json=json.dumps(views).encode())

    async def export_kicad(self, branch: pb.BranchRef, target: str) -> pb.ExportResponse:
        self.calls.append("export")
        response = pb.ExportResponse()
        response.files["demo.kicad_pcb"] = b"(kicad_pcb)"
        response.files["demo.kicad_pro"] = b"{}"
        return response


def routed(placement: str, engine: FakeEngine | None = None, cli: Path | None = None) -> dict[str, Any]:
    fake: Any = engine or FakeEngine()
    return aio(launchboards.routed_row(fake, Path("demo.kicad_pcb"), placement, "9.0", cli))


def test_a_routed_row_gives_everything_the_lines_need(tmp_path: Path) -> None:
    record = routed(OURS)
    assert record["placed_copper_findings"] == [
        {"type": "shorting_items", "layer": 0, "items": ["R31", "U5"]}
    ]
    assert record["copper_findings"] == []  # the final DRC has none: the short is not on the route's board
    assert len(record["placement_sha256"]) == 64
    assert record["drc_unconnected"] == 2
    assert record["drc_joints"] == [["+3V3", "U1", "copper"], ["GND", "C1", "U1"]]
    assert record["open_list"] == [["GND", "C1.2", "U1.4"], ["+3V3", "U1.1", "via@12.5,30.1"]]
    assert "left: 2 connections (KiCad's count after the route" in record["answer"]
    assert "- GND: C1.2 to U1.4" in record["answer"]
    assert "drc_placed" in record["steps_ms"]
    # The same record is judged right by line c, and wrong by line e (the placement's short).
    assert barlines.line_c_engine([record, {**record, "repeat": 2}]).status == barlines.PASS
    # Nothing yet says what the findings' items are: line e does not judge, it does not pass (B780).
    assert barlines.line_e([record, record], OURS, shipped()).status == barlines.NOT_YET
    marked = launchboards.with_old_tracks(record, launchboards.read_track_locks(board_file(tmp_path)))
    verdict = barlines.line_e([marked, marked], OURS, shipped())
    assert verdict.status == barlines.MISS and verdict.note == "1 new: shorting_items 1"


def board_file(folder: Path, text: str = "(kicad_pcb)") -> Path:
    path = folder / "demo.kicad_pcb"
    path.write_text(text)
    return path


def test_findings_after_the_placement_are_marked_by_the_board_as_given(tmp_path: Path) -> None:
    board = board_file(
        tmp_path,
        '(kicad_pcb (segment (start 0 0) (end 1 1) (uuid "t1")) '
        '(segment (start 0 0) (end 1 1) (locked yes) (uuid "t2")))',
    )
    row = run("ours", placed_copper_findings=[finding("clearance", "R1", "uuid:t1")])
    marked = launchboards.with_old_tracks(row, launchboards.read_track_locks(board))
    assert marked["old_tracks_known"] and marked["placed_copper_findings"][0]["old_track"] == "unlocked"
    locked = run("ours", placed_copper_findings=[finding("clearance", "R1", "uuid:t2")])
    assert (
        launchboards.with_old_tracks(locked, launchboards.read_track_locks(board))["placed_copper_findings"][
            0
        ]["old_track"]
        == "locked"
    )


def test_a_board_file_that_can_not_be_read_leaves_the_row_unmarked(tmp_path: Path) -> None:
    row = run("ours", placed_copper_findings=[finding("clearance", "R1", "uuid:t1")])
    row.pop("old_tracks_known")
    assert launchboards.read_track_locks(tmp_path / "missing.kicad_pcb") is None
    assert launchboards.read_track_locks(board_file(tmp_path, "(kicad_sch)")) is None
    assert launchboards.with_old_tracks(row, None) == row
    engineers = run("engineer's")
    assert launchboards.with_old_tracks(engineers, {}) is engineers


def test_the_engineers_row_has_no_placement_findings_and_the_same_digest_twice() -> None:
    first, second = routed(ENG), routed(ENG)
    assert "placed_copper_findings" not in first
    assert first["placement_sha256"] == second["placement_sha256"]
    assert barlines.line_b([first, {**second, "repeat": 2}]).status == barlines.PASS


def test_a_routed_row_keeps_the_physics_of_the_routed_board() -> None:
    engine = FakeEngine()
    record = routed(ENG, engine)
    (request,) = engine.analyzed
    assert request.full and list(request.kinds) == list(answers.PHYSICS_CHECKS.values())
    facts = record["physics"]
    assert len(facts["result_sha256"]) == 64 and len(facts["answer_sha256"]) == 64
    assert facts["reports"] == [
        {"kind": "ANALYSIS_KIND_RETURN_PATH", "findings": 2, "counted": 6, "sources": 1, "heuristics": 0,
         "fills_stale": True},
        {"kind": "ANALYSIS_KIND_LOOP_AREA", "findings": 1, "counted": 1, "sources": 0, "heuristics": 1,
         "fills_stale": False},
        {"kind": "ANALYSIS_KIND_TOO_THIN", "findings": 0, "counted": 0, "sources": 0, "heuristics": 0,
         "fills_stale": False},
    ]  # fmt: skip
    # Analyze reads the board the user gets: after the route (and after the save's export), never before.
    assert engine.calls == ["route", "export", "analyze"]
    assert "analyze" in record["steps_ms"] and routed(ENG)["physics"] == facts  # the same bytes again
    assert barlines.line_physics([record, record], ENG).status == barlines.PASS


def test_a_physics_miss_is_counted_with_the_lines() -> None:
    rows = [
        shipped(),
        *(with_cli(run(p, n, physics={"error": "INTERNAL: x"})) for p in (ENG, OURS) for n in (1, 2)),
    ]
    summary = launchboards.board_summary(DEMO, FACTS, rows, {"demo/engineer's": 2, "demo/ours": 2})
    counts = "\n".join(launchboards.gate_lines([summary]))
    assert "demo engineer's (3)" in counts and "or exit check 3: 2" in counts
    assert "demo engineer's: line 3 misses (physics)" in launchboards.problems_of(rows, [summary])


def test_an_analyze_error_is_kept_in_the_row_and_misses() -> None:
    record = routed(ENG, FakeEngine(analyze_error="INTERNAL"))
    assert record["physics"] == {"error": "INTERNAL: it broke"} and "tracks_sha256" in record
    assert barlines.line_physics([record, record], ENG).status == barlines.MISS


def test_a_refused_placement_is_a_row_not_a_failure() -> None:
    engine = FakeEngine(refuse="PLACEMENT_NOT_LEGAL")
    record = routed(OURS, engine)
    assert len(engine.analyzed) == 1 and "result_sha256" in record["physics"]  # the board as given
    assert record["placement_refused"] == {"code": "PLACEMENT_NOT_LEGAL", "message": "no legal placement"}
    assert "route_step_ms" not in record and engine.closed
    assert barlines.run_kind(record) == "refused"
    # The board's placement hash is kept: 2e checks that nothing moved (it is the engineer's row's hash).
    assert record["placement_sha256"] == routed(ENG)["placement_sha256"]


def rules_refusal(code: str = "PLACEMENT_NOT_LEGAL") -> pb.JobDone:
    """A placement refused by the search's own rules, as the engine sends it: nothing committed, the reason
    in the transaction's error, each part's rule breaks in the report (L1-P2)."""
    done = pb.JobDone(summary="not placed (PLACEMENT_NOT_LEGAL): 0 of 8 seeds legal")
    done.apply_result.transaction_error.CopyFrom(
        pb.ErrorInfo(
            code=code, message="no seed of 8 placed every part legally; the best leaves 1 breaking a rule"
        )
    )
    report = done.placement_report
    report.not_legal_reason = pb.PlacementReport.NOT_LEGAL_REASON_RULES
    report.movable, report.repeatable, report.search_ms = 8, True, 1500
    report.seeds.extend(pb.SeedResult() for _ in range(8))
    report.as_given.CopyFrom(pb.PlacementAsGiven(movable_breaking=5, too_close=5, overlap=5))
    report.rule_breaks.add(
        part="C14", rule=pb.PartRuleBreak.RULE_OVERLAP, others=["J2"], others_total=1, as_given=True
    )
    report.illegal_parts.append("C14")
    return done


def test_a_refusal_by_the_rules_keeps_each_parts_rule_and_the_answer() -> None:
    record = routed(OURS, FakeEngine(refusal=rules_refusal()))
    refused = record["placement_refused"]
    assert refused["code"] == "PLACEMENT_NOT_LEGAL" and refused["message"].startswith("no seed of 8")
    assert refused["rule_breaks"] == [
        {
            "part": "C14",
            "rule": "RULE_OVERLAP",
            "others": ["J2"],
            "others_total": 1,
            "as_given": True,
            "fixed": False,
        }
    ]
    assert (
        refused["answer"].startswith("PLACEMENT_NOT_LEGAL: ")
        and "\n- C14: overlaps J2 (before this job too)" in refused["answer"]
    )
    assert barlines.run_kind(record) == "refused" and "route_step_ms" not in record
    # Line 2b compares the code and the message only: the answer holds the search's time.
    assert barlines.refusal(record) == {"code": refused["code"], "message": refused["message"]}


def test_the_lead_s_table_shows_the_refusal_s_parts_for_exit_check_15b() -> None:
    saved = routed(OURS, FakeEngine(refusal=rules_refusal()))["placement_refused"]
    rows = [shipped(), run(ENG, 1), run(ENG, 2), *(refused(n) | {"placement_refused": saved} for n in (1, 2))]
    summary = launchboards.board_summary(DEMO, FACTS, rows, {})
    by_board = "\n".join(launchboards.details([summary]))
    assert "- ours, the refusal's parts (exit check 15b): pass: 1 part named" in by_board
    assert "  - C14: overlaps J2 (before this job too)" in by_board
    assert "15b" not in launchboards.public_table_text([summary])


def test_a_placement_that_committed_nothing_for_another_reason_is_still_a_failure() -> None:
    with pytest.raises(EngineError) as raised:
        routed(OURS, FakeEngine(refusal=rules_refusal("TRANSACTION_CONFLICT")))
    assert raised.value.code == "TRANSACTION_CONFLICT"


def test_any_other_error_of_the_placement_is_still_a_failure() -> None:
    with pytest.raises(EngineError) as raised:
        routed(OURS, FakeEngine(refuse="INTERNAL"))
    assert raised.value.code == "INTERNAL"


def test_the_shipped_row_keeps_its_copper_findings() -> None:
    record = aio(launchboards.shipped_row(FakeEngine(), Path("demo.kicad_pcb")))  # type: ignore[arg-type]
    assert record["copper_findings"] == [{"type": "shorting_items", "layer": 0, "items": ["R31", "U5"]}]
    assert record["engine_commit"] == "abc1234" and record["parts"] == 1


# --- the table ---


def made_rows() -> list[dict[str, Any]]:
    return [shipped(), *(with_cli(run(p, n)) for p in (ENG, OURS) for n in (1, 2))]


def test_the_table_of_made_up_runs_reads_its_lines() -> None:
    summary = launchboards.board_summary(DEMO, FACTS, made_rows(), {"demo/engineer's": 2, "demo/ours": 2})
    text = launchboards.table_text(
        "t8b-test",
        {"started_utc": "x", "machine": "m", "checkout_head": "h", "machine_use": "alone", "jobs": 1},
        [summary],
        None,
        Path("/nonexistent/limits.md"),
    )
    assert "| demo | 2 | 10 | 200 | " in text and "(x2, equal)" in text
    assert "not judged yet: no page yet" in text and "not built" not in text
    assert launchboards.problems_of(made_rows(), [summary]) == []
    for letter in "abcdef":
        assert summary["placements"][ENG]["lines"][letter]["status"] in (barlines.PASS, barlines.NA)


def test_line_g_passes_when_the_page_holds_the_tables(tmp_path: Path) -> None:
    summary = launchboards.board_summary(DEMO, FACTS, made_rows(), {})
    made = {"started_utc": "x", "machine": "m", "checkout_head": "h", "machine_use": "alone", "jobs": 1}
    page = tmp_path / "limits.md"
    table = launchboards.table_text("l", made, [summary], None, page)
    page.write_text("# Limits\n\n" + "\n".join(launchboards.table_lines([summary])) + "\n")
    assert (
        barlines.check_page(table, page).status == barlines.MISS
    )  # one table of the two: the other is missing
    both = [
        *launchboards.table_lines([summary]),
        "",
        *barlines.lines_table([summary], launchboards.PLACEMENTS),
    ]
    page.write_text("# Limits\n\n" + "\n".join(both) + "\n")
    assert barlines.check_page(table, page).status == barlines.PASS


def test_page_check_exit_codes(monkeypatch: pytest.MonkeyPatch, tmp_path: Path) -> None:
    monkeypatch.setattr(launchboards, "OUT_DIR", tmp_path)
    (tmp_path / "r").mkdir()
    two = "| Board | A |\n|---|---|\n| x | 1 |\n\n| Board | B |\n|---|---|\n| y | 1 |\n"
    (tmp_path / "r" / "table.md").write_text(two)
    assert launchboards.page_check("r", tmp_path / "none.md") == 2  # no page yet
    page = tmp_path / "limits.md"
    page.write_text(two)
    assert launchboards.page_check("r", page) == 0
    page.write_text(two.replace("| x | 1 |", "| x | 2 |"))
    assert launchboards.page_check("r", page) == 1
    page.write_text("| Board | A |\n|---|---|\n| x | 1 |\n")  # one of the two tables: not equal
    assert launchboards.page_check("r", page) == 1
    (tmp_path / "a").mkdir()
    page.write_text(two)  # equal again: only the label is wrong
    assert launchboards.page_check("r", page) == 0
    assert launchboards.page_check("a/../r", page) == 1  # a table is there, but this is not a label


def test_the_long_route_step_passes_fails_and_is_stopped(tmp_path: Path) -> None:
    ok = aio(launchboards.run_long_route(tmp_path, ["sh", "-c", "echo fine"], 5))
    assert ok["passed"] and not ok["hung"]
    bad = aio(launchboards.run_long_route(tmp_path, ["sh", "-c", "echo bad; exit 3"], 5))
    assert not bad["passed"] and bad["exit_code"] == 3
    stuck = aio(launchboards.run_long_route(tmp_path, ["sleep", "300"], 0.5))
    assert stuck["hung"] and not stuck["passed"]


def test_a_missing_engine_is_an_engine_error(monkeypatch: pytest.MonkeyPatch, tmp_path: Path) -> None:
    monkeypatch.setenv("PERFBOARD_ENGINE", str(tmp_path / "no-engine"))

    async def go() -> None:
        async with launchboards.build_engine(tmp_path, RunStop()):
            pass

    with pytest.raises(EngineError) as raised:
        aio(go())
    assert raised.value.code == "ENGINE_MISSING"


# --- the first run's saved data ---

needs_first_run = pytest.mark.skipif(
    not FIRST_RUN.is_dir(), reason="the first run's files are not on this machine"
)


@needs_first_run
def test_the_first_runs_data_makes_a_table_with_every_line_read() -> None:
    made, summaries = launchboards.summaries_from_folder(FIRST_RUN, barlines.load_baseline())
    # 11 boards and 22 rows in the run; one board, no longer in the set, is left out (B947).
    assert len(summaries) == 10
    text = launchboards.table_text("l1t8-r1", made, summaries, None, Path("/nonexistent/limits.md"))
    assert text.count("\n| ") == 2 * (20 + 1)  # two tables, a header and 20 rows each
    status = {
        (s["board"], p): {k: v["status"] for k, v in s["placements"][p]["lines"].items()}
        for s in summaries
        for p in (ENG, OURS)
        if "placements" in s
    }
    sol = status[("sol-mainboard", ENG)]
    assert sol["a"] == barlines.MISS  # the 2 h 30 min hang, read from the time it took
    assert [s for s, v in status.items() if v["a"] == barlines.MISS] == [
        ("sol-mainboard", ENG), ("sol-mainboard", OURS)
    ]  # fmt: skip
    assert all(v["f"] != barlines.MISS for v in status.values())  # no row is worse than itself
    assert status[("multichannel", ENG)]["c"] == barlines.NOT_YET  # the file has no route answer
    assert status[("multichannel", ENG)]["c_engine"] == barlines.NOT_YET
    assert status[("moteus-r5", OURS)]["c"] == barlines.NA  # the placement was refused
    assert status[("moteus-r5", OURS)]["b"] == barlines.PASS  # both runs refused alike
    # The refused runs of the first run have no placement hash: "nothing moved" can not be shown.
    assert status[("moteus-r5", OURS)]["e"] == barlines.NOT_YET


@needs_first_run
def test_the_baseline_file_is_the_first_runs_data() -> None:
    rows = [json.loads(line) for line in (FIRST_RUN / "runs.jsonl").read_text().splitlines()]
    baseline = barlines.load_baseline()
    assert baseline is not None
    for key, left in baseline.items():
        board, placement = key.split("/")
        good = [r for r in rows if r["board"] == board and r["placement"] == placement and "failed" not in r]
        assert left == (good[0]["unrouted"] if good else None), key


# --- the stop never waits for ever, and the lines survive a board that did not open ---


def test_a_stop_that_never_returns_still_reads_hung(monkeypatch: pytest.MonkeyPatch, tmp_path: Path) -> None:
    monkeypatch.setattr(launchboards, "shipped_row", fake_shipped_row)
    seen: list[StoppableProcess] = []

    @contextlib.asynccontextmanager
    async def starter(board_root: Path, stop: RunStop) -> AsyncIterator[tuple[Any, Callable[[Path], Path]]]:
        process = StoppableProcess(["sleep", "300"], board_root / "engine.log")
        seen.append(process)

        async def never() -> str:
            await asyncio.sleep(3600)
            return "unreachable"

        stop.register(never, process.log_tail)
        try:
            yield StuckEngine(process), lambda path: path
        finally:
            await process.stop(term_wait_s=1)

    record = aio(
        launchboards.one_run(
            starter,
            DEMO,
            tmp_path / "fine.kicad_pcb",
            "as shipped",
            1,
            "",
            0.2,
            kill_limit_s=0.3,
            unwind_s=0.3,
        )
    )
    assert "parts" in record  # the engine answered at once: this run was not stuck
    record = aio(
        launchboards.one_run(
            starter,
            DEMO,
            tmp_path / "hang.kicad_pcb",
            "as shipped",
            1,
            "",
            0.2,
            kill_limit_s=0.3,
            unwind_s=0.3,
        )
    )
    assert "hung" in record and "did not return" in record["hung"]["engine_ended"]
    assert barlines.run_kind(record) == "hung"


def test_tool_calls_of_the_container_end_within_their_limit() -> None:
    started = time.monotonic()
    launchboards._run_tool(["sleep", "20"], 0.3)
    launchboards._run_tool(["no-such-tool-t8b"], 0.3)
    assert time.monotonic() - started < 10


def test_a_board_whose_as_shipped_run_hung_still_has_its_lines() -> None:
    rows = [hung("as shipped", 1, 120.0), *(run(p, n) for p in (ENG, OURS) for n in (1, 2))]
    summary = launchboards.board_summary(DEMO, FACTS, rows, {f"demo/{ENG}": 2, f"demo/{OURS}": 2})
    assert "shipped" not in summary
    lines = summary["placements"][ENG]["lines"]
    assert {key: lines[key]["status"] for key in ("a", "b", "c_engine", "f")} == {
        "a": barlines.PASS, "b": barlines.PASS, "c_engine": barlines.PASS, "f": barlines.PASS,
    }  # fmt: skip
    assert lines["d"]["status"] == barlines.NOT_YET and "did not finish" in lines["d"]["note"]
    assert summary["placements"][OURS]["lines"]["e"]["status"] == barlines.NOT_YET
    measured = launchboards.table_lines([summary])
    assert len(measured) == 2 + 2 and "not opened (hung)" in measured[2]
    text = "\n".join(barlines.lines_table([summary], launchboards.PLACEMENTS))
    assert text.count("\n| demo |") == 2 - 1 + 1  # both rows are there, not a row of dashes
    assert "—" not in text
    assert launchboards.details([summary])  # and the details do not need the shipped run
    assert launchboards.gate_lines([summary])


def test_a_refused_placement_that_moved_the_board_is_a_miss_of_2e() -> None:
    rows = [
        shipped(),
        run(ENG, 1),
        run(ENG, 2),
        refused(1, digest="00" * 32),
        refused(2, digest="00" * 32),
    ]
    summary = launchboards.board_summary(DEMO, FACTS, rows, {})
    assert summary["placements"][OURS]["lines"]["e"]["status"] == barlines.MISS
    assert "demo ours: line 2e misses (e)" in launchboards.problems_of(rows, [summary])
    ok = launchboards.board_summary(DEMO, FACTS, [*rows[:3], refused(1), refused(2)], {})
    assert ok["placements"][OURS]["lines"]["e"]["status"] == barlines.PASS


# --- the first run's file (item 5) ---


def test_the_first_runs_file_has_exactly_the_bars_rows() -> None:
    baseline = barlines.load_baseline()
    wanted = {f"{board.key}/{placement}" for board in all_boards() for placement in launchboards.PLACEMENTS}
    assert baseline is not None and set(baseline) == wanted  # nothing missing, nothing more
    assert launchboards.missing_baseline_rows(baseline, all_boards()) == []
    assert launchboards.missing_baseline_rows(None, all_boards()[:1]) == [
        f"{all_boards()[0].key}/{ENG}",
        f"{all_boards()[0].key}/{OURS}",
    ]
    short = dict(baseline)
    del short["multichannel/ours"]
    assert launchboards.missing_baseline_rows(short, all_boards()) == ["multichannel/ours"]


def test_the_bar_refuses_to_start_without_the_first_runs_file(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    monkeypatch.setattr(launchboards, "OUT_DIR", tmp_path)
    monkeypatch.setattr(barlines, "BASELINE_PATH", tmp_path / "gone.json")
    # A board file that is there, so the run stops at the first run's file, with or without KiCad's demos
    # (B940).
    there = tmp_path / "multichannel.kicad_pcb"
    there.write_text("")
    multichannel = next(board for board in launchboards.board_set() if board.key == "multichannel")
    monkeypatch.setattr(launchboards, "board_set", lambda: [dataclasses.replace(multichannel, path=there)])
    with pytest.raises(SystemExit):
        launchboards.main(["--label", "t8b-x", "--machine", "alone", "--boards", "multichannel"])
    assert "missing or lacks rows" in capsys.readouterr().err
    assert not (tmp_path / "t8b-x").exists()


def test_the_bar_refuses_a_kicad_cli_that_is_not_there(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    monkeypatch.setattr(launchboards, "OUT_DIR", tmp_path)
    with pytest.raises(SystemExit):
        launchboards.main(
            ["--label", "t8b-x", "--machine", "alone", "--boards", "multichannel", "--kicad-cli", "/no/cli"]
        )
    assert not (tmp_path / "t8b-x").exists()


# --- kicad-cli's report in a routed row (item 6) ---

REPORT = {
    "unconnected_items": [
        {
            "items": [
                {"description": "Pad 2 [GND] of C1 on F.Cu"},
                {"description": "Pad 4 [GND] of U1 on F.Cu"},
            ]
        },
        {
            "items": [
                {"description": "Pad 1 [+3V3] of U1 on F.Cu"},
                {"description": "Via [+3V3] on F.Cu - B.Cu"},
            ]
        },
    ]
}


def fake_cli(monkeypatch: pytest.MonkeyPatch, tmp_path: Path, report: dict[str, Any] | None) -> Path:
    script = tmp_path / "fake-cli"
    saved = tmp_path / "report.json"
    if report is not None:
        saved.write_text(json.dumps(report))
    monkeypatch.setenv("SAVED_REPORT", str(saved))
    script.write_text(
        '#!/bin/sh\nwhile [ $# -gt 0 ]; do [ "$1" = "-o" ] && OUT="$2"; shift; done\n'
        '[ -f "$SAVED_REPORT" ] && cp "$SAVED_REPORT" "$OUT"\nexit 0\n'
    )
    script.chmod(0o755)
    return script


def test_a_routed_row_keeps_kicad_clis_report_and_line_c_judges_it(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    record = routed(ENG, cli=fake_cli(monkeypatch, tmp_path, REPORT))
    assert record["cli_unconnected"] == 2 and "kicad_cli" in record["steps_ms"]
    assert record["cli_joints"] == [["+3V3", "U1.1", "copper"], ["GND", "C1.2", "U1.4"]]
    assert barlines.line_c([{**record, "repeat": 1}, {**record, "repeat": 2}]).status == barlines.PASS
    other = {**REPORT, "unconnected_items": [REPORT["unconnected_items"][0]]}  # kicad-cli sees one only
    short = routed(ENG, cli=fake_cli(monkeypatch, tmp_path, other))
    assert barlines.line_c([{**short, "repeat": 1}, {**short, "repeat": 2}]).status == barlines.MISS


def test_a_kicad_cli_that_gives_no_report_is_said_in_the_row(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    record = routed(ENG, cli=fake_cli(monkeypatch, tmp_path, None))
    assert "cli_unconnected" not in record and "wrote no report" in record["cli_failed"]
    assert barlines.line_c([record, {**record, "repeat": 2}]).status == barlines.NOT_YET


def test_without_a_kicad_cli_the_row_says_nothing_of_it() -> None:
    assert "cli_unconnected" not in routed(ENG) and "cli_failed" not in routed(ENG)


def test_the_hung_cell_reads_the_limit_the_run_was_stopped_at() -> None:
    odd = [hung(ENG, 1), hung(ENG, 2)]
    for record in odd:
        record["hung"]["limit_s"] = 100.0  # not the limit run_limit_s gives today
    summary = launchboards.board_summary(DEMO, FACTS, [shipped(), *odd, run(OURS, 1), run(OURS, 2)], {})
    assert "HUNG (stopped at 100 s)" in "\n".join(launchboards.table_lines([summary]))


def test_the_checkouts_commit_is_marked_when_tracked_files_have_changes(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The run's folder names the checkout's commit as the engine does: "-dirty" after it when tracked files
    have changes (B825), and nothing when git can't say."""
    import shutil
    import subprocess

    from perfboard_mcp.engine import repo_root

    def git(*args: str) -> str:
        done = subprocess.run(
            ["git", "-c", "user.name=t", "-c", "user.email=t@example.invalid", *args],
            cwd=tmp_path,
            capture_output=True,
            text=True,
            check=True,
        )
        return done.stdout.strip()

    (tmp_path / "scripts").mkdir()
    shutil.copy(repo_root() / "scripts" / "build-commit.sh", tmp_path / "scripts" / "build-commit.sh")
    (tmp_path / "tracked.txt").write_text("one\n")
    git("init", "-q")
    git("add", "tracked.txt", "scripts")
    git("commit", "-q", "-m", "first")
    monkeypatch.setattr(launchboards, "repo_root", lambda: tmp_path)
    short = git("rev-parse", "--short=8", "HEAD")
    assert launchboards._git_head() == short
    (tmp_path / "tracked.txt").write_text("two\n")
    assert launchboards._git_head() == f"{short}-dirty"
    shutil.rmtree(tmp_path / ".git")
    assert launchboards._git_head() == ""
