"""The router's public name (BACKLOG B687, the user's decision of 2026-11-19).

In every text a user or their AI reads, the router is "perfboard's in-house router"; "Loom" is the internal
name and stays in code, plans, traces and count sheets. Three groups of tests:

  1. the `router` argument of `route_board`: the public value "in-house" and the old value "loom" send the
     engine the same job, and only the public value is named in the tool's schema and description;
  2. the engine's own sentences that name the router, said in the public name at the adapter's edge (an
     exact-phrase map: a net called LOOM is data and stays);
  3. the guard: no text a user reads holds the internal name. It is built from the real sources (the tools'
     descriptions and arguments of every tool set, the server's instructions, the playbook, the answers made
     from made-up engine facts, doctor's and demo's output with a fake engine, the bug report's files, the
     public pages and the changelog), so a new text is checked without anyone adding it to a list. Each kind
     of source also has a test that puts the word into it and sees the guard find it.
"""

from __future__ import annotations

import asyncio
import json
import re
import tempfile
from collections.abc import AsyncIterator
from pathlib import Path
from typing import Any

import pytest
from mcp.server.mcpserver.exceptions import ToolError
from perfboard.engine.v2 import perfboard_engine_pb2 as pb
from test_demo import project, source  # noqa: F401  (fixtures)
from test_doctor import FakeEngine as DoctorEngine
from test_doctor import FakeRunning, config, run_doctor
from test_reporting import ReportingEngine, make_project, zip_of
from test_route_answer import BOARD, FakeEngine, routed
from test_saving import BOARD as REPORT_BOARD

from d1demo import publicpages
from perfboard_mcp import answers, demo, doctor, playbook, publicname, reporting, server, tools
from perfboard_mcp.engine import EngineError
from perfboard_mcp.server import build_server
from perfboard_mcp.tools import Move, Workbench

pytestmark = pytest.mark.anyio

REPO = Path(__file__).resolve().parents[3]
# The word alone, in any case ("Loom's", "loom_fallback"; not "Bloom": a board's data may hold that).
INTERNAL = re.compile("(?<![A-Za-z0-9])loom(?![A-Za-z0-9])", re.IGNORECASE)


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


# --- 1. the `router` argument


class RecordingEngine(FakeEngine):
    """test_route_answer's fake engine that keeps every route job it is given."""

    jobs: list[pb.RouteJob] = []  # noqa: RUF012  (a test double's record, reset by the fixture)

    async def route(self, job: pb.RouteJob) -> AsyncIterator[pb.JobEvent]:
        RecordingEngine.jobs.append(job)
        async for event in super().route(job):
            yield event


