"""check_physics (M5-T19): the engine's physics estimates as one answer, on made-up Analyze answers in the
engine's own words (physics_examples.py), and the tool around it with a fake engine. Each rule of the answer
is pinned here: each check's summary first, then its findings, then what it is and what it can't know (never
left out, whatever the cap takes); the 4 KB cap; stale fills said first, with how to refill; nets with no
current named "not checked"; "covered by its own copper: not judged" said as that; a stand-in called one; a
heuristic called one; no sentence that calls the board right or a finding a must-fix; the kinds not built
never offered; a check that doesn't fit beside the others named, with none of its numbers. The real board's
answer is test_check_physics_engine.py's."""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Any

import physics_examples as ex
import pytest
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import answers, calculators, tools
from perfboard_mcp.calculators import Cited, Source
from perfboard_mcp.engine import EngineError, repo_root
from perfboard_mcp.server import build_server
from perfboard_mcp.tools import NetCurrent, Workbench

pytestmark = pytest.mark.anyio

SOURCE_CHECKS = repo_root() / "src" / "perfboard" / "calc" / "InputChecks.cpp"

ALL = ["power_loops", "return_path", "too_thin"]
# Words no answer may hold: a verdict on the board, or an order to fix it (the hard rules of the task).
VERDICTS = re.compile(
    r"\b(board is (fine|ok|good|right|clean|safe)|no problems?|passe[sd]|must (be )?fix(ed)?|"
    r"needs? (to be )?fix(ed|ing)?|is fine|looks good|all good)\b",
    re.IGNORECASE,
)


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


def lines_of(text: str) -> list[str]:
    return text.split("\n")


def index_of(text: str, start: str) -> int:
    found = [k for k, line in enumerate(lines_of(text)) if line.startswith(start)]
    assert found, (start, text)
    return found[0]


def brief_line(report: pb.AnalysisReport) -> str:
    return (
        f"  an estimate, not a measurement: {report.limits_brief} (the full list of what it can't know, its "
        "rules of thumb and sources: check_physics with details true)"
    )


def report_of(made: pb.AnalyzeResult, check: str) -> pb.AnalysisReport:
    return next(one for one in made.reports if one.kind == answers.PHYSICS_CHECKS[check])


def test_each_check_says_its_summary_then_its_findings_then_its_brief_limits() -> None:
    made = ex.result(ex.power_loops(), ex.return_path(), ex.too_thin())
    for check in ALL:
        text = answers.physics_answer(made, [check])
        report = report_of(made, check)
        assert index_of(text, report.summary) < index_of(text, "- ") < index_of(text, "  an estimate, not a")
        assert brief_line(report) in lines_of(text)
        assert "  what it can't know:" not in text  # the full list only with details
        assert text.startswith(
            "check_physics at revision 0, the whole board: estimates from the board's geometry"
        )


def test_with_details_each_check_says_what_it_is_and_every_line_it_cant_know() -> None:
    made = ex.result(ex.power_loops(), ex.return_path(), ex.too_thin())
    for check in ALL:
        text = answers.physics_answer(made, [check], details=True)
        report = report_of(made, check)
        assert index_of(text, report.summary) < index_of(text, "- ") < index_of(text, "  what it is: ")
        assert f"  what it is: {report.estimate}" in lines_of(text)
        for line in report.cant_know:  # the engine's words, word for word
            assert f"  * {line}" in lines_of(text), (check, line)
    # Asked for, its rules of thumb and sources come before more findings, even with many findings.
    crowded = ex.result(ex.return_path(gaps=150))
    many = answers.physics_answer(crowded, ["return_path"], details=True)
    assert "  sources: " in many and "  heuristics (our own rules, no source behind them): " in many
    assert "- off-plane gap: USB_D-" in many


