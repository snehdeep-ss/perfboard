"""The honest route answer (L1-R1) with a fake engine: route_board's "left" is KiCad's count after the route
and no other number in the answer reads as "left"; each connection left open is named (net, end to end),
power and ground first, the first 20, then where all of them are; Loom's own count says what its plan did not
draw; one line points to check_drc for what is wrong. Each sentence is checked on the boards it must stay true
on: nothing left, only signal, only power, a net with a pour and one with none, more than 20 left, Loom's
count not KiCad's, a route refused, tracks kept, a list that can't be read, long names."""

from __future__ import annotations

import json
import re
from collections.abc import AsyncIterator, Sequence
from pathlib import Path
from typing import Any, ClassVar

import pytest
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import answers, tools
from perfboard_mcp.engine import EngineError
from perfboard_mcp.tools import Workbench

pytestmark = pytest.mark.anyio

BOARD = "kit/kit.kicad_pcb"
# The engine's net roles (the decoupling view's rails): GND and +3.3V by name, VREF by its pour alone.
RAILS = [
    {"net": "+3.3V", "role": "power", "why": "its name, +3.3V, is a power name"},
    {"net": "GND", "role": "ground", "why": "its name, GND, is a ground name"},
    {"net": "VREF", "role": "unknown", "why": "a copper zone is on it, but nothing names its role"},
]
POUR_HINT = (
    "if this net has its own pour on another layer, add a via from the pin to that pour in KiCad (never to "
    "another net's pour); if not, draw the track by hand; a fine-pitch pin may need a thinner track than its "
    "net class asks for"
)


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


def connection(net: str, index: int, length_mm: float = 2.5) -> dict[str, Any]:
    """One item of the unrouted view, as the engine writes it."""
    return {"a": f"U1.{index}", "b": f"C{index}.1", "len_mm": length_mm, "net": net}


class FakeEngine:
    """The engine calls route_board makes: the route job (its JobDone as the test sets it), then the unrouted
    and decoupling views of the board after it."""

    # Set by `routed` before each route: the route's result, the board's unrouted list after it, and the view
    # whose read fails ("" for none).
    done: ClassVar[pb.JobDone] = pb.JobDone()
    unrouted: ClassVar[list[dict[str, Any]]] = []
    failing_view: ClassVar[str] = ""

    def __init__(self, address: str) -> None:
        self.views: list[str] = []

    async def open_session(self, board: Path) -> pb.SessionInfo:
        return pb.SessionInfo(session_id="s", main_branch_id="main")

    async def close_session(self, session_id: str) -> None:
        pass

    async def close(self) -> None:
        pass

    async def run_drc(self, branch: pb.BranchRef, max_findings_per_type: int = 0) -> pb.CheckReport:
        return pb.CheckReport()

    async def query(self, request: pb.QueryRequest) -> pb.QueryResponse:
        kind = request.WhichOneof("q") or ""
        self.views.append(kind)
        if kind == FakeEngine.failing_view:
            raise EngineError("UNAVAILABLE", "the engine went away")
        view: dict[str, Any] = {"footprints": [{"ref": "U1", "at": [10, 20], "rot": 0}]}
        if kind == "unrouted":
            shown = FakeEngine.unrouted[: request.max_items]
            view = {"unrouted": shown, "count": len(FakeEngine.unrouted)}
        elif kind == "decoupling":
            view = {"rails": RAILS[: request.max_items], "pairs": [], "unpaired": []}
        return pb.QueryResponse(summary=kind, items_json=json.dumps(view).encode())

    async def route(self, job: pb.RouteJob) -> AsyncIterator[pb.JobEvent]:
        yield pb.JobEvent(done=FakeEngine.done)


def report(
    left: int, loom: pb.LoomCounts | None = None, before: int = 548, connections: int = 538
) -> pb.JobDone:
    """A committed route: `left` by KiCad's count after it, `before` before it."""
    done = pb.JobDone(summary=f"routed: 93.1 % of {connections} connections, {left} unrouted (was {before})")
    done.apply_result.CopyFrom(
        pb.ApplyResult(committed=True, new_revision=1, metrics=pb.DesignMetrics(unrouted_connections=left))
    )
    done.route_report.CopyFrom(
        pb.RouteReport(
            router="loom 2.0" if loom is not None else "freerouting 2.5.0",
            connections=connections,
            unrouted_before=before,
            unrouted_after=left,
            completion=max(0, connections - left) / connections,
            router_ms=204_300.0,
        )
    )
    if loom is not None:
        done.route_report.loom.CopyFrom(loom)
    return done