@pytest.fixture
async def recording(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> AsyncIterator[Workbench]:
    monkeypatch.setattr(tools, "Engine", RecordingEngine)
    RecordingEngine.jobs = []
    board = tmp_path / BOARD
    board.parent.mkdir()
    board.write_bytes(b'(kicad_pcb\n\t(version 20241229)\n\t(generator "pcbnew")\n)\n')
    workbench = Workbench(tmp_path, Path("no-engine"), "fake")
    await workbench.open_board(BOARD)
    yield workbench
    await workbench.shutdown()


async def _route_job(
    workbench: Workbench, arguments: dict[str, Any], freerouting: bool = True
) -> pb.RouteJob:
    routed(0, [], pb.LoomCounts(drawn_first_pass=1))
    RecordingEngine.jobs = []
    await build_server(workbench, "full", freerouting=freerouting).call_tool("route_board", arguments)
    assert len(RecordingEngine.jobs) == 1
    return RecordingEngine.jobs[0]


async def test_the_public_value_the_old_value_and_no_value_send_the_engine_the_same_job(
    recording: Workbench,
) -> None:
    jobs = [
        await _route_job(recording, arguments)
        for arguments in ({"router": "in-house"}, {"router": "loom"}, {})
    ]
    assert {job.router for job in jobs} == {"loom"}  # the engine's name: its journal and saved runs keep it
    assert len({job.SerializeToString() for job in jobs}) == 1


async def test_freerouting_stays_as_it_is(recording: Workbench) -> None:
    assert (await _route_job(recording, {"router": "freerouting"})).router == "freerouting"


async def test_the_image_takes_both_spellings_too_and_sends_the_same_job(recording: Workbench) -> None:
    jobs = [
        await _route_job(recording, arguments, freerouting=False)
        for arguments in ({"router": "in-house"}, {"router": "loom"}, {})
    ]
    assert len({job.SerializeToString() for job in jobs}) == 1 and jobs[0].router == "loom"


async def test_a_router_nobody_has_is_refused_before_the_engine(recording: Workbench) -> None:
    with pytest.raises(ToolError):
        await build_server(recording, "full").call_tool("route_board", {"router": "fast"})
    assert RecordingEngine.jobs == []


async def test_the_schema_and_description_name_only_the_public_value() -> None:
    bench = Workbench(Path("."), Path("no-engine"), None)
    tool = next(t for t in await build_server(bench, "full").list_tools() if t.name == "route_board")
    argument = tool.input_schema["properties"]["router"]
    assert argument["enum"] == ["in-house", "freerouting"] and argument["default"] == "in-house"
    assert "perfboard's in-house router" in argument["description"]
    assert INTERNAL.search(json.dumps(tool.input_schema) + (tool.description or "")) is None


def test_the_engines_name_for_each_spelling() -> None:
    assert [publicname.engine_router(x) for x in ("", "in-house", "loom", "freerouting", "x")] == [
        "loom",
        "loom",
        "loom",
        "freerouting",
        "x",
    ]
    assert answers.existing_tracks("auto", False, "in-house").used == "keep"
    for spelling in ("in-house", "loom"):
        with pytest.raises(ValueError, match=r"perfboard's in-house router never rips up"):
            answers.existing_tracks("rip_up", False, spelling)


# --- 2. the engine's own sentences

# Each sentence of the engine that names the router, as the engine writes it (the "before" of the map is the
# real text: src/perfboard/kernel/SessionRouting.cpp, SessionLoom.cpp, LoomTracks.cpp, api/RouteMapping.cpp,
# EngineServiceJobs.cpp and kicad/DetailRouter.cpp). The test below fails if the map and this list differ.
ENGINE_SENTENCES = [
    "Loom can't hold the board's own copper: a track of net 'GND' can't be held by Loom's copper store",
    "Loom can't hold the board's own copper: a via of net 'X' is on a net Loom doesn't know",
    "Loom can't hold the board's own copper: a segment of net 'X' is on a layer Loom can't route",
    "Loom keeps or clears the board's own tracks, but never rips them up",
    "Loom never rips up the board's own tracks (BACKLOG B369)",
    "KiCad can't take Loom's tracks in: a via is off the board",
    "a Loom run must keep or clear the board's tracks ('existing': 'keep' or 'clear')",
    "cancelled while Loom was drawing",
    "Loom passed the job's time budget",
    "a dry run or Loom's thermal check could not take its change back (exactly)",
    "Loom's thermal check: the trial import was not undone exactly",
    "copy, Loom's drawing, import",
    "routed: 99.0 % of 200 connections; the time budget cut Loom's rip-up passes short",
    'router is "loom" (the default) or "freerouting"',
    'router: "loom" keeps to the allowed layers',
    "loom_fallback: Freerouting has no fallback",
    'leave loom_fallback out, or use router "loom"',
    'leave max_passes out (Loom\'s safety stop is time_budget_ms), or use router "freerouting"',
    "name each layer once, in the order Loom should try them",
]


@pytest.mark.parametrize("sentence", ENGINE_SENTENCES)
def test_each_engine_sentence_is_said_in_the_public_name(sentence: str) -> None:
    said = publicname.public_words(sentence)
    assert INTERNAL.search(said) is None, said
    assert said != sentence


def test_every_phrase_of_the_map_matches_a_sentence_and_no_sentence_is_left_out() -> None:
    joined = "\n".join(ENGINE_SENTENCES)
    for engine_words, public in publicname._ENGINE_PHRASES:
        assert engine_words in joined, f"nothing in the list uses: {engine_words}"
        assert INTERNAL.search(engine_words), f"not an engine phrase of the router: {engine_words}"
        assert INTERNAL.search(public) is None, public


ENGINE_SOURCES = REPO / "src" / "perfboard"
# A name the engine writes from its constant (k_loomName, k_freeroutingName), quoted inside a sentence.
_NAME_IN_QUOTES = re.compile('(?<=")(?:loom|freerouting)(?=")')
_STRING_LITERAL = re.compile(r'"(?:[^"\\\n]|\\.)*"')


def engine_strings(code: str) -> list[str]:
    """The string literals of a C++ file, as the program holds them: escapes read, and literals that stand
    side by side (only white space between) joined as the compiler joins them."""
    joined: list[str] = []
    end = -1
    for literal in _STRING_LITERAL.finditer(code):
        text = re.sub(r"\\(.)", r"\1", literal.group()[1:-1])
        if joined and code[end : literal.start()].strip() == "":
            joined[-1] += text
        else:
            joined.append(text)
        end = literal.end()
    return joined


def phrase_pieces(phrase: str) -> list[str]:
    """What of a phrase the engine writes whole: the phrase itself, or, when it puts a router's name in from a
    constant (`router is "` + name + `" (the default) ...`), each fixed piece around the name."""
    pieces = (piece.strip() for piece in _NAME_IN_QUOTES.split(phrase))
    return [piece for piece in pieces if len(piece) > 2]


def test_every_phrase_of_the_map_is_still_in_the_engines_sources() -> None:
    """The map's "before" texts are copied by hand: if the engine's wording changes, the phrase is named."""
    held = [
        text
        for path in sorted(ENGINE_SOURCES.rglob("*"))
        if path.suffix in (".cpp", ".hpp")
        for text in engine_strings(path.read_text(encoding="utf-8", errors="replace"))
    ]
    assert held, "no engine source was read"
    missing = [
        f"{phrase!r}: not found: {piece!r}"
        for phrase, _ in publicname._ENGINE_PHRASES
        for piece in phrase_pieces(phrase)
        if not any(piece in text for text in held)
    ]
    assert missing == []


def test_the_source_reader_joins_literals_and_reads_escapes() -> None:
    code = 'f("a \\"b\\" c" "d", x + "e");  // "not code"?\n g("f"\n  "g");'
    assert engine_strings(code)[:2] == ['a "b" cd', "e"]
    assert engine_strings(code)[-1] == "fg"
    assert phrase_pieces('router is "loom" (the default) or "freerouting"') == [
        'router is "',
        '" (the default) or "',
    ]
    assert phrase_pieces(" is on a net Loom doesn't know") == ["is on a net Loom doesn't know"]


def test_the_words_of_the_user_stay_as_they_are() -> None:
    for data in ("LOOM", "net LOOM_5V", "a part called Loomis", "Loom", "a net 'Loom' is on layer F.Cu"):
        assert publicname.public_words(data) == data
    nets = "a track of net 'Loom's' can't be held by Loom's copper store"
    assert publicname.public_words(nets) == (
        "a track of net 'Loom's' can't be held by the in-house router's copper store"
    )


@pytest.mark.parametrize("sentence", ENGINE_SENTENCES)
async def test_an_engine_refusal_reaches_the_ai_in_the_public_name(
    sentence: str, recording: Workbench, monkeypatch: pytest.MonkeyPatch
) -> None:
    async def refused(*_: object) -> str:
        raise EngineError("INVALID_JOB", sentence, sentence)

    monkeypatch.setattr(recording, "route_board", refused)
    with pytest.raises(ToolError) as error:
        await build_server(recording, "full").call_tool("route_board", {})
    assert INTERNAL.search(str(error.value)) is None, str(error.value)


@pytest.mark.parametrize(
    "sentence",
    [
        "Loom's thermal check: the trial import was not undone exactly",
        "the via fix's pour check: the trial import was not undone exactly",
    ],
)
async def test_a_trial_not_undone_is_said_in_plain_words_with_the_next_steps(
    sentence: str, recording: Workbench, monkeypatch: pytest.MonkeyPatch
) -> None:
    """L1-F1 (B771): the route stops and the session is dead; the answer says why and what to do."""

    async def failed(*_: object) -> str:
        raise EngineError("INTERNAL", sentence, "close the session (only CloseSession works now)")

    monkeypatch.setattr(recording, "route_board", failed)
    with pytest.raises(ToolError) as error:
        await build_server(recording, "full").call_tool("route_board", {})
    said = str(error.value)
    assert answers.TRIAL_NOT_UNDONE_NEXT in said
    assert "open the board again with open_board" in said
    assert "Routing this board again will stop the same way for now" in said
    assert "bug_report" in said
    assert INTERNAL.search(said) is None, said


async def test_another_internal_error_gets_no_such_line(
    recording: Workbench, monkeypatch: pytest.MonkeyPatch
) -> None:
    async def failed(*_: object) -> str:
        raise EngineError("INTERNAL", "zone fill failed", "close the session (only CloseSession works now)")

    monkeypatch.setattr(recording, "route_board", failed)
    with pytest.raises(ToolError) as error:
        await build_server(recording, "full").call_tool("route_board", {})
    assert answers.TRIAL_NOT_UNDONE_NEXT not in str(error.value)


async def test_the_progress_line_is_said_in_the_public_name() -> None:
    sent: list[str] = []

    class Ctx:
        async def report_progress(self, value: float, total: float, stage: str) -> None:
            sent.append(stage)

    await server._progress(Ctx())(1.0, 2.0, "copy, Loom's drawing, import")  # type: ignore[arg-type]
    assert sent == ["copy, the in-house router's drawing, import"]


def test_a_refused_route_names_the_router_in_the_public_name() -> None:
    result = pb.ApplyResult(committed=False)
    result.transaction_error.CopyFrom(
        pb.ErrorInfo(code="INVALID_JOB", message=ENGINE_SENTENCES[0], hint="clear the tracks")
    )
    assert INTERNAL.search(answers.refusal(result)[1]) is None


# --- 3. the guard: every source of a text a user reads

# The word is looked for in these, not in a list of known places: each function builds its texts from the
# code, the files or a fake engine, as they are today.


def text_of_tools() -> dict[str, str]:
    """Every tool's description and arguments (names, docs, values, defaults: the whole schema the AI reads),
    in every tool set, and the server's instructions."""
    found: dict[str, str] = {}
    bench = Workbench(Path("."), Path("no-engine"), None)
    for tool_set in ("full", "full-no-playbook", "plain"):
        for freerouting in (True, False):
            for save, schematics in ((True, False), (False, False), (True, True)):
                label = f"tools[{tool_set}, freerouting={freerouting}, save={save}, schematics={schematics}]"
                mcp = build_server(bench, tool_set, save=save, freerouting=freerouting, schematics=schematics)
                found[f"{label} instructions"] = mcp.instructions or ""
                for tool in asyncio.run(mcp.list_tools()):
                    found[f"{label} {tool.name}"] = json.dumps(
                        {"description": tool.description, "schema": tool.input_schema}
                    )
                for prompt in asyncio.run(mcp.list_prompts()):
                    found[f"{label} prompt {prompt.name}"] = json.dumps(prompt.model_dump(), default=str)
    return found


def text_of_the_playbook() -> dict[str, str]:
    found = {}
    for book in ("layout", "schematic"):
        found[f"{book} playbook whole"] = playbook.whole(book)
        found[f"{book} playbook index"] = playbook.answer("", book)
        found.update({f"{book} playbook {name}": text for name, text in playbook.sections(book).items()})
    return found


def _loom_counts_in_full() -> pb.LoomCounts:
    counts = pb.LoomCounts(
        drawn_first_pass=451, drawn_in_passes=3, drawn_fallback=2, fallback_tries=2, failed=5, not_tried=3
    )
    counts.own_check_refused = 1
    counts.no_access = 2
    counts.cross_check.CopyFrom(pb.LoomCrossCheck(pieces=812, differences=6))
    return counts


def _route_done(committed: bool = True, **more: Any) -> pb.JobDone:
    """A route with every optional line of the answer switched on."""
    done = pb.JobDone(summary="routed")
    done.apply_result.CopyFrom(pb.ApplyResult(committed=committed, new_revision=4))
    done.route_report.CopyFrom(
        pb.RouteReport(
            router="loom 2.0",
            connections=538,
            unrouted_before=548,
            unrouted_after=37,
            completion=0.93,
            router_ms=204_300.0,
            loom=_loom_counts_in_full(),
            rules_left_to_drc=["no_vias_inside_u1"],
            nets_not_tried=["VBUS"],
            may_have_hit_time_limit=True,
            rip_up_cut_short=True,
            **more,
        )
    )
    return done


def text_of_the_answers() -> dict[str, str]:
    """The answer builders with made-up engine facts: a route taken (tracks cleared and kept) and not taken, a
    refusal, the refusals of the adapter itself, and the open answer's warnings."""
    still_open = [answers.OpenConnection("GND", "U1.1", "C1.1", 2.5, answers.NetKind.POWER_OR_GROUND)]
    clear, keep = answers.existing_tracks("clear", False), answers.existing_tracks("keep", False)
    refused = _route_done(committed=False)
    refused.apply_result.transaction_error.CopyFrom(
        pb.ErrorInfo(code="INVALID_JOB", message=ENGINE_SENTENCES[0], hint="clear the tracks")
    )
    found = {
        "route answer, tracks cleared": answers.route_summary(_route_done(), clear, still_open),
        "route answer, tracks kept": answers.route_summary(_route_done(), keep, still_open),
        "route answer, list unreadable": answers.route_summary(_route_done(), clear, None),
        "route answer, not taken": answers.route_summary(refused, clear, None),
        "route answer, no report": answers.route_summary(pb.JobDone(), clear, None),
        "route name from the report": answers.router_name("loom 2.0"),
        "image: Freerouting named": answers.NO_FREEROUTING,
        "refusal": answers.refusal(refused.apply_result)[1],
        "error text": answers.error_text(refused.apply_result.transaction_error),
    }
    for spelling in ("loom", "in-house"):
        try:
            answers.existing_tracks("rip_up", False, spelling)
        except ValueError as error:
            found[f"rip_up refused ({spelling})"] = str(error)
    return found


def text_of_the_open_answers() -> dict[str, str]:
    """The open answer, with the board's warnings made by the engine's facts and its "Next:" line, with every
    tool and with the plain ones."""
    found: dict[str, str] = {}
    for full_tools in (True, False):
        facts = pb.OpenFacts(grid_parts=[pb.GridPart(part="U5", pads=96, pads_under=56, nets_under=46)])
        info = pb.SessionInfo(session_id="s", main_branch_id="main", copper_layer_count=6, open_facts=facts)
        found[f"open answer (full tools {full_tools})"] = answers.open_summary(
            "kit/kit.kicad_pcb", 0, info, "full DRC at open: 0 errors", tools._NEXT[full_tools]
        )
    return found


def text_of_doctor() -> dict[str, str]:
    """doctor's output with a fake engine: all well, and a route that fails with an engine sentence."""
    found: dict[str, str] = {}
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder) / "project"
        root.mkdir()
        (root / "board.kicad_pcb").write_bytes(b"(kicad_pcb\n\t(version 20241229)\n\t(generator pcbnew)\n)\n")
        board = Path(folder) / "ecc83-pp.kicad_pcb"
        board.write_bytes(b"(kicad_pcb\n\t(version 20241229)\n\t(generator pcbnew)\n)\n")
        settings = config(root, board)
        for label, engine in (
            ("all well", DoctorEngine()),
            (
                "the route fails",
                DoctorEngine(route_error=EngineError("INVALID_JOB", ENGINE_SENTENCES[3], "")),
            ),
            ("the route leaves some", DoctorEngine(unrouted_after=2)),
            ("no route report", DoctorEngine(has_route_report=False)),
        ):
            checks, _ = run_doctor(settings, FakeRunning(engine))
            found[f"doctor ({label})"] = doctor.report(checks, settings, 1.0)
    return found