def test_the_default_answer_keeps_every_check_with_its_brief_line_and_shares_the_room() -> None:
    crowded = ex.result(ex.power_loops(decoupling=200), ex.return_path(gaps=150), ex.too_thin())
    for asked in (["power_loops"], ["return_path"], ["power_loops", "return_path"], ALL):
        text = answers.physics_answer(crowded, asked)
        assert len(text.encode()) <= answers.MAX_ANSWER_BYTES, asked
        assert "cut to 4 KB" not in text  # fitted, never cut
        for check in asked:  # never left out for room: its summary and brief line are always there
            report = report_of(crowded, check)
            assert report.summary in text and brief_line(report) in lines_of(text), (asked, check)
    every = answers.physics_answer(crowded, ALL)
    assert "- U5 (BQ25672)" in every and "- off-plane gap: USB_D-" in every and "- PWR on F.Cu" in every
    more = re.findall(r"^  \.\.\. (\d+) more: ask for this check alone", every, re.MULTILINE)
    assert len(more) >= 2 and all(int(count) > 0 for count in more)
    # A check whose first finding can't fit beside the others is still there, and says so in one line.
    huge = ex.too_thin()
    for width_check in huge.too_thin.checks:
        width_check.why = "a long reason " * 200
    squeezed = answers.physics_answer(ex.result(ex.power_loops(), ex.return_path(), huge), ALL)
    assert report_of(ex.result(huge), "too_thin").summary in squeezed and brief_line(huge) in lines_of(
        squeezed
    )
    assert (
        "  ... 5 findings, none shown here (no room): ask for this check alone with the same currents"
        in lines_of(squeezed)
    )
    # Asked alone, a check gets the whole room: more of its findings than beside the others.
    alone = answers.physics_answer(crowded, ["return_path"])
    assert alone.count("\n- ") > every.count("\n- off-plane gap")


def test_the_more_line_says_how_to_see_the_rest_alone_or_beside_others() -> None:
    crowded = ex.result(ex.power_loops(decoupling=200), ex.return_path(gaps=150), ex.too_thin())
    beside = lines_of(answers.physics_answer(crowded, ["power_loops", "return_path"]))
    assert any(
        re.fullmatch(
            r"  \.\.\. \d+ more: ask for this check alone, or a scope \(parts, nets or region_mm\)", line
        )
        for line in beside
    )
    alone = lines_of(answers.physics_answer(crowded, ["return_path"]))
    assert any(
        re.fullmatch(r"  \.\.\. \d+ more: ask for a scope \(parts, nets or region_mm\)", line)
        for line in alone
    )
    assert not any("this check alone" in line for line in alone)
    # Too thin beside others: with the same currents.
    many = ex.too_thin()
    many.too_thin.checks.extend([many.too_thin.checks[0]] * 30)
    thin_beside = answers.physics_answer(ex.result(ex.power_loops(), many), ["power_loops", "too_thin"])
    assert "more: ask for this check alone with the same currents, or a scope" in thin_beside
    # None shown: the same two forms.
    huge = ex.too_thin()
    for width_check in huge.too_thin.checks:
        width_check.why = "a long reason " * 400
    huge.too_thin.ClearField("switch_nodes")
    lonely = lines_of(answers.physics_answer(ex.result(huge), ["too_thin"]))
    assert "  ... 4 findings, none shown here (no room): ask for a scope (parts, nets or region_mm)" in lonely


def test_hot_loops_come_longest_first_and_no_long_loop_hides_under_more() -> None:
    made = ex.power_loops(decoupling=0)
    made.power_loops.hot_loops[1].loop.length_nm = ex.nm(9.0)  # U2, after U5 in refdes order, now the longest
    text = answers.physics_answer(ex.result(made), ["power_loops"])
    assert index_of(text, "- U2 (TPS62902)") < index_of(text, "- U5 (BQ25672)")
    assert (
        "hot loops (found by pin names, a heuristic), then decoupling loops, each the longest first" in text
    )


def test_long_name_lists_never_cut_a_checks_brief_line() -> None:
    names = [f"/a_long_hierarchical_sheet_name/net_number_{k:02d}" for k in range(20)]
    thin = ex.too_thin(names)
    thin.too_thin.given_not_on_board[:] = [f"NOT_ON_BOARD_{name}" for name in names]
    thin.too_thin.given_with_no_tracks[:] = [f"NO_TRACKS_{name}" for name in names]
    text = answers.physics_answer(ex.result(ex.power_loops(), ex.return_path(), thin), ALL)
    assert "cut to 4 KB" not in text
    assert lines_of(text)[-1] == brief_line(thin)
    assert "and 12 more" in text


def test_with_details_the_full_limits_fit_or_the_check_is_named_with_none_of_its_numbers() -> None:
    made = ex.result(ex.power_loops(), ex.return_path(), ex.too_thin())
    text = answers.physics_answer(made, ALL, details=True)
    assert len(text.encode()) <= answers.MAX_ANSWER_BYTES
    assert lines_of(text)[-1] == (
        "too thin: its details don't fit beside the others in 4 KB: call check_physics with checks "
        '["too_thin"] and details true and the same currents'
    )
    assert "PWR" not in text and "1 too thin" not in text and "Brooks" not in text
    for check in ("power_loops", "return_path"):
        assert all(line in text for line in report_of(made, check).cant_know), check
    # Asked first, it is answered with details, and the one that doesn't fit is named.
    first = answers.physics_answer(made, ["too_thin", "return_path", "power_loops"], details=True)
    assert "- PWR on F.Cu: too thin: " in first
    assert 'call check_physics with checks ["return_path"] and details true' in first


