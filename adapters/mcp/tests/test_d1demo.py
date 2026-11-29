"""D1's demo (D1-T18): the job files it reads, the DRC counts, the kicad-cli comparison, the page made from
saved results alone, and (with the engine) one cycle on ecc83 with the page's pictures and files. D1c's route
bar (D1c-T2, T2c): the job fields, the decoupling median, the load log, busy threads, runs at the same time,
the medians, the verdict, the table."""

from __future__ import annotations

import asyncio
import base64
import dataclasses
import gzip
import json
import re
from pathlib import Path
from typing import Any

import pytest
from kicad_submodule import needs_kicad
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from d1demo import bartable, demo, kicad_check, page, routebar
from d1demo.boards import BAR_BOARDS, BOARDS, DEMOS, REQUESTS
from d1demo.cycle import (
    CYCLE_STEPS,
    OPEN_LIST_ITEMS,
    ROUTE_BUDGET_MS,
    decoupling_median_mm,
    drc_counts,
    merged,
    placement_job,
    request_bodies,
    route_job,
    run_cycle,
)
from perfboard_mcp.engine import EngineError


def test_each_board_has_one_placement_job_and_one_ahead_of_it_at_most() -> None:
    for board in BAR_BOARDS.values():
        assert len(request_bodies(board.job_requests, "optimize_placement")) == 1
        if board.setup_requests is not None:
            assert len(request_bodies(board.setup_requests, "apply")) == 1  # the heap
    assert [b.key for b in BOARDS.values() if b.is_timed] == ["multichannel"]  # T18 decision 1


@needs_kicad
def test_each_boards_files_are_kicads_demos_that_are_there() -> None:
    for board in BAR_BOARDS.values():
        assert board.reference.is_file() and board.start.is_file()


def test_the_demo_keeps_its_two_boards_and_the_bar_has_one_more() -> None:
    """M7b-T4: kit-dev-coldfire is on the route bar only (the demo page keeps its two boards), and its job
    seeds are held out from Loom."""
    assert list(BOARDS) == ["multichannel", "one-air-max"]
    assert list(BAR_BOARDS) == ["multichannel", "one-air-max", "kit-dev-coldfire"]
    assert all(BAR_BOARDS[key] is board for key, board in BOARDS.items())
    held = [key for key, board in BAR_BOARDS.items() if board.seeds_held_out]
    assert held == ["kit-dev-coldfire"]
    for key, moved in [("kit-dev-coldfire", 157)]:
        board = BAR_BOARDS[key]
        assert board.start == board.reference and board.start_is_routed
        assert board.setup_requests is not None
        (heap,) = request_bodies(board.setup_requests, "apply")
        (job,) = request_bodies(board.job_requests, "optimize_placement")
        assert len(heap["ops"]) == moved and job["move_connectors"], key


def test_drc_counts_keep_errors_apart_and_name_the_capped_types() -> None:
    report = pb.CheckReport(errors=3, warnings=2, capped_types=["clearance"])
    for kind, severity in [("clearance", 3), ("clearance", 3), ("starved_thermal", 3), ("silk_overlap", 2),
                           ("silk_overlap", 2)]:  # fmt: skip
        report.findings.add(type=kind, severity=severity)
    counts = drc_counts(report)
    assert counts["by_type"] == {"clearance": 2, "silk_overlap": 2, "starved_thermal": 1}
    assert list(counts["errors_by_type"].items()) == [("clearance", 2), ("starved_thermal", 1)]  # most first
    assert counts["capped"] == ["clearance"]


def test_the_kicad_cli_check_compares_type_by_type() -> None:
    theirs = {"clearance": 199, "silk_overlap": 5, "track_width": 1, "lib_footprint_mismatch": 3}
    rows = kicad_check.compare(
        {"clearance": 199, "silk_overlap": 4, "lib_footprint_issues": 12}, theirs, capped=["clearance"]
    )
    assert [(r["type"], r["agrees"], r["capped"]) for r in rows] == [
        ("clearance", True, True),  # the same KiCad on both sides stops counting at the same number
        ("silk_overlap", False, False),
        ("track_width", False, False),
    ]  # the library checks the engine skips are left out (B1), and counted apart
    assert kicad_check.left_out(theirs) == {"lib_footprint_mismatch": 3}


def test_job_fields_go_into_the_job_and_keep_the_rest() -> None:
    job = {"intent": "place", "score": {"weights": {"wirelength": 1.0}}, "seeds": 8}
    weights = {"wirelength": 1.0, "decap_distance": 0.5}
    assert merged(job, {"seed": 2, "score": {"weights": {"decap_distance": 0.5}}}) == {
        "intent": "place", "seeds": 8, "seed": 2, "score": {"weights": weights}
    }  # fmt: skip
    assert job == {"intent": "place", "score": {"weights": {"wirelength": 1.0}}, "seeds": 8}  # not changed


def test_each_boards_job_keeps_d1cs_gap_between_parts_unless_the_fields_say_otherwise() -> None:
    for board in BAR_BOARDS.values():
        assert placement_job(board, {}).gap_nm == 1_000_000
        assert placement_job(board, {"gap_nm": 0, "seed": 3}).gap_nm == 0
        assert placement_job(board, {"seed": 3}).seed == 3
    # The request files themselves stay as D1 made them (D1c exit check 5).
    for board in BAR_BOARDS.values():
        (body,) = request_bodies(board.job_requests, "optimize_placement")
        assert "gap_nm" not in body


def test_the_decoupling_median_leaves_the_guesses_out() -> None:
    view = {"pairs": [{"cap": "C1", "loop_mm": 2.0}, {"cap": "C2", "loop_mm": 9.0, "guess": True},
                      {"cap": "C3", "loop_mm": 4.0}, {"cap": "C4", "loop_mm": 5.5}]}  # fmt: skip
    assert decoupling_median_mm(json.dumps(view).encode()) == 4.0
    assert decoupling_median_mm(b'{"pairs": [{"loop_mm": 1.0, "guess": true}]}') is None