def text_of_demo(source_folder: Path, capsys: pytest.CaptureFixture[str]) -> dict[str, str]:
    """demo's output; the test runs in the folder above the user's folder `proj` (test_demo's `project`)."""
    assert demo.main(["--source", str(source_folder), "--board-root", "proj"]) == 0
    printed = capsys.readouterr()
    return {"demo output": printed.out + printed.err, "demo says": demo.CLAUDE_SAYS}


async def text_of_the_bug_report(root: Path, monkeypatch: pytest.MonkeyPatch) -> dict[str, str]:
    """save_board's answer, and bug_report's answer and files (not the engine's journal: the user's session as
    it ran)."""
    monkeypatch.setattr(tools, "Engine", ReportingEngine)
    make_project(root)
    bench = Workbench(root, Path("no-engine"), "fake")
    found: dict[str, str] = {}
    try:
        await bench.open_board(REPORT_BOARD)
        await bench.move_parts([Move(part="R1", x_mm=12)], "")  # save_board needs a change to save
        found["save_board answer"] = await bench.save_board(False)
        for with_freerouting in (True, False):
            run_facts = reporting.RunFacts("full", with_freerouting, False)
            found[f"bug_report answer ({with_freerouting})"] = await bench.bug_report(True, run_facts)
        for number in (1, 2):
            with zip_of(root, number) as archive:
                for info in archive.infolist():
                    if info.filename.endswith(("README.txt", "versions.txt")):
                        found[f"bug report {number} {info.filename}"] = archive.read(info).decode()
    finally:
        await bench.shutdown()
    return found