def test_no_answer_holds_an_internal_row_number() -> None:
    made = ex.result(ex.power_loops(), ex.return_path(), ex.too_thin())
    for details in (False, True):
        for asked in (["power_loops"], ["return_path"], ["too_thin"], ALL):
            text = answers.physics_answer(made, asked, details=details)
            assert re.search(r"B[0-9]{2,}", text) is None, (asked, details)


def test_stale_fills_are_said_first_with_how_to_refill() -> None:
    path = ex.return_path()
    path.fills_stale = True
    loops = ex.power_loops()  # reads no fills: not named in the line
    made = ex.result(loops, path, revision=4)
    made.pours.CopyFrom(pb.PourAge(has_pours=True, stale=True, stale_since_revision=3))
    text = answers.physics_answer(made, ["power_loops", "return_path"])
    assert lines_of(text)[0] == (
        "first: the copper pours are stale since revision 3 (parts moved since they were filled), and "
        "return path read those old fills, so findings near the moved parts may be wrong: refill_zones "
        "refills them, then call check_physics again"
    )
    fresh = answers.physics_answer(ex.result(ex.power_loops(), ex.return_path()), ["return_path"])
    assert "stale" not in lines_of(fresh)[0] and "refill_zones" not in fresh


def test_nets_with_no_current_are_named_not_checked_and_too_thin_runs_only_with_currents() -> None:
    text = answers.physics_answer(ex.result(ex.too_thin()), ["too_thin"])
    assert "not checked, no current given: NOCUR, SW" in lines_of(text)
    assert "- INNER on In1.Cu: not checked: the inner fit is for 2 oz copper only" in text
    many = [f"N{k}" for k in range(30)]
    named = answers.physics_answer(ex.result(ex.too_thin(many)), ["too_thin"])
    assert f"not checked, no current given: {', '.join(many[:8])} and 22 more" in lines_of(named)
    assert answers.physics_checks([], has_currents=False) == ["power_loops", "return_path"]
    assert answers.physics_checks([], has_currents=True) == ALL
    assert answers.physics_checks(["too_thin", "too_thin"], has_currents=False) == ["too_thin"]


def test_covered_by_its_own_copper_is_said_as_that_and_the_heuristics_are_called_so() -> None:
    thin = answers.physics_answer(ex.result(ex.too_thin()), ["too_thin"])
    assert "- NECK on F.Cu: covered by its own copper: not judged: every track narrower" in thin
    assert "- PWR on F.Cu: too thin: the narrowest track, 0.250 mm" in thin
    assert "current: the planted case, §1, p. 1" in thin  # each current with its source
    standin = ex.too_thin()
    standin.too_thin.checks[0].current_ma.source.quote = "3.3 A, the input ceiling, used as a stand-in"
    said = answers.physics_answer(ex.result(standin), ["too_thin"])
    assert "p. 1 (its source calls this current a stand-in)" in said
    path = answers.physics_answer(ex.result(ex.return_path()), ["return_path"])
    assert "likely fast (heuristic: its name USB_D- has the word USB)" in path
    loops = answers.physics_answer(ex.result(ex.power_loops()), ["power_loops"])
    assert "hot loops (found by pin names, a heuristic)" in loops
    detailed = answers.physics_answer(ex.result(ex.power_loops()), ["power_loops"], details=True)
    assert "  heuristics (our own rules, no source behind them): " in detailed  # room for them alone


def test_an_assumed_stackup_is_called_a_stand_in() -> None:
    path, thin = ex.return_path(), ex.too_thin()
    for report in (path, thin):
        report.stackup_assumed = True
        report.stackup_why_assumed = "the board file has no stackup"
    text = answers.physics_answer(ex.result(path), ["return_path"])
    assert (
        "the layer heights are KiCad's default stackup's, a stand-in, not this board's (the board file has "
        "no stackup)" in lines_of(text)
    )
    assert "the copper weights are KiCad's default stackup's, a stand-in" in answers.physics_answer(
        ex.result(thin), ["too_thin"]
    )