def test_the_load_log_writes_the_load_down_while_a_run_goes_on(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(routebar, "LOAD_EVERY_S", 0.01)
    loads = iter([0.5, 1.0, 1.5, 2.0, 2.5, 3.0, 3.5, 4.0, 4.5, 5.0, 5.5, 6.0])

    async def a_run() -> tuple[routebar.LoadLog, int]:
        async with routebar.LoadLog(lambda: next(loads)) as log:
            await asyncio.sleep(0.035)
            during = len(log.samples)
        return log, during

    log, during = asyncio.run(a_run())
    assert log.samples[0] == [0.0, 0.5] and during >= 3  # the start, then every LOAD_EVERY_S
    assert len(log.samples) == during + 1  # and once at the end
    assert [at for at, _ in log.samples] == sorted(at for at, _ in log.samples)
    count = len(log.samples)
    asyncio.run(asyncio.sleep(0.03))
    assert len(log.samples) == count  # stopped with the run


def test_busy_threads_run_while_the_block_runs_and_stop_after_it() -> None:
    with routebar.BusyLoops(2) as busy:
        processes = list(busy._processes)
        assert len(processes) == 2 and all(process.poll() is None for process in processes)
    assert all(process.poll() is not None for process in processes)
    with routebar.BusyLoops(0) as none:
        assert not none._processes


def test_runs_go_at_most_jobs_at_a_time_and_each_result_is_handed_on_as_it_ends() -> None:
    running, most = 0, 0
    ended: list[dict[str, Any]] = []

    def run(name: int, seconds: float) -> Any:
        async def one() -> dict[str, Any]:
            nonlocal running, most
            running += 1
            most = max(most, running)
            await asyncio.sleep(seconds)
            running -= 1
            return {"run": name}

        return one

    work = [run(1, 0.5), run(2, 0.01), run(3, 0.01), run(4, 0.01)]
    asyncio.run(routebar.in_parallel(work, 2, ended.append))
    assert most == 2 and [row["run"] for row in ended] == [2, 3, 4, 1]

    async def fails() -> dict[str, Any]:
        raise RuntimeError("an engine failed")

    stopped: list[bool] = []

    async def long() -> dict[str, Any]:
        try:
            await asyncio.sleep(10)
        except asyncio.CancelledError:
            stopped.append(True)
            raise
        return {}

    with pytest.raises(ExceptionGroup):
        asyncio.run(routebar.in_parallel([long, fails], 2, ended.append))
    assert stopped == [True]  # one run failing stops the others


def test_a_run_the_engine_fails_is_written_down_and_the_others_go_on() -> None:
    async def times_out() -> dict[str, Any]:
        raise EngineError("ROUTER_TIMEOUT", "Freerouting took longer than its budget")

    async def routes() -> dict[str, Any]:
        return {"routed": 1.0}

    failed = asyncio.run(routebar.logged({"kind": "ours", "seed": 2}, times_out))
    assert failed["failed"]["code"] == "ROUTER_TIMEOUT" and failed["failed"]["after_s"] >= 0
    assert failed["seed"] == 2 and failed["loads"] and failed["started_utc"]
    fine = asyncio.run(routebar.logged({"kind": "control", "run": 1}, routes))
    assert fine["routed"] == 1.0 and "failed" not in fine


def _bar_row(
    routed: float, session: str, errors: dict[str, int] | None = None, **more: Any
) -> dict[str, Any]:
    return {"routed": routed, "unrouted": round((1 - routed) * 492), "vias": 130, "track_mm": 4435.4,
            "router_s": 283.0, "session_sha256": session,
            "drc": {"errors_by_type": errors or {}, "by_type": dict(errors or {})},
            "loads": [[0.0, 0.4], [120.0, 1.2]], **more}  # fmt: skip


def _control(routed: float, session: str, run: int = 1) -> dict[str, Any]:
    return _bar_row(routed, session, kind="control", run=run)


def _ours(seed: int, routed: float, errors: dict[str, int] | None = None) -> dict[str, Any]:
    placement = {"hpwl_after_mm": 2429.3, "decoupling_median_mm": 4.1, "search_ms": 8000.0, "seeds_legal": 7,
                 "seeds": 8}  # fmt: skip
    return _bar_row(routed, f"s{seed}", errors, kind="ours", seed=seed, job_fields={}, placement=placement)


def test_the_bar_needs_at_least_one_more_connection_and_no_worse_copper() -> None:
    shipped = _bar_row(1.0, "", {"clearance": 14, "solder_mask_bridge": 11})
    control = [_control(0.9817, "c", run) for run in (1, 2, 3)]  # 9 unrouted
    tie = bartable.verdict(shipped, control, [_ours(1, 0.9776), _ours(2, 0.9817), _ours(3, 0.99)], 3)
    assert tie["bar"] == "not met" and tie["ours_unrouted_median"] == 9  # as many is not enough (decision 7)
    one_more = bartable.verdict(shipped, control, [_ours(1, 0.9776), _ours(2, 0.9837), _ours(3, 0.99)], 3)
    assert one_more["bar"] == "met" and one_more["ours_unrouted_median"] == 8
    assert one_more["control_unrouted_median"] == 9 and one_more["ours_median"] == 0.9837
    worse = bartable.verdict(
        shipped, control, [_ours(1, 0.99, {"clearance": 15}), _ours(2, 0.99), _ours(3, 0.99)], 3
    )
    assert worse["bar"] == "not met" and worse["copper_worse"] == {"seed 1": {"clearance": [15, 14]}}
    edge = bartable.verdict(
        shipped, control, [_ours(1, 0.99), _ours(2, 0.99, {"copper_edge_clearance": 6}), _ours(3, 0.99)], 3
    )
    assert edge["bar"] == "not met" and edge["copper_worse"] == {"seed 2": {"copper_edge_clearance": [6, 0]}}
    even = bartable.verdict(shipped, control[:2], [_ours(1, 0.98), _ours(2, 0.99)], 2)
    assert even["ours_median"] == 0.985 and even["bar"] == "met"  # the median of two is their mean


def test_the_bar_is_not_judged_with_runs_missing_or_two_control_routes() -> None:
    shipped = _bar_row(1.0, "", {"clearance": 14})
    ours = [_ours(1, 0.99), _ours(2, 0.99), _ours(3, 0.99)]
    two = bartable.verdict(shipped, [_control(0.98, "a"), _control(0.99, "b"), _control(0.98, "a")], ours, 3)
    assert two["bar"].startswith("not judged: the control's runs disagree, so Freerouting gave two routes")
    assert two["control_sessions"] == 2
    early = bartable.verdict(shipped, [_control(0.98, "a")] * 3, ours[:1], 3)
    assert early["bar"] == "not judged: 1 of 3 runs of ours, 3 of the control"
    timed_out = {
        "kind": "ours",
        "seed": 2,
        "failed": {"code": "ROUTER_TIMEOUT", "message": "", "after_s": 3600.2},
    }
    failed = bartable.verdict(shipped, [_control(0.98, "a")] * 3, [ours[0], timed_out, ours[2]], 3)
    assert failed["bar"] == "not judged: seed 2 failed; make them again" and failed["failed"] == ["seed 2"]


def test_the_bar_says_whether_every_run_routed_all_with_no_copper_error() -> None:
    shipped = _bar_row(1.0, "", {"clearance": 24})  # multichannel as shipped
    control = [_control(0.975, "c")] * 3
    full = bartable.verdict(shipped, control, [_ours(seed, 1.0) for seed in (1, 2, 3)], 3)
    assert full["bar"] == "met" and full["all_routed_no_copper_errors"]
    some = bartable.verdict(
        shipped, control, [_ours(1, 1.0, {"clearance": 2}), _ours(2, 1.0), _ours(3, 1.0)], 3
    )
    assert some["bar"] == "met" and not some["all_routed_no_copper_errors"]  # within the shipped board's 24


def test_dangling_copper_counts_at_any_severity() -> None:
    shipped = _bar_row(1.0, "", {"clearance": 24})
    control = [_control(0.975, "c")] * 3
    stubs = _ours(1, 1.0)
    stubs["drc"]["by_type"] = {  # all warnings
        "track_dangling": 2,
        "via_dangling": 1,
        "holes_co_located": 3,  # M7-T12j
        "silk_overlap": 3,
    }
    result = bartable.verdict(shipped, control, [stubs, _ours(2, 1.0), _ours(3, 1.0)], 3)
    assert result["copper_worse"] == {
        "seed 1": {"track_dangling": [2, 0], "via_dangling": [1, 0], "holes_co_located": [3, 0]}
    }
    assert result["bar"] == "not met" and not result["all_routed_no_copper_errors"]
    warned = _ours(1, 1.0)
    warned["drc"]["by_type"] = {"silk_overlap": 3}  # other warnings stay out
    assert bartable.verdict(shipped, control, [warned, _ours(2, 1.0), _ours(3, 1.0)], 3)["bar"] == "met"


def _project(folder: Path, severities: dict[str, str]) -> None:
    folder.mkdir()
    settings = {"board": {"design_settings": {"rule_severities": severities}}, "meta": {"version": 3}}
    (folder / "board.kicad_pro").write_text(json.dumps(settings))
    (folder / "board.kicad_pcb").write_text("(kicad_pcb)")


def test_a_board_that_ignores_dangling_copper_is_checked_on_a_copy(tmp_path: Path) -> None:
    _project(
        tmp_path / "ignores", {"track_dangling": "ignore", "via_dangling": "warning", "clearance": "error"}
    )
    board = dataclasses.replace(
        BOARDS["one-air-max"],
        reference=tmp_path / "ignores" / "board.kicad_pcb",
        start=tmp_path / "ignores" / "board.kicad_pcb",
    )
    (tmp_path / "scratch").mkdir()
    checked, turned_on = routebar.with_dangling_checked(board, tmp_path / "scratch")
    assert turned_on == ["track_dangling"]
    assert checked.reference == checked.start == tmp_path / "scratch" / "ignores" / "board.kicad_pcb"
    assert checked.reference.read_text() == "(kicad_pcb)"
    copied = json.loads((tmp_path / "scratch" / "ignores" / "board.kicad_pro").read_text())
    assert copied["board"]["design_settings"]["rule_severities"] == {
        "track_dangling": "warning", "via_dangling": "warning", "clearance": "error"
    }  # fmt: skip
    assert copied["meta"] == {"version": 3}
    original = json.loads((tmp_path / "ignores" / "board.kicad_pro").read_text())
    assert original["board"]["design_settings"]["rule_severities"]["track_dangling"] == "ignore"
    _project(tmp_path / "reports", {"track_dangling": "warning", "via_dangling": "error"})
    reports_path = tmp_path / "reports" / "board.kicad_pcb"
    reports = dataclasses.replace(board, reference=reports_path, start=reports_path)
    assert routebar.with_dangling_checked(reports, tmp_path / "scratch") == (reports, [])


def test_a_saved_control_checked_another_way_is_not_reused(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    _project(tmp_path / "ignores", {"track_dangling": "ignore", "via_dangling": "ignore"})
    board = dataclasses.replace(
        BOARDS["one-air-max"],
        reference=tmp_path / "ignores" / "board.kicad_pcb",
        start=tmp_path / "ignores" / "board.kicad_pcb",
    )
    monkeypatch.setattr(routebar, "OUT_DIR", tmp_path / "out")
    control = routebar.control_folder(board, "loom")
    control.mkdir(parents=True)
    (control / "made.json").write_text(json.dumps({"router": "loom"}))  # made before M7-T12p
    assert routebar.control_checked_otherwise(board, "loom")
    (control / "made.json").write_text(json.dumps({"dangling_turned_on": ["via_dangling", "track_dangling"]}))
    assert not routebar.control_checked_otherwise(board, "loom")
    _project(tmp_path / "defaults", {})  # KiCad's defaults: both types are warnings
    plain = dataclasses.replace(board, reference=tmp_path / "defaults" / "board.kicad_pcb")
    assert routebar.ignored_dangling(plain) == ["track_dangling", "via_dangling"]  # the start's project
    alone = dataclasses.replace(plain, start=plain.reference)
    assert routebar.ignored_dangling(alone) == []


def test_the_bar_table_shows_both_sides_and_the_verdict() -> None:
    made = {"made": "2026-11-02 12:00 UTC", "engine_commit": "abc1234", "engine_dirty": False,
            "demo_dirty": True, "machine": "test", "jobs": 1, "busy": 0}  # fmt: skip
    shipped = _bar_row(1.0, "", {"clearance": 14})
    ours = [_ours(3, 0.99), _ours(1, 0.9776, {"clearance": 10}), _ours(2, 0.9837)]  # as they ended
    control = [_control(0.9817, "cafe0001", run) for run in (2, 3, 1)]
    text = bartable.table("one-air-max", "ours", 3, made, made, shipped, control, ours)
    assert "commit `abc1234` (with adapter changes not committed), 1 run(s) at a time, test." in text
    assert "copper errors clearance 14." in text and "| 1 | 98.2 % | 9 | 130 |" in text
    assert "dangling tracks and vias at any severity (counted since M7-T12p)." in text
    assert "Two holes on one spot count too, at any severity (since M7-T12j)" in text
    assert "These runs came before M7-T12p" in text  # `made` has no dangling_turned_on
    none_on = {**made, "dangling_turned_on": []}
    plain_text = bartable.table("one-air-max", "ours", 3, none_on, none_on, shipped, control, ours)
    assert "project ignores" not in plain_text and "came before" not in plain_text
    turned_on = {**made, "dangling_turned_on": ["track_dangling", "via_dangling"]}
    copy_text = bartable.table("one-air-max", "ours", 3, turned_on, turned_on, shipped, control, ours)
    assert (
        "This board's project ignores track_dangling, via_dangling: the runs are checked on a copy that "
        "reports them as warnings." in copy_text
    )
    seed_1 = "| 1 | 2,429.3 | 4.10 | 8.0 | 7 of 8 | 97.8 % | 11 | 130 | 4,435.4 | clearance 10 |"
    assert seed_1 in text and text.index("| 1 | 2,429.3") < text.index("| 2 | 2,429.3") < text.index(
        "| 3 | 2,"
    )
    assert "| 0.40 / 1.20 | `cafe0001` |" in text
    assert (
        "## Ours: the demo's placement job (no gap between parts), one job seed per run" in text
    )  # D1c-T2's
    gapped = [{**row, "placement": {**row["placement"], "gap_mm": 1.0}} for row in ours]
    gap_text = bartable.table("one-air-max", "ours", 3, made, made, shipped, control, gapped)
    assert "## Ours: the demo's placement job (1 mm between parts), one job seed per run" in gap_text
    medians = (
        "the control 98.2 % (9 unrouted), ours 98.4 % (8 unrouted). "
        "**The bar (at least 1 more connection): met.**"
    )
    assert medians in text
    assert (
        "Same route check: the control's 3 runs give 1 session(s)." in text
        and "from an earlier run" not in text
    )
    busy = bartable.table(
        "one-air-max", "ours", 3, {**made, "jobs": 3, "busy": 8}, made, shipped, control, ours
    )
    assert "3 run(s) at a time, next to 8 busy threads, test." in busy
    jar = bartable.table(
        "one-air-max", "ours", 3, {**made, "freerouting_jar": "fe18562b1ab8"}, made, shipped, control, ours
    )
    assert "commit `abc1234` (with adapter changes not committed), Freerouting `fe18562b`, 1 run(s)" in jar
    older = {**made, "made": "2026-11-01 09:00 UTC", "engine_commit": "0ld0000", "demo_dirty": False}
    again = bartable.table("one-air-max", "gap-05", 3, made, older, shipped, control, ours)
    assert "(from an earlier run: 2026-11-01 09:00 UTC, commit `0ld0000`, 1 run(s) at a time)" in again
    timed_out = {"kind": "ours", "seed": 2, "loads": [[0.0, 0.4]],
                 "failed": {"code": "ROUTER_TIMEOUT", "message": "", "after_s": 3600.2}}  # fmt: skip
    failed = bartable.table("one-air-max", "ours", 3, made, made, shipped, control, [ours[0], timed_out])
    assert "| 2 | | | | | failed: ROUTER_TIMEOUT after 3,600 s | | | | | | 0.40 / 0.40 | — |" in failed
    old_row = {**_control(0.9817, "cafe0001"), "load_gate": 2.15}  # D1c-T2's runs had a quiet gate
    del old_row["run"]
    assert "| 0.40 / 1.20 |" in bartable.table("one-air-max", "ours", 3, made, made, shipped, [old_row], ours)


def test_the_bar_shows_the_engines_own_stacked_via_count_when_the_run_has_it() -> None:
    """M7b-T4 (B363): a route report's `stacked_vias` goes into the run's row and the Vias cell, 0 too; a run
    made before the engine counted them shows the via count alone."""
    route = {"completion": 0.98, "stacked_vias": 0}
    assert demo.route_row("control", {"vias": 130}, {}, route)["stacked_vias"] == 0
    assert "stacked_vias" not in demo.route_row("control", {"vias": 130}, {}, {"completion": 0.98})
    made = {"made": "2026-11-15 12:00 UTC", "engine_commit": "abc1234", "engine_dirty": False,
            "demo_dirty": False, "machine": "test"}  # fmt: skip
    shipped = _bar_row(1.0, "")
    control = [{**_control(0.9817, "cafe0001", 1), "stacked_vias": 2}, _control(0.9817, "cafe0001", 2)]
    text = bartable.table("one-air-max", "ours", 3, made, made, shipped, control, [], ours_planned=False)
    assert "| 1 | 98.2 % | 9 | 130 (2 stacked) | 4,435.4 |" in text
    assert "| 2 | 98.2 % | 9 | 130 | 4,435.4 |" in text
    assert "The engine's own count, on every board and for every router, is under Vias" in text


def _loom(row: dict[str, Any], tracks: str) -> dict[str, Any]:
    stages = {"export": 1.6, "router": 6612.0, "import": 405.0, "refill": 310.0}
    return {**row, "session_sha256": "", "tracks_sha256": tracks, "stages_ms": stages, "step_ms": 7021.3}


def test_a_loom_table_shows_the_whole_step_its_stages_and_the_track_list() -> None:
    """M7-T6: --router loom. The control's runs are Loom's too; the time is Loom's whole step, then its
    stages; two runs agree when their track lists do."""
    made = {"made": "2026-11-07 12:00 UTC", "engine_commit": "abc1234", "engine_dirty": False,
            "demo_dirty": False, "machine": "test", "jobs": 1, "busy": 0, "router": "loom",
            "freerouting_jar": "fe18562b1ab8"}  # fmt: skip
    shipped = _bar_row(1.0, "", {"clearance": 24})
    control = [_loom(_control(0.79, "", run), "beef0001") for run in (1, 2)]
    ours = [_loom(_ours(1, 0.9), "f00d0001")]
    text = bartable.table("multichannel", "loom", 1, made, made, shipped, control, ours)
    assert "## The control: the engineer's placement, routed by Loom" in text
    head = (
        "| Loom (s) | Copy / draw (s) / import (refill) (s) "
        "| Loom: first + passes + fallback (tries); left; refused by our check |"
    )
    assert head + " Load (start / peak) | Tracks |" in text
    # M7b-T9: a run made before Loom's counts came over gRPC says n/a in their cell.
    assert (
        "| 7.0 | 1.6 ms / 6.6 / 0.41 (0.31) | n/a; left n/a; refused n/a | 0.40 / 1.20 | `beef0001` |" in text
    )
    assert "Freerouting `" not in text  # the jar made no Loom number
    assert "Same route check: the control's 2 runs give 1 track list(s)." in text
    rules = [line for line in text.splitlines() if line.startswith("|---")]
    heads = [line for line in text.splitlines() if line.startswith("| Run ") or line.startswith("| Seed ")]
    assert [rule.count("|") for rule in rules] == [head.count("|") for head in heads] == [12, 16]
    timed_out = {"kind": "ours", "seed": 1, "loads": [[0.0, 0.4]],
                 "failed": {"code": "ROUTER_TIMEOUT", "message": "", "after_s": 3600.2}}  # fmt: skip
    failed = bartable.table("multichannel", "loom", 1, made, made, shipped, control, [timed_out])
    assert "| 1 | | | | | failed: ROUTER_TIMEOUT after 3,600 s | | | | | | | | 0.40 / 0.40 | — |" in failed
    # M7b-T9: Loom's own counts (protobuf's JSON leaves the zeros out); its count of what is left is KiCad's.
    counted = {"drawn_first_pass": 474, "drawn_in_passes": 17, "fallback_tries": 1, "failed": 2}
    rows = [{**control[0], "unrouted": 2, "loom": counted}, {**control[0], "unrouted": 3, "loom": counted}]
    with_counts = bartable.table("multichannel", "loom", 1, made, made, shipped, rows, ours)
    assert "| 474 + 17 + 0 (1 try); left 2; refused 0 |" in with_counts
    assert "| 474 + 17 + 0 (1 try); left 2, NOT KiCad's 3; refused 0 |" in with_counts
    two = bartable.verdict(shipped, [control[0], _loom(control[1], "beef0002")], ours, 1, "loom")
    assert two["bar"] == "not judged: the control's runs disagree, so Loom gave two routes for one board"


def test_a_loom_control_and_loom_runs_have_their_own_folders() -> None:
    board = BOARDS["multichannel"]
    assert routebar.control_folder(board, "freerouting").name == "control"
    assert routebar.control_folder(board, "loom").name == "control-loom"
    assert (routebar.default_label("freerouting"), routebar.default_label("loom")) == ("ours", "loom")


def test_control_only_routes_the_engineers_placement_and_no_seed(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """M7b-T4: --control-only runs the control and the board as shipped, never the placement job, and touches
    no file of seeds (the count sheet reads them). The table has no block of ours, and made.json names the
    engine and its own commit."""
    checkout = {"made": "2026-11-12 12:00 UTC", "engine_commit": "abc1234", "engine_dirty": False,
                "demo_dirty": False, "machine": "test"}  # fmt: skip
    routed: list[int] = []

    class NoEngine:
        def __init__(self, _root: Path) -> None:
            pass

        async def __aenter__(self) -> None:
            return None

        async def __aexit__(self, *_: object) -> None:
            pass

    async def shipped(*_: Any, **__: Any) -> dict[str, Any]:
        return _bar_row(1.0, "")

    async def control(
        _board: Any, run: int, _router: str, _budget_ms: int, _open_list: bool
    ) -> dict[str, Any]:
        routed.append(run)
        return _loom(_control(0.98, "", run), "beef0001")

    async def seed(*_: Any) -> dict[str, Any]:
        raise AssertionError("a job seed was placed and routed")

    async def binary_commits(_board: Any) -> dict[str, str]:
        return {"engine_commit": "feed123", "kicad_commit": "cafe456"}

    monkeypatch.setattr(routebar, "OUT_DIR", tmp_path)
    monkeypatch.setattr(routebar, "provenance", lambda: checkout)
    monkeypatch.setattr(routebar, "engine_commit", binary_commits)
    monkeypatch.setattr(routebar, "default_engine_binary", lambda: Path("/kept/perfboard-engine"))
    monkeypatch.setattr(routebar, "FreshEngine", NoEngine)
    monkeypatch.setattr(routebar, "reference_row", shipped)
    monkeypatch.setattr(routebar, "control_run", control)
    monkeypatch.setattr(routebar, "our_run", seed)
    board = BAR_BOARDS["kit-dev-coldfire"]
    older = '{"kind": "ours", "seed": 1}\n'
    (tmp_path / "kit-dev-coldfire" / "loom").mkdir(parents=True)
    (tmp_path / "kit-dev-coldfire" / "loom" / "runs.jsonl").write_text(older)  # seeds of an earlier run
    run = routebar._run_bar(
        board, 3, {}, "loom", control=True, ours=False, jobs=2, busy=0, router="loom", turned_on=[]
    )
    table_path = asyncio.run(run)
    assert sorted(routed) == [1, 2, 3]
    assert (
        tmp_path / "kit-dev-coldfire" / "loom" / "runs.jsonl"
    ).read_text() == older  # the seeds file is left alone
    assert len((tmp_path / "kit-dev-coldfire" / "control-loom" / "runs.jsonl").read_text().splitlines()) == 3
    text = table_path.read_text()
    assert "Same route check: the control's 3 runs give 1 track list(s)." in text
    assert "## Ours" not in text and "Every run of ours" not in text and "The bar" not in text
    assert "No runs of ours were asked for." in text
    assert (
        "commit `feed123` of the engine `/kept/perfboard-engine` (the checkout's HEAD is `abc1234`)" in text
    )
    for made_path in (
        tmp_path / "kit-dev-coldfire" / "control-loom" / "made.json",
        tmp_path / "kit-dev-coldfire" / "loom" / "made.json",
    ):
        saved = json.loads(made_path.read_text())
        assert saved["engine_commit"] == "feed123" and saved["kicad_commit"] == "cafe456"
        assert saved["engine_path"] == "/kept/perfboard-engine" and saved["checkout_head"] == "abc1234"


def test_a_saved_made_json_without_the_engines_own_keys_is_still_read() -> None:
    """Folders made before M7b-T4 have no engine_path or checkout_head: the table says what it says."""
    old = {"made": "2026-11-02 12:00 UTC", "engine_commit": "abc1234", "engine_dirty": False,
           "demo_dirty": False, "machine": "test", "jobs": 1, "busy": 0}  # fmt: skip
    new = {**old, "engine_commit": "feed123", "engine_path": "/kept/perfboard-engine",
           "checkout_head": "feed123"}  # fmt: skip
    shipped = _bar_row(1.0, "")
    text = bartable.table(
        "one-air-max", "ours", 1, new, old, shipped, [_control(0.98, "a")], [_ours(1, 0.99)]
    )
    assert "commit `feed123` of the engine `/kept/perfboard-engine`, 1 run(s)" in text  # HEAD is the same
    assert "from an earlier run: 2026-11-02 12:00 UTC, commit `abc1234`, 1 run(s) at a time)" in text


def test_a_table_with_no_runs_of_ours_asked_for_has_no_ours_block_and_no_yes_no_line() -> None:
    made = {"made": "2026-11-12 12:00 UTC", "engine_commit": "abc1234", "engine_dirty": False,
            "demo_dirty": False, "machine": "test", "router": "loom"}  # fmt: skip
    shipped = _bar_row(1.0, "")
    control = [_loom(_control(0.98, "", run), "beef0001") for run in (1, 2)]
    text = bartable.table("kit-dev-coldfire", "loom", 3, made, made, shipped, control, [], ours_planned=False)
    assert "## Ours" not in text and "Every run of ours" not in text and "The bar" not in text
    assert "**Median:** the control 98.0 %" in text
    waiting = bartable.table(
        "kit-dev-coldfire", "loom", 3, made, made, shipped, control, []
    )  # a normal run, none yet
    assert "## Ours" in waiting and "Every run of ours 100 % routed with 0 copper errors: no." in waiting


_NIGHT_MADE = {"made": "2026-11-17 12:00 UTC", "engine_commit": "abc1234", "engine_dirty": False,
               "demo_dirty": False, "machine": "test", "jobs": 4, "busy": 0}  # fmt: skip


def _asked_of_run_bar(monkeypatch: pytest.MonkeyPatch, tmp_path: Path) -> list[dict[str, Any]]:
    """Swaps run_bar for a stub that notes what it was asked (the keywords, and `runs`); the notes."""
    asked: list[dict[str, Any]] = []
    table = tmp_path / "table.md"
    table.write_text("a table\n")

    async def fake_bar(board: Any, runs: int, job_fields: Any, label: str, **how: Any) -> Path:
        asked.append({"runs": runs, "label": label, **how})
        return table

    monkeypatch.setattr(routebar, "run_bar", fake_bar)
    return asked


def test_the_route_bar_takes_a_stop_and_a_control_count_and_keeps_the_old_values_without_them(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    asked = _asked_of_run_bar(monkeypatch, tmp_path)
    assert routebar.main(["one-air-max"]) == 0
    assert (asked[0]["runs"], asked[0]["control_runs"]) == (3, None)  # the control follows --runs, as before
    assert asked[0]["route_budget_ms"] == ROUTE_BUDGET_MS == 2 * 60 * 60 * 1000
    args = ["kit-dev-coldfire", "--runs", "3", "--control-runs", "1", "--budget-min", "360", "--jobs", "4"]
    assert routebar.main([*args, "--label", "fr-night"]) == 0
    night = asked[1]
    assert (night["runs"], night["control_runs"], night["jobs"], night["router"]) == (3, 1, 4, "freerouting")
    assert night["route_budget_ms"] == 360 * 60 * 1000 and night["control"] and night["ours"]
    assert night["label"] == "fr-night"
    assert routebar.main(["one-air-max", "--runs", "2", "--control-runs", "5", "--budget-min", "1440"]) == 0
    assert asked[2]["control_runs"] == 5 and asked[2]["route_budget_ms"] == 24 * 60 * 60 * 1000
    assert routebar.main(["one-air-max", "--budget-min", "1"]) == 0 and asked[3]["route_budget_ms"] == 60_000
    # --control-only: the control's runs only; --control-runs sets how many, and none given keeps --runs.
    assert routebar.main(["kit-dev-coldfire", "--control-only", "--control-runs", "2"]) == 0
    assert (asked[4]["ours"], asked[4]["control_runs"], asked[4]["runs"]) == (False, 2, 3)
    assert routebar.main(["kit-dev-coldfire", "--control-only", "--runs", "4"]) == 0
    assert (asked[5]["ours"], asked[5]["control_runs"], asked[5]["runs"]) == (False, None, 4)


@pytest.mark.parametrize(
    "bad",
    [
        ["--budget-min", "0"],
        ["--budget-min", "1441"],
        ["--budget-min", "-5"],
        ["--budget-min", "soon"],
        ["--control-runs", "0"],
        ["--control-runs", "-1"],
        ["--control-runs", "1", "--no-control"],
    ],
)
def test_the_route_bar_refuses_a_stop_or_control_count_out_of_bounds_and_a_count_with_no_control(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path, bad: list[str]
) -> None:
    asked = _asked_of_run_bar(monkeypatch, tmp_path)
    with pytest.raises(SystemExit) as stopped:
        routebar.main(["one-air-max", *bad])
    assert stopped.value.code == 2 and not asked  # refused before any run


def test_the_route_job_carries_the_route_budget_and_the_default_stays_two_hours() -> None:
    branch = pb.BranchRef(session_id="s", branch_id="b")
    assert route_job(branch, "route it", "freerouting").time_budget_ms == 7_200_000
    job = route_job(branch, "route it", "loom", None, 360 * 60 * 1000)
    assert job.time_budget_ms == 21_600_000 and job.router == "loom" and job.clear_existing
    assert not job.HasField("loom_fallback")


def test_the_control_route_gets_the_budget_too() -> None:
    """reference_row puts its budget in the route job (no engine: the stub engine's route ends in an error,
    which is raised)."""
    jobs: list[pb.RouteJob] = []

    class Stub:
        async def open_session(self, board: Path) -> pb.SessionInfo:
            return pb.SessionInfo(session_id="s", main_branch_id="b")

        def route(self, job: pb.RouteJob) -> Any:
            jobs.append(job)

            async def events() -> Any:
                yield pb.JobEvent(error=pb.ErrorInfo(code="STOPPED", message="stub"))

            return events()

        async def close_session(self, session_id: str) -> None:
            pass

    async def run(**more: Any) -> None:
        with pytest.raises(EngineError):
            await demo.reference_row(Stub(), BOARDS["one-air-max"], control=True, **more)  # type: ignore[arg-type]

    asyncio.run(run())
    asyncio.run(run(route_budget_ms=21_600_000))
    assert [job.time_budget_ms for job in jobs] == [ROUTE_BUDGET_MS, 21_600_000]


def test_the_bar_runs_the_control_as_often_as_asked_with_the_budget_and_writes_both_down(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    checkout = {"made": "2026-11-17 12:00 UTC", "engine_commit": "abc1234", "engine_dirty": False,
                "demo_dirty": False, "machine": "test"}  # fmt: skip
    controls: list[tuple[int, int]] = []
    seeds: list[tuple[int, int]] = []

    class NoEngine:
        def __init__(self, _root: Path) -> None:
            pass

        async def __aenter__(self) -> None:
            return None

        async def __aexit__(self, *_: object) -> None:
            pass

    async def shipped(*_: Any, **__: Any) -> dict[str, Any]:
        return _bar_row(1.0, "")

    async def control(
        _board: Any, run: int, _router: str, budget_ms: int, _open_list: bool
    ) -> dict[str, Any]:
        controls.append((run, budget_ms))
        return _control(0.98, "c", run)

    async def seed(
        _board: Any, seed: int, _fields: Any, _router: str, budget_ms: int, _open_list: bool
    ) -> dict[str, Any]:
        seeds.append((seed, budget_ms))
        return _ours(seed, 0.99)

    async def binary_commits(_board: Any) -> dict[str, str]:
        return {"engine_commit": "feed123", "kicad_commit": "cafe456"}

    monkeypatch.setattr(routebar, "OUT_DIR", tmp_path)
    monkeypatch.setattr(routebar, "provenance", lambda: checkout)
    monkeypatch.setattr(routebar, "engine_commit", binary_commits)
    monkeypatch.setattr(routebar, "default_engine_binary", lambda: Path("/kept/perfboard-engine"))
    monkeypatch.setattr(routebar, "FreshEngine", NoEngine)
    monkeypatch.setattr(routebar, "reference_row", shipped)
    monkeypatch.setattr(routebar, "control_run", control)
    monkeypatch.setattr(routebar, "our_run", seed)
    board = BAR_BOARDS["one-air-max"]
    folder = tmp_path / "one-air-max"
    run = routebar._run_bar(
        board, 3, {}, "fr-night", control=True, ours=True, jobs=4, busy=0, router="freerouting",
        turned_on=[], control_runs=1, route_budget_ms=360 * 60 * 1000,
    )  # fmt: skip
    text = asyncio.run(run).read_text()
    assert controls == [(1, 21_600_000)] and sorted(seeds) == [(n, 21_600_000) for n in (1, 2, 3)]
    made = json.loads((folder / "control" / "made.json").read_text())
    assert made["route_budget_ms"] == 21_600_000 and made["control_runs"] == 1
    assert "Each route's safety stop: 360 minutes." in text
    assert "Same route check: one control run, nothing to compare." in text
    # No --control-runs: the control follows runs, and the usual stop is not said.
    controls.clear()
    seeds.clear()
    plain = routebar._run_bar(
        board, 3, {}, "plain", control=True, ours=True, jobs=1, busy=0, router="freerouting", turned_on=[]
    )
    text = asyncio.run(plain).read_text()
    assert [run for run, _ in controls] == [1, 2, 3]
    assert {ms for _, ms in controls + seeds} == {ROUTE_BUDGET_MS}
    assert json.loads((folder / "control" / "made.json").read_text())["control_runs"] == 3
    assert "safety stop" not in text
    # --no-control: none made now.
    controls.clear()
    kept = routebar._run_bar(
        board, 3, {}, "plain", control=False, ours=True, jobs=1, busy=0, router="freerouting", turned_on=[]
    )
    asyncio.run(kept)
    assert controls == [] and json.loads((folder / "plain" / "made.json").read_text())["control_runs"] == 0


_OPEN_VIEW = {
    "unrouted": [
        {"a": "C22.1", "b": "R25.2", "len_mm": 111.785, "net": "GND"},
        {"a": "U1.4", "b": "U3.7", "len_mm": 20.5, "net": "VCC"},
    ],
    "more": 148,
    "count": 150,
}


class _CycleEngine:
    """An engine that answers a whole cycle (and a control route) with empty results and notes each call's
    name, the unrouted view's request with it."""

    def __init__(self) -> None:
        self.calls: list[str] = []
        self.unrouted: list[pb.QueryRequest] = []

    async def open_session(self, board: Path) -> pb.SessionInfo:
        self.calls.append("open_session")
        return pb.SessionInfo(session_id="s", main_branch_id="b")

    def _job(self, name: str) -> Any:
        self.calls.append(name)

        async def events() -> Any:
            done = pb.JobDone(apply_result=pb.ApplyResult(committed=True))
            yield pb.JobEvent(done=done)

        return events()

    def place(self, job: pb.PlacementJob) -> Any:
        return self._job("place")

    def route(self, job: pb.RouteJob) -> Any:
        return self._job("route")

    async def query(self, request: pb.QueryRequest) -> pb.QueryResponse:
        if request.unrouted:
            self.calls.append("query_unrouted")
            self.unrouted.append(request)
            return pb.QueryResponse(items_json=json.dumps(_OPEN_VIEW).encode())
        self.calls.append("query_decoupling")
        return pb.QueryResponse(items_json=b'{"pairs": []}')

    async def run_drc(self, branch: pb.BranchRef, max_findings_per_type: int = 0) -> pb.CheckReport:
        self.calls.append("run_drc")
        return pb.CheckReport()

    async def render(self, request: pb.RenderRequest) -> pb.RenderResponse:
        self.calls.append("render")
        return pb.RenderResponse(image=b"<svg/>")

    async def close_session(self, session_id: str) -> None:
        self.calls.append("close_session")


_CONTROL_CALLS = ["open_session", "route", "run_drc", "close_session"]
_CYCLE_CALLS = ["open_session", "place", "query_decoupling", "route", "run_drc", "render", "render"]


def test_the_open_list_cap_is_far_above_a_board_and_far_below_the_engines_message_limit() -> None:
    assert 10_000 <= OPEN_LIST_ITEMS <= 1_000_000  # about 80 bytes each: 8 MB of the engine's 64 MiB


def test_the_control_row_holds_the_open_list_only_when_asked_and_asks_after_the_drc() -> None:
    async def row(**more: Any) -> tuple[dict[str, Any], _CycleEngine]:
        engine = _CycleEngine()
        done = await demo.reference_row(engine, BOARDS["one-air-max"], control=True, **more)  # type: ignore[arg-type]
        return done, engine

    plain, quiet = asyncio.run(row())
    assert "open_connections" not in plain and quiet.calls == _CONTROL_CALLS and not quiet.unrouted
    asked, engine = asyncio.run(row(open_list=True))
    assert engine.calls == ["open_session", "route", "run_drc", "query_unrouted", "close_session"]
    assert asked["open_connections"] == _OPEN_VIEW  # as the engine gave it: `more` stays
    (request,) = engine.unrouted
    assert request.max_items == OPEN_LIST_ITEMS and request.branch.session_id == "s"
    assert request.branch.branch_id == "b"
    assert {key: value for key, value in asked.items() if key != "open_connections"} == plain


def test_the_cycle_holds_the_open_list_only_when_asked_and_asks_after_the_drc() -> None:
    board = dataclasses.replace(BOARDS["one-air-max"], setup_requests=None)

    async def cycle(**more: Any) -> tuple[Any, _CycleEngine]:
        engine = _CycleEngine()
        return await run_cycle(engine, board, for_page=False, **more), engine  # type: ignore[arg-type]

    plain, quiet = asyncio.run(cycle())
    assert plain.open_connections is None and not quiet.unrouted
    assert quiet.calls == [*_CYCLE_CALLS, "close_session"]
    assert list(plain.steps_ms) == list(CYCLE_STEPS) and "open_list" not in plain.extra_ms
    asked, engine = asyncio.run(cycle(open_list=True))
    drc = engine.calls.index("run_drc")
    assert engine.calls[drc + 1] == "query_unrouted"  # right after the DRC, before the pictures
    assert [call for call in engine.calls if call != "query_unrouted"] == [*_CYCLE_CALLS, "close_session"]
    assert asked.open_connections == _OPEN_VIEW and engine.unrouted[0].max_items == OPEN_LIST_ITEMS
    # The query's time is kept out of the steps.
    assert list(asked.steps_ms) == list(CYCLE_STEPS) and "open_list" in asked.extra_ms


def test_a_run_of_ours_and_a_control_run_carry_the_open_list_through_a_fresh_engine(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    engines: list[_CycleEngine] = []

    class Fresh:
        def __init__(self, _root: Path) -> None:
            self.engine = _CycleEngine()
            engines.append(self.engine)

        async def __aenter__(self) -> _CycleEngine:
            return self.engine

        async def __aexit__(self, *_: object) -> None:
            pass

    monkeypatch.setattr(routebar, "FreshEngine", Fresh)
    board = dataclasses.replace(BAR_BOARDS["one-air-max"], setup_requests=None)
    control = asyncio.run(routebar.control_run(board, 1, "loom", 60_000, True))
    plain_control = asyncio.run(routebar.control_run(board, 2, "loom"))
    ours = asyncio.run(routebar.our_run(board, 1, {}, "loom", 60_000, True))
    plain_ours = asyncio.run(routebar.our_run(board, 2, {}))
    assert control["open_connections"] == ours["open_connections"] == _OPEN_VIEW
    assert "open_connections" not in plain_control and "open_connections" not in plain_ours
    assert [bool(engine.unrouted) for engine in engines] == [True, False, True, False]


def test_the_route_bar_takes_open_list_and_it_is_off_without_it(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    asked = _asked_of_run_bar(monkeypatch, tmp_path)
    assert routebar.main(["one-air-max"]) == 0
    assert asked[0]["open_list"] is False
    assert routebar.main(["one-air-max", "--open-list", "--control-only", "--control-runs", "1"]) == 0
    assert asked[1]["open_list"] is True and asked[1]["ours"] is False and asked[1]["control_runs"] == 1


def test_made_json_says_open_list_only_when_it_was_asked_for(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    checkout = {"made": "2026-11-17 12:00 UTC", "engine_commit": "abc1234", "engine_dirty": False,
                "demo_dirty": False, "machine": "test"}  # fmt: skip
    asked: list[bool] = []

    class NoEngine:
        def __init__(self, _root: Path) -> None:
            pass

        async def __aenter__(self) -> None:
            return None

        async def __aexit__(self, *_: object) -> None:
            pass

    async def shipped(*_: Any, **__: Any) -> dict[str, Any]:
        return _bar_row(1.0, "")

    async def control(
        _board: Any, run: int, _router: str, _budget_ms: int, open_list: bool
    ) -> dict[str, Any]:
        asked.append(open_list)
        return _control(0.98, "c", run)

    async def seed(
        _board: Any, seed: int, _fields: Any, _router: str, _budget_ms: int, open_list: bool
    ) -> dict[str, Any]:
        asked.append(open_list)
        return _ours(seed, 0.99)

    async def binary_commits(_board: Any) -> dict[str, str]:
        return {"engine_commit": "feed123", "kicad_commit": "cafe456"}

    monkeypatch.setattr(routebar, "OUT_DIR", tmp_path)
    monkeypatch.setattr(routebar, "provenance", lambda: checkout)
    monkeypatch.setattr(routebar, "engine_commit", binary_commits)
    monkeypatch.setattr(routebar, "default_engine_binary", lambda: Path("/kept/perfboard-engine"))
    monkeypatch.setattr(routebar, "FreshEngine", NoEngine)
    monkeypatch.setattr(routebar, "reference_row", shipped)
    monkeypatch.setattr(routebar, "control_run", control)
    monkeypatch.setattr(routebar, "our_run", seed)
    board = BAR_BOARDS["one-air-max"]
    folder = tmp_path / "one-air-max"

    def made(label: str, **more: Any) -> tuple[dict[str, Any], dict[str, Any], str]:
        run = routebar._run_bar(
            board, 2, {}, label, control=True, ours=True, jobs=1, busy=0, router="freerouting",
            turned_on=[], **more,
        )  # fmt: skip
        text = asyncio.run(run).read_text()
        ours = json.loads((folder / label / "made.json").read_text())
        return ours, json.loads((folder / "control" / "made.json").read_text()), text

    plain_ours, plain_control, plain_text = made("plain")
    assert "open_list" not in plain_ours and "open_list" not in plain_control
    assert asked == [False] * 4
    asked.clear()
    listed_ours, listed_control, listed_text = made("listed", open_list=True)
    assert listed_ours["open_list"] is True and listed_control["open_list"] is True
    assert asked == [True] * 4  # the control's two runs and our two seeds
    assert {k: v for k, v in listed_ours.items() if k != "open_list"} == plain_ours
    assert listed_text == plain_text.replace("plain", "listed")  # the table does not change (but its label)


def test_the_bar_table_text_is_the_same_for_the_usual_stop_and_says_another_in_one_line() -> None:
    shipped = _bar_row(1.0, "", {"clearance": 14})
    ours = [_ours(seed, 0.99) for seed in (1, 2, 3)]
    control = [_control(0.9817, "cafe0001", 1)]
    plain = bartable.table("one-air-max", "ours", 3, _NIGHT_MADE, _NIGHT_MADE, shipped, control, ours)
    usual = {**_NIGHT_MADE, "route_budget_ms": ROUTE_BUDGET_MS, "control_runs": 1}
    assert bartable.table("one-air-max", "ours", 3, usual, usual, shipped, control, ours) == plain
    assert "safety stop" not in plain
    night = {**_NIGHT_MADE, "route_budget_ms": 360 * 60 * 1000, "control_runs": 1}
    text = bartable.table("one-air-max", "ours", 3, night, night, shipped, control, ours)
    assert "Each route's safety stop: 360 minutes.\n" in text
    assert text.replace("Each route's safety stop: 360 minutes.\n\n", "") == plain  # nothing else moved
    # The control kept from an earlier run, made with the usual stop: both are said.
    mixed = bartable.table("one-air-max", "ours", 3, night, _NIGHT_MADE, shipped, control, ours)
    assert "Each route's safety stop: 360 minutes for ours, 120 minutes for the control." in mixed


def test_the_bar_table_is_right_with_one_control_run_and_three_seeds() -> None:
    shipped = _bar_row(1.0, "")
    night = {**_NIGHT_MADE, "route_budget_ms": 360 * 60 * 1000, "control_runs": 1}
    control = [_control(0.9817, "cafe0001", 1)]  # 9 unrouted
    ours = [_ours(seed, 0.9837) for seed in (1, 2, 3)]  # 8 unrouted
    text = bartable.table("kit-dev-coldfire", "fr-night", 3, night, night, shipped, control, ours)
    assert text.count("| 1 | 98.2 % |") == 1 and "| 2 | 98.2 % |" not in text  # one control row
    assert [f"| {seed} | 2,429.3 |" in text for seed in (1, 2, 3)] == [True] * 3
    assert "The bar (at least 1 more connection): met." in text
    assert "Same route check: one control run, nothing to compare." in text
    early = bartable.table("kit-dev-coldfire", "fr-night", 3, night, night, shipped, control, ours[:2])
    assert "not judged: 2 of 3 runs of ours, 1 of the control" in early
    many = [_control(0.9817, "cafe0001", run) for run in (1, 2, 3, 4)]  # more control runs than seeds
    text = bartable.table("kit-dev-coldfire", "fr-night", 3, night, night, shipped, many, ours)
    assert "the control's 4 runs give 1 session(s)." in text and "met." in text


def test_loom_is_refused_a_held_out_boards_seeds(capsys: pytest.CaptureFixture[str]) -> None:
    """M7b's count-run rule, point 7: kit-dev-coldfire's seeds are held out from Loom; --control-only lets it
    route the engineer's placement alone."""
    with pytest.raises(SystemExit):
        routebar.main(["kit-dev-coldfire", "--router", "loom"])
    assert "kit-dev-coldfire's job seeds are held out from Loom" in capsys.readouterr().err
    with pytest.raises(SystemExit):
        routebar.main(["kit-dev-coldfire", "--router", "loom", "--control-only", "--no-control"])
    assert "--control-only with --no-control leaves nothing to run" in capsys.readouterr().err


def test_loom_control_only_is_accepted_on_a_held_out_board_and_freerouting_may_use_its_seeds(
    monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str], tmp_path: Path
) -> None:
    """The refusal is for Loom on the seeds only (M7b's point 7): --router loom --control-only is allowed, and
    Freerouting is still allowed on a held-out board's seeds."""
    asked: list[dict[str, Any]] = []
    table = tmp_path / "table.md"
    table.write_text("a table\n")

    async def fake_bar(board: Any, runs: int, job_fields: Any, label: str, **how: Any) -> Path:
        asked.append({"board": board.key, "label": label, **how})
        return table

    monkeypatch.setattr(routebar, "run_bar", fake_bar)
    assert BAR_BOARDS["kit-dev-coldfire"].seeds_held_out
    assert routebar.main(["kit-dev-coldfire", "--router", "loom", "--control-only"]) == 0
    assert routebar.main(["kit-dev-coldfire"]) == 0  # Freerouting, with its seeds
    assert routebar.main(["kit-dev-coldfire", "--router", "freerouting", "--runs", "2"]) == 0
    assert [(ask["router"], ask["ours"], ask["label"]) for ask in asked] == [
        ("loom", False, "loom"),
        ("freerouting", True, "ours"),
        ("freerouting", True, "ours"),
    ]
    assert "a table" in capsys.readouterr().out


def test_an_engine_that_names_no_commit_is_refused_and_a_header_is_found_where_it_is(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """The journal's first line holds the header; a missing or empty commit is refused, not printed as
    `unknown`."""
    header = {"engine_commit": "feed123", "kicad_commit": "cafe456", "board_path": "x"}
    assert demo._find_header({"a": 1, "b": {"c": [], "header": header}}) == header
    assert demo._find_header({"nothing": "here"}) == {}

    def fake_engine_with(first_line: str) -> type:
        class Engine:
            async def open_session(self, _path: Path) -> Any:
                return pb.SessionInfo(session_id="s")

            async def journal(self, _session: str) -> bytes:
                return first_line.encode() + b"\n{}\n"

            async def close_session(self, _session: str) -> None:
                pass

        class Fresh:
            def __init__(self, _root: Path) -> None:
                pass

            async def __aenter__(self) -> Engine:
                return Engine()

            async def __aexit__(self, *_: object) -> None:
                pass

        return Fresh

    board = BAR_BOARDS["multichannel"]
    monkeypatch.setattr(demo, "FreshEngine", fake_engine_with(json.dumps({"header": header})))
    assert asyncio.run(demo.engine_commit(board)) == {"engine_commit": "feed123", "kicad_commit": "cafe456"}
    for bad in (
        {"header": {**header, "engine_commit": ""}},
        {"header": {"engine_commit": "unknown", "kicad_commit": "cafe456"}},
        {"header": {"engine_commit": "feed123"}},
        {"nothing": 1},
    ):
        monkeypatch.setattr(demo, "FreshEngine", fake_engine_with(json.dumps(bad)))
        with pytest.raises(demo.EngineCommitError, match="journal header has no"):
            asyncio.run(demo.engine_commit(board))


def test_a_bad_job_is_refused_before_any_engine_starts() -> None:
    board = BOARDS["one-air-max"]
    assert routebar.job_error(board, {"score": {"weights": {"decap_distance": 0.5}}}) is None
    assert "without `seed`" in str(routebar.job_error(board, {"seed": 4}))
    assert "without `seed`" in str(routebar.job_error(board, [1, 2]))
    assert "doesn't make a placement job" in str(routebar.job_error(board, {"no_such_field": 1}))


def _svg(colour: str) -> bytes:
    svg = f'<svg xmlns="http://www.w3.org/2000/svg" width="10" height="10"><rect fill="{colour}"/></svg>'
    return svg.encode()


def _results() -> dict[str, Any]:
    drc = {"errors": 0, "warnings": 1, "by_type": {"silk_overlap": 1}, "errors_by_type": {}, "capped": []}
    rows = [
        {"label": "reference: as shipped", "unrouted": 0, "track_mm": 1959.3, "vias": 29, "drc": drc},
        {"label": "ours: perfboard's placement, routed by Freerouting", "unrouted": 0, "track_mm": 2426.1,
         "vias": 58, "routed": 1.0, "router_s": 16.3, "drc": drc},
    ]  # fmt: skip
    placement = {"parts_placed": 19, "legal": True, "hpwl_before_mm": 3000.0, "hpwl_after_mm": 2100.0,
                 "search_ms": 700.0, "gap_mm": 1.0}  # fmt: skip
    runs = [{"wall_s": wall, "load_1m": 0.5} for wall in (17.0, 16.9, 17.2)]
    timing = {"runs": runs, "runs_s": [17.0, 16.9, 17.2], "median_s": 17.0, "target_s": 60.0,
              "steps_ms": dict.fromkeys(CYCLE_STEPS, 1000.0)}  # fmt: skip
    board = {
        "title": "multichannel mixer",
        "credit": "KiCad's multichannel mixer demo",
        "start_is_routed": False,
        "rows": rows,
        "placement": placement,
        "page_run_ms": {},
        "extra_ms": {},
        "router": "freerouting 2.5.0",
        "files": ["m-perfboard.kicad_pcb", "m-perfboard.kicad_pro"],
        "kicad_check": kicad_check.compare({"silk_overlap": 1}, {"silk_overlap": 1}, []),
        "kicad_cli_left_out": {"lib_footprint_issues": 114},
        "timing": timing,
    }
    provenance = {
        "made": "2026-11-01 12:00 UTC",
        "engine_commit": "abc1234",
        "engine_dirty": False,
        "demo_dirty": False,
        "kicad_commit": "b1d58a59",
        "patches": ["0001-perfboard-engine-hook.patch"],
        "machine": "x86_64",
    }
    return {"provenance": provenance, "boards": {"multichannel": board}}


def test_the_page_is_made_from_the_results_alone() -> None:
    pictures = {"multichannel": {name: _svg(name) for name, _ in page.PICTURES}}
    head, body = page.page_parts(_results(), pictures)
    assert head.startswith(f"<title>{page.TITLE}</title>")
    assert '<meta name="claude:viewport-fit-sides" content="cover">' in head
    anchors = ('id="multichannel"', 'id="head-to-head"', 'id="reproduce"', "17.0 s", "within", "abc1234",
               "CC BY-SA 4.0", "lib_footprint_issues 114", "silk_overlap 1", "10.99",
               "in 0.7 s, keeping 1.0 mm between parts for tracks and vias: wire")  # fmt: skip
    for anchor in anchors:
        assert anchor in body, anchor
    assert "fonts.googleapis.com" not in head  # the committed page loads nothing
    packed = re.findall(r'data-svg-gz="([^"]+)"', body)
    assert [gzip.decompress(base64.b64decode(p)) for p in packed] == [_svg(n) for n, _ in page.PICTURES]
    whole = page.full_page(head, body)
    assert whole.startswith("<!doctype html>") and whole.rstrip().endswith("</html>")
    assert "fonts.googleapis.com" not in whole
    published = page.artifact_page(head, body)
    assert (
        published.startswith("<title>") and "fonts.googleapis.com" in published
    )  # the tool adds the doctype


def test_the_page_is_not_made_without_the_pictures(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(demo, "BUILD_DIR", tmp_path)
    with pytest.raises(demo.MissingPicturesError, match="multichannel-before"):
        demo.kept_pictures([name for name, _ in page.PICTURES])


def test_the_saved_files_get_a_new_name_and_no_view_settings(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(demo, "PAGE_DIR", tmp_path)
    board = BOARDS["multichannel"]
    project = (
        b'{\n  "meta": {\n    "filename": "multichannel_mixer-unrouted.kicad_pro",\n    "version": 4\n  }\n}'
    )
    files = {"multichannel_mixer-unrouted.kicad_pcb": b"(kicad_pcb)",
             "multichannel_mixer-unrouted.kicad_pro": project,
             "multichannel_mixer-unrouted.kicad_prl": b"{}"}  # fmt: skip
    folder = demo.save_files(board, files)
    assert sorted(path.name for path in folder.iterdir()) == [
        "multichannel_mixer-perfboard.kicad_pcb",
        "multichannel_mixer-perfboard.kicad_pro",
    ]
    assert (
        b'"filename": "multichannel_mixer-perfboard.kicad_pro"'
        in (folder / board.saved_stem).with_suffix(".kicad_pro").read_bytes()
    )


def test_the_head_to_head_table_comes_from_the_research_note() -> None:
    rows = page.head_to_head_rows()
    assert rows[0][1:] == ["multichannel full", "multichannel plain", "One-Air-Max full", "One-Air-Max plain"]
    assert len(rows) > 1 and all(len(row) == 5 for row in rows)


@pytest.mark.engine
def test_a_cycle_on_ecc83_gives_every_step_and_the_pages_pictures_and_files() -> None:
    board = dataclasses.replace(
        BOARDS["multichannel"], key="ecc83", reference=DEMOS / "ecc83" / "ecc83-pp.kicad_pcb",
        start=DEMOS / "ecc83" / "ecc83-pp.kicad_pcb", setup_requests=REQUESTS / "ecc83-scramble.jsonl",
        job_requests=REQUESTS / "ecc83-scramble.jsonl",
    )  # fmt: skip

    async def one() -> Any:
        async with demo.FreshEngine(board.start.parent) as engine:
            return await run_cycle(engine, board, for_page=True)

    cycle = asyncio.run(one())
    assert list(cycle.steps_ms) == list(CYCLE_STEPS) and cycle.wall_ms >= sum(cycle.steps_ms.values()) - 1.0
    assert set(cycle.extra_ms) == {"setup", "picture_before", "picture_placed", "decoupling", "export"}
    assert set(cycle.pictures) == {"before", "placed", "routed", "ground"}
    assert all(svg.startswith(b"<?xml") or b"<svg" in svg[:400] for svg in cycle.pictures.values())
    assert "ecc83-pp.kicad_pcb" in cycle.files and "ecc83-pp.kicad_pro" in cycle.files
    assert cycle.route["completion"] == 1.0 and cycle.placement["legal"]
