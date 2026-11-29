"""L1-T4, the warnings at open: a board outside the launch's claim opens with plain warnings, before any
change; a board file newer than our KiCad is refused with both versions; save_board's rules line is the
engine's word (B484). No engine: the facts are made here as the engine gives them (SessionInfo.open_facts)."""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Any

import pytest
from kicad_submodule import needs_kicad
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import answers, saving, tools
from perfboard_mcp.engine import EngineError, repo_root
from perfboard_mcp.tools import Workbench

pytestmark = pytest.mark.anyio

# The pin's own header: the newest board file version it writes and reads.
PIN_HEADER = repo_root() / "third_party/kicad/pcbnew/pcb_io/kicad_sexpr/pcb_io_kicad_sexpr.h"
OUTLINE = pb.Box2(min=pb.Vec2(x_nm=0, y_nm=0), max=pb.Vec2(x_nm=50_000_000, y_nm=40_000_000))


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


def inside_the_claim(**facts: Any) -> pb.SessionInfo:
    """A 2-layer board with an outline, asking for nothing; `facts` set on its open_facts."""
    return pb.SessionInfo(
        session_id="s",
        main_branch_id="main",
        copper_layer_count=2,
        outline_box=OUTLINE,
        open_facts=pb.OpenFacts(project_file="b.kicad_pro", **facts),
    )


DEFAULT_CLASS = pb.PairLengthRule(
    source=pb.PairLengthRule.SOURCE_NET_CLASS,
    name="Default",
    kinds=["diff_pair_width", "diff_pair_gap"],
    diff_pair_width_nm=150_000,
    diff_pair_gap_nm=150_000,
    pairs=["/D+ / /D-", "/U1D+ / /U1D-"],
)


@needs_kicad
def test_the_newest_file_version_is_our_pins() -> None:
    """A KiCad move changes the pin's version: this fails until the adapter's constant follows it."""
    defined = re.findall(r"^#define SEXPR_BOARD_FILE_VERSION\s+(\d{8})", PIN_HEADER.read_text(), re.MULTILINE)
    assert defined == [str(answers.NEWEST_FILE_VERSION)]


def test_a_board_file_newer_than_our_kicad_is_refused_with_both_versions() -> None:
    assert answers.too_new("b.kicad_pcb", answers.NEWEST_FILE_VERSION) is None
    assert answers.too_new("b.kicad_pcb", 20241229) is None
    assert answers.too_new("b.kicad_pcb", None) is None  # unreadable: the engine decides
    refused = answers.too_new("b.kicad_pcb", 20270115)
    assert refused is not None
    code, text, hint = refused
    assert code == "BOARD_TOO_NEW"
    assert text == (
        "not opened: b.kicad_pcb is board file version 20270115, saved by a KiCad newer than perfboard's; "
        "perfboard reads board files up to version 20261031. Nothing was changed"
    )
    assert "--target 10.0" in hint


def test_a_board_inside_the_claim_gets_no_warning() -> None:
    info = inside_the_claim()
    assert answers.open_warnings(info) == []
    text = answers.open_summary("b.kicad_pcb", 3, info, "full DRC at open: 0 errors, 0 warnings", "Next: x.")
    assert text == (
        "opened b.kicad_pcb: 2 copper layers, 3 parts; unrouted 0, ratsnest 0 mm, tracks 0 mm, vias 0; "
        "revision 0\nfull DRC at open: 0 errors, 0 warnings. Next: x."
    )


def test_six_copper_layers_and_more_are_warned_four_are_not() -> None:
    info = inside_the_claim()
    info.copper_layer_count = 4
    assert answers.open_warnings(info) == []
    info.copper_layer_count = 6
    assert answers.open_warnings(info) == [
        "6 copper layers: perfboard is made and measured for 2- and 4-layer boards; on more layers its "
        "router may leave connections or run long",
        answers.AFTER_A_ROUTE,
    ]