def test_no_answer_calls_the_board_right_or_a_finding_a_must_fix() -> None:
    empty_loops = ex.report(
        pb.ANALYSIS_KIND_LOOP_AREA, "power loops: 0 switch nodes, 0 hot loops with a length"
    )
    empty_loops.power_loops.CopyFrom(pb.PowerLoopsReport())
    empty_path = ex.report(pb.ANALYSIS_KIND_RETURN_PATH, "return path: 0 gaps, 0 layer changes")
    empty_path.return_path.CopyFrom(pb.ReturnPathReport(has_tracks=True))
    cases = [
        ex.result(empty_loops, empty_path),
        ex.result(ex.power_loops(), ex.return_path(), ex.too_thin()),
    ]
    for made in cases:
        for asked in (["power_loops"], ["return_path"], ["too_thin"], ALL):
            text = answers.physics_answer(made, asked)
            said = text.replace(answers.PHYSICS_HEAD, "")
            assert not VERDICTS.search(said), (asked, VERDICTS.search(said))
            assert "none found does not mean the board is right" in lines_of(text)[0]
            assert "Loom" not in text


def test_the_scope_is_said_and_a_regions_too_thin_verdict_may_lie_outside_it() -> None:
    made = ex.result(ex.too_thin())
    made.scope = pb.CHECK_SCOPE_REGION
    made.reports[0].left_out_by_scope = 3
    text = answers.physics_answer(made, ["too_thin"], [20, 10, 5, 0])
    assert text.startswith("check_physics at revision 0, the region (5, 0) to (20, 10) mm: ")
    assert "the scope left out 3 checks (a net on a layer)" in lines_of(text)
    assert "anywhere on the board, which may lie outside the region" in text
    named = ex.result(ex.return_path())
    named.scope = pb.CHECK_SCOPE_ITEMS
    named.scope_parts.extend(["J1", "U5"])
    named.scope_nets.append("USB_D+")
    assert answers.physics_answer(named, ["return_path"]).startswith(
        "check_physics at revision 0, only parts J1, U5; nets USB_D+: "
    )


def test_an_unknown_check_is_refused_and_the_kinds_not_built_are_never_offered() -> None:
    with pytest.raises(ValueError, match="no check named ir_drop: the checks are power_loops, return_path"):
        answers.physics_checks(["ir_drop"], has_currents=False)
    assert set(answers.PHYSICS_CHECKS) == set(ALL)


# The tool, with a fake engine.

OURS = Source(kind="datasheet", title="TI BQ25672 (SLUSEB9B)", locator="§1, p. 1")


class FakeEngine:
    """The calls check_physics makes; it keeps the Analyze request and answers with the made-up reports."""

    asked: list[pb.AnalyzeRequest] = []  # noqa: RUF012  (one list for the class: what the test reads)

    def __init__(self, address: str) -> None:
        pass

    async def open_session(self, board: Path) -> pb.SessionInfo:
        return pb.SessionInfo(session_id="s", main_branch_id="main", copper_layer_count=4)

    async def close_session(self, session_id: str) -> None:
        pass

    async def close(self) -> None:
        pass

    async def query(self, request: pb.QueryRequest) -> pb.QueryResponse:
        view = {"footprints": [{"ref": "U5", "at": [10, 10]}, {"ref": "C37", "at": [12, 10]}]}
        return pb.QueryResponse(summary="2 parts", items_json=json.dumps(view).encode())

    async def run_drc(self, branch: pb.BranchRef, **_: Any) -> pb.CheckReport:
        return pb.CheckReport()

    async def analyze(self, request: pb.AnalyzeRequest) -> pb.AnalyzeResult:
        FakeEngine.asked.append(request)
        return ex.result(ex.power_loops(), ex.return_path(), ex.too_thin())