def routed(
    left: int, open_list: Sequence[dict[str, Any]], loom: pb.LoomCounts | None = None, **more: int
) -> None:
    """The fake's next route (see `report`), with `open_list` in KiCad's unrouted list after it."""
    FakeEngine.done = report(left, loom, **more)
    FakeEngine.unrouted = list(open_list)
    FakeEngine.failing_view = ""


@pytest.fixture
async def bench(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> AsyncIterator[Workbench]:
    monkeypatch.setattr(tools, "Engine", FakeEngine)
    board = tmp_path / BOARD
    board.parent.mkdir()
    board.write_bytes(b'(kicad_pcb\n\t(version 20241229)\n\t(generator "pcbnew")\n)\n')
    workbench = Workbench(tmp_path, Path("no-engine"), "fake")
    await workbench.open_board(BOARD)
    yield workbench
    await workbench.shutdown()


async def route(bench: Workbench, existing_tracks: str = "clear") -> str:
    async def no_progress(done: float, total: float, what: str) -> None:
        del done, total, what

    return await bench.route_board(existing_tracks, 0, "", no_progress)


# A number that reads as what is left: after "left" or "unrouted" (a colon or a word between), or before them.
_LEFT_NUMBER = re.compile(r"\b(?:left|unrouted)\b:? (\d+)|(\d+) (?:connections )?(?:left|unrouted)\b")


def left_numbers(text: str) -> set[int]:
    return {int(first or second) for first, second in _LEFT_NUMBER.findall(text)}


def named(text: str) -> list[str]:
    return [line for line in text.splitlines() if line.startswith("- ")]


LEFT_37 = (
    "left: 37 connections (KiCad's count after the route, its pours refilled), power and ground first, then "
    "the longest:"
)


async def test_kicads_37_is_the_only_left_and_looms_50_says_what_its_plan_did_not_draw(
    bench: Workbench,
) -> None:
    """kit-dev-coldfire's case (B419): KiCad's count 37 after the refill, Loom's own 50."""
    routed(37, [connection("GND", k) for k in range(37)], pb.LoomCounts(drawn_first_pass=451, failed=50))
    text = await route(bench)
    lines = text.splitlines()
    assert lines[:3] == [
        "routed with perfboard's in-house router in 204.3 s: 501 of 538 connections joined (93.1 %); "
        "tracks 0 mm, vias 0",
        "revision 1: routed; unrouted 37, ratsnest 0 mm, tracks 0 mm, vias 0",
        LEFT_37,
    ]
    assert left_numbers(text) == {37}
    assert "548" not in text  # the count before the route is not said: it read as a second "left"
    assert (
        "the router's own count: first pass 451, passes 0; its plan did not draw 50 (KiCad's count above is "
        "what is left); its own check threw away 0 paths" in lines
    )
    assert re.findall(r"\b50\b", text) == ["50"]


async def test_joined_never_goes_below_zero(bench: Workbench) -> None:
    """KiCad's ratsnest can count more open connections than the report's connections (548 of 538)."""
    routed(548, [], connections=538, before=600)
    text = await route(bench)
    assert text.startswith("routed with Freerouting in 204.3 s: 0 of 538 connections joined (0.0 %)")


async def test_with_tracks_kept_it_says_what_this_route_joined(bench: Workbench) -> None:
    routed(37, [connection("GND", k) for k in range(37)], before=48)
    lines = (await route(bench, "keep")).splitlines()
    assert lines[1] == "of these, this route joined 11; the others were joined by the board's own tracks"
    assert left_numbers("\n".join(lines)) == {37}
    routed(37, [connection("GND", k) for k in range(37)], before=30)  # more open after: floored
    assert "of these, this route joined 0;" in await route(bench, "keep")
    routed(37, [connection("GND", k) for k in range(37)], before=48)
    assert "of these, this route joined" not in await route(bench, "clear")  # all joined by this route


async def test_25_open_names_the_first_20_then_where_the_rest_are(bench: Workbench) -> None:
    routed(25, [connection("SDA", k, 30 - k) for k in range(25)])
    lines = (await route(bench)).splitlines()
    assert "signal (25): draw these by hand in KiCad" in lines
    assert named("\n".join(lines)) == [f"- SDA: U1.{k} to C{k}.1 ({30 - k:g} mm)" for k in range(20)]
    after = lines.index(f"- SDA: U1.19 to C19.1 ({30 - 19:g} mm)")
    assert lines[after + 1 : after + 3] == [
        "5 more not named here: SDA 5",
        "show_unrouted lists them, the longest first, as many as fit in one answer; show_net NET lists one "
        "net's open connections",
    ]


async def test_power_and_ground_come_first_with_the_pour_rule_then_pour_nets_then_signal(
    bench: Workbench,
) -> None:
    """The view sorts by length: here a signal is longest, yet power and ground are named first."""
    routed(
        4,
        [
            connection("SDA", 1, 40),
            connection("VREF", 2, 30),
            connection("GND", 3, 9),
            connection("+3.3V", 4, 1),
        ],
    )
    lines = (await route(bench)).splitlines()
    start = lines.index(f"power and ground (2): {POUR_HINT}")
    assert lines[start - 1].endswith(", power and ground first, then the longest:")
    assert lines[start : start + 8] == [
        f"power and ground (2): {POUR_HINT}",
        "- GND: U1.3 to C3.1 (9 mm)",
        "- +3.3V: U1.4 to C4.1 (1 mm)",
        f"other nets with a copper pour (1): {POUR_HINT}",
        "- VREF: U1.2 to C2.1 (30 mm)",
        "signal (1): draw these by hand in KiCad",
        "- SDA: U1.1 to C1.1 (40 mm)",
        answers.WRONG_LINE,
    ]


async def test_the_first_20_are_power_before_any_signal(bench: Workbench) -> None:
    routed(22, [connection("SDA", k, 50) for k in range(20)] + [connection("GND", 90), connection("GND", 91)])
    text = await route(bench)
    assert named(text)[:2] == ["- GND: U1.90 to C90.1 (2.5 mm)", "- GND: U1.91 to C91.1 (2.5 mm)"]
    assert len(named(text)) == 20
    assert "power and ground (2):" in text
    assert "signal (20): draw these by hand in KiCad" in text
    assert "2 more not named here: SDA 2" in text.splitlines()


async def test_only_signal_left_gets_no_pour_words(bench: Workbench) -> None:
    """A net with no pour (a signal) is never told about pours."""
    routed(2, [connection("SDA", 1), connection("SCL", 2)])
    text = await route(bench)
    assert "signal (2): draw these by hand in KiCad" in text.splitlines()
    assert "own pour" not in text
    assert "power and ground (" not in text
    assert "show_unrouted lists them" not in text  # all of them named already


async def test_only_power_left_gets_the_pour_rule_as_a_rule_not_a_fact(bench: Workbench) -> None:
    """The engine doesn't say where a power net's pours are (B660): the via is said with its "if", and only
    to the net's own pour, so it stays true for a power net with no pour, or beside another net's plane."""
    routed(2, [connection("GND", 1), connection("+3.3V", 2)])
    text = await route(bench)
    assert f"power and ground (2): {POUR_HINT}" in text.splitlines()
    assert "signal (" not in text
    assert "other nets with a copper pour" not in text


async def test_nothing_left_says_so_plainly_and_still_points_to_check_drc(bench: Workbench) -> None:
    routed(0, [], pb.LoomCounts(drawn_first_pass=538))
    lines = (await route(bench)).splitlines()
    assert lines[2:4] == [
        "left: 0 connections (KiCad's count after the route, its pours refilled): every connection is joined",
        answers.WRONG_LINE,
    ]
    assert not named("\n".join(lines))
    assert left_numbers("\n".join(lines)) == {0}


async def test_a_list_that_differs_from_the_count_is_said(bench: Workbench) -> None:
    routed(3, [connection("SDA", 1)])
    text = await route(bench)
    assert "note: KiCad's list below holds 1; show_unrouted is the one to trust" in text.splitlines()


async def test_a_list_that_can_not_be_read_still_gives_the_count_and_the_revision(bench: Workbench) -> None:
    """The route stands (a new revision), so a failed read of the list is said, not raised."""
    routed(37, [connection("GND", 1)])
    FakeEngine.failing_view = "decoupling"  # the second of the two reads
    lines = (await route(bench)).splitlines()
    assert lines[1].startswith("revision 1: routed")
    assert lines[2:4] == [
        "left: 37 connections (KiCad's count after the route, its pours refilled)",
        "the list of open connections could not be read: show_unrouted lists them",
    ]
    assert "note: KiCad's list" not in "\n".join(lines)


async def test_freeroutings_route_gets_the_same_left_and_no_loom_line(bench: Workbench) -> None:
    routed(1, [connection("SDA", 1)])
    text = await route(bench)
    assert text.startswith("routed with Freerouting in 204.3 s: 537 of 538 connections joined")
    assert "own count" not in text
    assert left_numbers(text) == {1}


async def test_a_route_refused_starts_with_nothing_changed_and_names_nothing(bench: Workbench) -> None:
    routed(37, [connection("GND", 1)], pb.LoomCounts(failed=50))
    FakeEngine.done.apply_result.CopyFrom(
        pb.ApplyResult(transaction_error=pb.ErrorInfo(code="ROUTE_NOT_TAKEN", message="a check failed"))
    )
    FakeEngine.done.summary = (
        "not taken in (ROUTE_NOT_TAKEN): 93.1 % of 538 connections, 37 unrouted (was 548)"
    )
    with pytest.raises(EngineError) as refused:
        await route(bench)
    assert refused.value.code == "ROUTE_NOT_TAKEN"
    text = refused.value.message
    assert text.splitlines()[:2] == [
        "nothing changed: ROUTE_NOT_TAKEN: a check failed",
        "the route that was not taken would have left 37 (KiCad's count)",
    ]
    assert "unrouted" not in text and "548" not in text
    assert left_numbers(text) == {37}
    assert "its plan did not draw 50 (KiCad's count above is what it would have left)" in text
    assert not named(text)
    engine = bench._engine
    assert isinstance(engine, FakeEngine)
    assert "unrouted" not in engine.views  # the board is as it was: nothing is looked up


def _long_answer(open_count: int, net: str) -> str:
    """A Loom route with `open_count` open on `net`, and long router lines."""
    still_open = answers.open_connections(
        {"unrouted": [connection(net, k) for k in range(open_count)]}, {"rails": RAILS}
    )
    done = report(open_count, pb.LoomCounts(failed=open_count, not_tried=3))
    done.route_report.loom.cross_check.CopyFrom(pb.LoomCrossCheck(error="x" * 300))
    done.route_report.rules_left_to_drc.extend(f"rule_with_a_long_name_{k:02}" for k in range(10))
    done.route_report.nets_not_tried.extend(f"/sheet/subsheet/{'N' * 50}_{k:02}" for k in range(20))
    done.route_report.may_have_hit_time_limit = True
    done.route_report.rip_up_cut_short = True
    return answers.route_summary(done, answers.existing_tracks("keep", False), still_open)


def test_long_names_get_fewer_named_and_the_answer_is_never_cut() -> None:
    """20 connections on a net of 70 characters, with the longest other lines: fewer are named, it says so,
    and nothing is cut (the revision line, needed for undo, among them)."""
    text = _long_answer(20, "/power_supply_section/regulator_block/" + "X" * 32)
    assert len(text.encode()) <= answers.MAX_ANSWER_BYTES
    assert "cut to 4 KB" not in text
    shown = len(named(text))
    assert 0 < shown < 20
    assert f"the first {shown} named:" in text
    assert f"{20 - shown} more not named here:" in text
    assert "revision 1: routed" in text
    assert text.splitlines()[-1].startswith("the time budget cut the router's passes short")


def test_100_open_stay_under_4_kb() -> None:
    text = _long_answer(100, "GND")
    assert len(text.encode()) <= answers.MAX_ANSWER_BYTES
    assert "cut to 4 KB" not in text
    # Every router line is at its longest here (B687: the router's public name is longer than "Loom", so a
    # few of the 20 names make room); the answer says how many it named and how many it did not.
    shown = len(named(text))
    assert 15 <= shown <= 20
    assert f"{100 - shown} more not named here: GND {100 - shown}" in text