def test_pair_and_length_rules_say_what_perfboard_does_not_do() -> None:
    rule = pb.PairLengthRule(
        source=pb.PairLengthRule.SOURCE_RULES_FILE, name="usb", kinds=["length", "diff_pair_uncoupled"]
    )
    (line,) = answers.open_warnings(inside_the_claim(pair_length_rules=[DEFAULT_CLASS, rule]))
    assert line == (
        "pair or length rules (net class Default: pair width 0.15 mm, gap 0.15 mm, 2 pairs such as /D+ and "
        "/D-; rule 'usb' of the rules file: length, how far a pair may run apart): perfboard routes each of "
        "these nets alone, at the pair width KiCad's rules give it, but not side by side at the pair's gap, "
        "and it does not match lengths. KiCad's DRC checks the rules file's rules (check_drc); KiCad's DRC "
        "does not check a net class's pair width and gap: look at these pairs yourself in KiCad. To keep "
        "them, route these pairs in KiCad first, then open the board again: route_board keeps tracks that "
        "are already there as long as no part moved (existing_tracks auto, the default)"
    )
    one = pb.PairLengthRule(
        source=pb.PairLengthRule.SOURCE_NET_CLASS, name="90ohm", kinds=["tuning_profile"],
        tuning_profile="JLC04161H", pairs=["/USB_P / /USB_N"],
    )  # fmt: skip
    (line,) = answers.open_warnings(inside_the_claim(pair_length_rules=[one]))
    assert "(net class 90ohm: tuning profile JLC04161H, 1 pair, /USB_P and /USB_N)" in line


def test_kicads_drc_checks_a_rules_files_pair_rules_but_not_a_net_classs() -> None:
    """The review's must-fix: a net class's pair width and gap are only preferred values KiCad's DRC doesn't
    check, so the warning never promises that check for them; a rules file's rules it does check."""
    from_file = pb.PairLengthRule(source=pb.PairLengthRule.SOURCE_RULES_FILE, name="usb", kinds=["skew"])
    (by_class,) = answers.open_warnings(inside_the_claim(pair_length_rules=[DEFAULT_CLASS]))
    (by_file,) = answers.open_warnings(inside_the_claim(pair_length_rules=[from_file]))
    assert answers.NET_CLASS_NOT_CHECKED in by_class and answers.RULES_FILE_CHECKED not in by_class
    assert answers.RULES_FILE_CHECKED in by_file and answers.NET_CLASS_NOT_CHECKED not in by_file
    assert "length match (skew)" in by_file


def test_bga_class_parts_are_named_then_counted() -> None:
    parts = [pb.GridPart(part=f"U{i}", pads=96, pads_under=56, nets_under=46) for i in range(1, 8)]
    line, after = answers.open_warnings(inside_the_claim(grid_parts=parts))
    assert after == answers.AFTER_A_ROUTE
    assert line.startswith(
        "BGA-class parts (a grid of pads under the body): U1 (56 pads under it, on 46 nets); U2 (56 pads"
    )
    assert (
        "U5 (56 pads under it, on 46 nets); and 2 more parts: perfboard's in-house router makes no fan-out"
        in line
    )
    assert "U6" not in line
    assert line.endswith("connections to their inner pads may be left unrouted")


def test_a_board_with_no_closed_outline_is_warned() -> None:
    info = inside_the_claim()
    info.ClearField("outline_box")
    (line,) = answers.open_warnings(info)
    assert line.startswith(
        "no closed board outline (Edge.Cuts): perfboard can't tell where the board's edge is"
    )
    assert line.endswith("draw a closed outline in KiCad and open the board again")


def test_a_rules_file_kicad_could_not_read_is_warned() -> None:
    assert answers.open_warnings(inside_the_claim(rules_file="b.kicad_dru", is_rules_file_read=True)) == []
    (line,) = answers.open_warnings(inside_the_claim(rules_file="b.kicad_dru"))
    assert line == (
        "the rules file b.kicad_dru did not read: KiCad's DRC here runs without the board's custom rules; "
        "fix it in KiCad (Board Setup, Custom Rules)"
    )


def test_pours_whose_order_perfboard_chose_are_warned() -> None:
    tie = pb.PourTie(first_net="+12V", second_net="+5V", layer="F.Cu")
    (line,) = answers.open_warnings(inside_the_claim(pour_ties=[tie]))
    assert line == (
        "pours that tie: +5V and +12V on F.Cu meet within their clearance, with the same priority, and at "
        "least one of them had no ID of its own in the file (or shared another's): perfboard fills +12V's "
        "first, so +5V's keeps clear of it; that order is perfboard's, not the designer's: set a priority in "
        "KiCad (zone properties)"
    )