def text_of_docs(
    pages: list[Path],
    guide: Path | None = REPO / "packaging" / "README.md",
    changelog: Path | None = REPO / "CHANGELOG.md",
) -> dict[str, str]:
    """The pages a user reads: the public pages (docs/public here, without SOURCES.md, the lead's own notes;
    the README and docs/ in the public tree: `publicpages`), the image's guide, and the changelog (L1-T10)."""
    found = {f"public page {page.name}": page.read_text(encoding="utf-8") for page in pages}
    if guide is not None:
        found["packaging/README.md"] = guide.read_text(encoding="utf-8")
    if changelog is not None:
        found["CHANGELOG.md"] = changelog.read_text(encoding="utf-8")
    return found


def where_the_name_is(texts: dict[str, str]) -> list[str]:
    """Each text that holds the internal name, with the line that does."""
    return [
        f"{label}: ...{text[max(0, hit.start() - 40) : hit.end() + 40]!r}..."
        for label, text in texts.items()
        if (hit := INTERNAL.search(text))
    ]


def everything_a_user_reads(
    tmp_path: Path, source_folder: Path, capsys: pytest.CaptureFixture[str], monkeypatch: pytest.MonkeyPatch
) -> dict[str, str]:
    texts: dict[str, str] = {}
    texts.update(text_of_tools())
    texts.update(text_of_the_playbook())
    texts.update(text_of_the_answers())
    texts.update(text_of_the_open_answers())
    texts.update(text_of_doctor())
    texts.update(text_of_demo(source_folder, capsys))
    texts.update(asyncio.run(text_of_the_bug_report(tmp_path / "reports", monkeypatch)))
    texts.update(text_of_docs(publicpages.pages()))
    return texts