async def opened(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Workbench:
    monkeypatch.setattr(tools, "Engine", FakeEngine)
    monkeypatch.setattr(FakeEngine, "asked", [])
    (tmp_path / "b.kicad_pcb").write_text("(kicad_pcb\n\t(version 20241229)\n)\n")
    bench = Workbench(tmp_path, Path("no-engine"), "fake")
    await bench.open_board("b.kicad_pcb")
    return bench


async def test_the_request_holds_the_checks_the_scope_and_the_currents_with_their_sources(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    bench = await opened(tmp_path, monkeypatch)
    current = NetCurrent(
        net="/Solar_module/SW1",
        current_ma=Cited(value=3300, source=OURS),
        temperature_rise_c=Cited(value=20, source=Source(kind="user", title="the user", locator="chat")),
    )
    text = await bench.check_physics([], ["U*"], ["USB_D+"], None, [current], True)
    request = FakeEngine.asked[-1]
    assert list(request.kinds) == [
        pb.ANALYSIS_KIND_LOOP_AREA,
        pb.ANALYSIS_KIND_RETURN_PATH,
        pb.ANALYSIS_KIND_TOO_THIN,
    ]
    assert [ref.refdes for ref in request.items.items[:1]] == ["U5"] and request.items.items[
        1
    ].net == "USB_D+"
    assert request.list_slow_findings
    assert request.currents[0].current_ma.value == 3300
    assert request.currents[0].current_ma.source.title == "TI BQ25672 (SLUSEB9B)"
    assert request.currents[0].temperature_rise_c.source.kind == "user"
    assert text.startswith("check_physics at revision 0")
    await bench.check_physics(["return_path"], [], [], [0, 0, 10, 10], [], False)
    boxed = FakeEngine.asked[-1]
    assert boxed.WhichOneof("scope") == "region" and boxed.region.max.x_nm == 10_000_000
    assert list(boxed.kinds) == [pb.ANALYSIS_KIND_RETURN_PATH] and not boxed.currents
    # A current with no source, or currents with too_thin left out: refused before the engine is asked.
    asked = len(FakeEngine.asked)
    unsourced = NetCurrent(
        net="SW1", current_ma=Cited(value=3300), temperature_rise_c=Cited(value=20, source=OURS)
    )
    with pytest.raises(EngineError, match="SOURCE_MISSING") as refused:
        await bench.check_physics(["too_thin"], [], [], None, [unsourced], False)
    assert refused.value.hint == calculators.SOURCE_HINT
    with pytest.raises(ValueError, match="add too_thin to checks, or give no currents"):
        await bench.check_physics(["return_path"], [], [], None, [current], False)
    assert len(FakeEngine.asked) == asked
    detailed = await bench.check_physics(["return_path"], [], [], None, [], False, True)
    assert "  what it can't know:" in detailed
    with pytest.raises(ValueError, match="not both"):
        await bench.check_physics([], ["U5"], [], [0, 0, 1, 1], [], False)
    await bench.shutdown()


async def test_with_no_board_it_is_refused() -> None:
    with pytest.raises(EngineError, match="NO_BOARD"):
        await Workbench(Path("."), Path("no-engine"), None).check_physics([], [], [], None, [], False)


async def test_it_is_in_every_full_set_and_the_images_but_not_the_plain_one() -> None:
    bench = Workbench(Path("."), Path("no-engine"), None)
    sets = [
        build_server(bench, "full"),
        build_server(bench, "full-no-playbook"),
        build_server(bench, "full", freerouting=False),  # the image
        build_server(bench, "full", save=False),  # the head-to-head's runs
    ]
    for server in sets:
        assert "check_physics" in {tool.name for tool in await server.list_tools()}
    assert "check_physics" not in {tool.name for tool in await build_server(bench, "plain").list_tools()}


async def test_its_description_says_what_it_is_when_to_call_it_and_never_to_guess_a_current() -> None:
    tool = next(
        t
        for t in await build_server(Workbench(Path("."), Path("no-engine"), None), "full").list_tools()
        if t.name == "check_physics"
    )
    said = " ".join((tool.description or "").split())
    for words in (
        "Estimates of what KiCad's DRC doesn't check",
        "never measurements",
        "in one line what it can't know; pass that on",
        "Call it with details true once when you first tell the user about a check's result",
        "Call it after routing, before you tell the user the board is done",
        "never give a guessed current: ask the user",
        "A net with no current is not checked",
    ):
        assert words in said, words
    schema = json.dumps(tool.input_schema)
    not_built = re.compile(r"\b(IR[ _]?drop|EMC|thermal|crosstalk|impedance|DFM|DFA)\b", re.IGNORECASE)
    assert not_built.search(said + schema) is None
    checks = tool.input_schema["properties"]["checks"]
    assert set(json.dumps(checks).split('"')) >= set(ALL)


def test_the_source_hint_is_the_engines_word_for_word() -> None:
    found = re.search(r"k_sourceHint =\s*((?:R\"\((?:.|\n)*?\)\"\s*)+);", SOURCE_CHECKS.read_text())
    assert found is not None
    assert "".join(re.findall(r'R"\((.*?)\)"', found.group(1), re.DOTALL)) == calculators.SOURCE_HINT