def test_the_answer_is_the_board_then_the_warnings_then_the_drc() -> None:
    info = inside_the_claim(pair_length_rules=[DEFAULT_CLASS])
    info.copper_layer_count = 6
    lines = answers.open_summary("b.kicad_pcb", 9, info, "full DRC at open: 1 errors", "Next: x.").split("\n")
    assert lines[0].startswith("opened b.kicad_pcb: 6 copper layers, 9 parts;")
    assert lines[1] == "warnings (tell the user about them before any change):"
    assert lines[2].startswith("- 6 copper layers:")
    assert lines[3].startswith("- pair or length rules (")
    assert lines[4:] == [f"- {answers.AFTER_A_ROUTE}", "full DRC at open: 1 errors. Next: x."]


def test_facts_the_engine_could_not_read_are_a_warning_and_the_board_stays_open() -> None:
    """The lead's call on nit 18: the open goes on, and the answer says the board may be outside the claim."""
    failed = pb.SessionInfo(
        copper_layer_count=2,
        outline_box=OUTLINE,
        open_facts=pb.OpenFacts(read_error=pb.ErrorInfo(code="OPEN_FACTS_FAILED", message="KiCad threw")),
    )
    assert answers.open_warnings(failed) == [
        "the checks at open failed (OPEN_FACTS_FAILED): perfboard could not tell whether this board is "
        "inside what it is made for; treat it as outside"
    ]


class FakeEngine:
    """open_board's engine calls; it counts the sessions it opened."""

    opened: list[Path] = []  # noqa: RUF012  (one list for the class: what the test reads)

    def __init__(self, address: str) -> None:
        pass

    async def open_session(self, board: Path) -> pb.SessionInfo:
        FakeEngine.opened.append(board)
        return inside_the_claim()

    async def close_session(self, session_id: str) -> None:
        pass

    async def close(self) -> None:
        pass

    async def query(self, request: pb.QueryRequest) -> pb.QueryResponse:
        view = {"footprints": [{"ref": "R1", "at": [10, 20]}]}
        return pb.QueryResponse(summary="1 part", items_json=json.dumps(view).encode())

    async def run_drc(self, branch: pb.BranchRef, max_findings_per_type: int = 0) -> pb.CheckReport:
        return pb.CheckReport()


async def test_a_too_new_board_is_refused_before_the_engine_and_the_open_board_stays(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(tools, "Engine", FakeEngine)
    monkeypatch.setattr(FakeEngine, "opened", [])
    (tmp_path / "old.kicad_pcb").write_text("(kicad_pcb\n\t(version 20241229)\n)\n")
    (tmp_path / "new.kicad_pcb").write_text("(kicad_pcb\n\t(version 20270115)\n)\n")
    bench = Workbench(tmp_path, Path("no-engine"), "fake")
    assert (await bench.open_board("old.kicad_pcb")).startswith(
        "opened old.kicad_pcb: 2 copper layers, 1 parts"
    )
    with pytest.raises(EngineError, match=r"BOARD_TOO_NEW") as refused:
        await bench.open_board("new.kicad_pcb")
    assert "version 20270115" in refused.value.message and "up to version 20261031" in refused.value.message
    assert FakeEngine.opened == [tmp_path / "old.kicad_pcb"]  # the engine never saw the new file
    _, board = bench._board()  # the open board, as the next tool finds it
    assert board.name == "old.kicad_pcb"


def test_save_boards_rules_line_is_the_engines_word(tmp_path: Path) -> None:
    """B484: the project and rules file the engine read at open, not what the folder holds."""
    board = tmp_path / "b.kicad_pcb"
    board.write_text("(kicad_pcb (version 20241229))\n")
    exported = {"b.kicad_pcb": board.read_bytes(), "b.kicad_pro": b"{}"}

    def rules(facts: pb.OpenFacts) -> str:
        saved = saving.save(tmp_path, "b.kicad_pcb", exported, b"{}", facts=facts)
        return next(file.what for file in saved.files if file.name.endswith(".kicad_pro"))

    read = pb.OpenFacts(project_file="b.kicad_pro", rules_file="b.kicad_dru", is_rules_file_read=True)
    assert rules(read).endswith("from the project beside the board, b.kicad_pro and the rules in b.kicad_dru")
    # The folder holds a project, but the engine read none: KiCad's defaults, as the engine says.
    (tmp_path / "b.kicad_pro").write_text("not json")
    assert rules(pb.OpenFacts()).endswith(
        "KiCad's defaults (the engine read no b.kicad_pro beside the board)"
    )
    unread = pb.OpenFacts(project_file="b.kicad_pro", rules_file="b.kicad_dru")
    assert rules(unread).endswith(
        "b.kicad_pro and not the rules in b.kicad_dru (KiCad's DRC could not read them)"
    )