def test_no_text_a_user_reads_holds_the_internal_name(
    tmp_path: Path,
    source: Path,  # noqa: F811
    project: Path,  # noqa: F811
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    del project  # the user's project folder, made for the demo to copy into
    texts = everything_a_user_reads(tmp_path, source, capsys, monkeypatch)
    assert len(texts) > 150, "the guard found far fewer texts than there are: a source is not collected"
    assert where_the_name_is(texts) == []
    # The route answer is among them, in the public name (not just empty).
    assert "routed with perfboard's in-house router in 204.3 s" in texts["route answer, tracks cleared"]


def test_the_guard_reads_all_the_sources(tmp_path: Path) -> None:
    kinds = text_of_tools()
    assert any("route_board" in label for label in kinds) and any("instructions" in label for label in kinds)
    assert any("plain" in label for label in kinds)
    assert any("apply_schematic" in label for label in kinds)
    books = {f"{book} playbook {part}" for book in ("layout", "schematic") for part in ("whole", "index")}
    assert books <= set(text_of_the_playbook())
    docs = text_of_docs(publicpages.pages())
    assert any(label.endswith("first-five-minutes.md") for label in docs)
    assert "public page README.md" in docs and "CHANGELOG.md" in docs


# --- each kind of source, with the word put in: the guard finds it


def _found_in(texts: dict[str, str], label_part: str) -> bool:
    return any(label_part in line for line in where_the_name_is(texts))


def test_the_guard_finds_the_name_in_a_tool_description(monkeypatch: pytest.MonkeyPatch) -> None:
    assert not where_the_name_is(text_of_tools())
    original = answers.DEFAULT_ROUTE_S
    # An argument's own doc: the time limit's description is built from this number.
    monkeypatch.setattr(answers, "DEFAULT_ROUTE_S", f"{original} (Loom's own limit)")
    assert _found_in(text_of_tools(), "route_board")


def test_the_guard_finds_the_name_in_the_instructions(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(server, "INSTRUCTIONS", server.INSTRUCTIONS + " Loom routes.")
    assert _found_in(text_of_tools(), "instructions")


def test_the_guard_finds_the_name_in_the_playbook(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(
        playbook, "whole", lambda name="layout": "# x\n\n## order: c\n\nbefore Loom became the default\n"
    )
    assert _found_in(text_of_the_playbook(), "playbook")


def test_the_guard_finds_the_name_in_an_answer(monkeypatch: pytest.MonkeyPatch) -> None:
    assert not where_the_name_is(text_of_the_answers())
    monkeypatch.setitem(answers.PUBLIC_ROUTER_NAMES, "loom", "Loom")
    assert _found_in(text_of_the_answers(), "route answer, tracks cleared")


def test_the_guard_finds_an_engine_sentence_the_map_does_not_know(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(publicname, "_ENGINE_PHRASES", ())
    assert _found_in(text_of_the_answers(), "refusal")


def test_the_guard_finds_the_name_in_doctor_and_the_bug_report(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    assert not where_the_name_is(text_of_doctor())
    monkeypatch.setattr(publicname, "PUBLIC_NAME", "Loom")
    assert _found_in(text_of_doctor(), "doctor (all well)")
    found = asyncio.run(text_of_the_bug_report(tmp_path / "reports", monkeypatch))
    assert _found_in(found, "versions.txt")


def test_the_guard_finds_the_name_in_the_open_answer(monkeypatch: pytest.MonkeyPatch) -> None:
    assert not where_the_name_is(text_of_the_open_answers())
    monkeypatch.setitem(tools._NEXT, True, "Next: ask Loom.")
    assert _found_in(text_of_the_open_answers(), "open answer (full tools True)")


def test_the_guard_finds_the_name_in_the_demos_words(
    source: Path,  # noqa: F811
    project: Path,  # noqa: F811
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    del project
    monkeypatch.setattr(demo, "CLAUDE_SAYS", "Ask Loom to route it.")
    assert _found_in(text_of_demo(source, capsys), "demo")


def test_the_guard_finds_the_name_in_a_public_page(tmp_path: Path) -> None:
    page = tmp_path / "a.md"
    page.write_text("fine\n")
    assert not where_the_name_is(text_of_docs([page], None, None))
    page.write_text("routed with Loom in 4.0 s\n")
    assert _found_in(text_of_docs([page], None, None), "a.md")
    guide = tmp_path / "guide.md"
    guide.write_text("the image's own router is Loom\n")
    assert _found_in(text_of_docs([page], guide, None), "packaging/README.md")
    changelog = tmp_path / "CHANGELOG.md"
    changelog.write_text("## [0.1.0]\n- Loom routes faster\n")
    assert _found_in(text_of_docs([page], None, changelog), "CHANGELOG.md")


def test_internal_places_keep_the_name() -> None:
    """The decision is for what a user reads: the engine's name and the bar's and sheets' names stay."""
    assert publicname.ENGINE_NAME == "loom"
    assert answers.ROUTER_NAMES["loom"] == "Loom"
