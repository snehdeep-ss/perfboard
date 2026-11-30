"""The schematic tools (M8b-T9) with a fake engine: each tool's input checks, the requests it sends, and how
it puts the engine's answers and refusals into words; the tool sets that have them; the schematic playbook's
rules (each has its four parts, names only codes the engine has and tools that exist). The engine's own side
is tests/integration/api/SchematicApiTest.cpp; the live run of the beacon-like design is live_schematic.py.
"""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Any

import pytest
from live_schematic import ops_of, transactions
from perfboard.engine.v2 import perfboard_engine_pb2 as pb
from pydantic import TypeAdapter, ValidationError

from perfboard_mcp import playbook, saving, schematic, tools
from perfboard_mcp.calculators import Source
from perfboard_mcp.engine import EngineError, repo_root
from perfboard_mcp.schematic import (
    AddSheet,
    AddSymbol,
    Connect,
    Disconnect,
    MarkNoConnect,
    NameNet,
    Pin,
    RemoveSymbol,
    SchOp,
    SetFields,
)
from perfboard_mcp.server import build_server
from perfboard_mcp.tools import Workbench

pytestmark = pytest.mark.anyio

SYMBOL = '(symbol "Device:R" (pin passive line (at 0 3.81 270) (length 1.27) (number "1")))'
BRANCH = pb.BranchRef(session_id="s", branch_id="main")
SHEET_VIEW = {"sheet": "/", "sheets": ["/", "/power/"], "parts": [], "nets": []}


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


class FakeEngine:
    """The engine calls of the schematic tools: records what it was sent, answers what the test set."""

    def __init__(self, address: str) -> None:
        self.opened: list[tuple[str, Path | None]] = []
        self.closed: list[str] = []
        self.sent: list[Any] = []
        self.read_only = False
        self.apply_result = pb.ApplyResult(committed=True, new_revision=1)
        self.erc = pb.CheckReport()
        self.export = pb.ExportResponse()
        self.export_asks: list[tuple[str, bool]] = []
        self.view: dict[str, Any] = SHEET_VIEW
        self.undo_result = pb.ApplyResult(committed=True, new_revision=7)
        self.layout_result = pb.ApplyResult(committed=True, new_revision=2)

    async def open_schematic(self, name: str = "", project: Path | None = None) -> pb.SessionInfo:
        self.opened.append((name, project))
        return pb.SessionInfo(
            session_id="s",
            main_branch_id="main",
            kind=pb.SESSION_KIND_SCHEMATIC,
            is_read_only=self.read_only,
        )

    async def open_session(self, board: Path) -> pb.SessionInfo:
        return pb.SessionInfo(session_id="b", main_branch_id="main")

    async def close_session(self, session_id: str) -> None:
        self.closed.append(session_id)

    async def close(self) -> None:
        pass

    async def query(self, request: pb.QueryRequest) -> pb.QueryResponse:
        self.sent.append(request)
        view = dict(self.view)
        if request.HasField("sheet"):  # each list cut to max_items, as the engine does
            view = {k: v[: request.max_items] if isinstance(v, list) else v for k, v in view.items()}
            return pb.QueryResponse(summary="sheet /", items_json=json.dumps(view).encode())
        return pb.QueryResponse(summary="0 parts", items_json=b'{"footprints": []}')

    async def run_drc(self, branch: pb.BranchRef, **_: Any) -> pb.CheckReport:
        return pb.CheckReport()

    async def apply_schematic(self, transaction: pb.SchematicTransaction) -> pb.ApplyResult:
        self.sent.append(transaction)
        return self.apply_result

    async def layout_schematic(self, branch: pb.BranchRef, sheets: Any) -> pb.ApplyResult:
        self.sent.append(pb.LayoutSchematicRequest(branch=branch, sheets=list(sheets)))
        return self.layout_result

    async def run_erc(self, branch: pb.BranchRef) -> pb.CheckReport:
        self.sent.append(branch)
        return self.erc

    async def render(self, request: pb.RenderRequest) -> pb.RenderResponse:
        self.sent.append(request)
        return pb.RenderResponse(image=b"\x89PNG....", summary="PNG 1200 x 849 px, 72 dpi, schematic sheet /")

    async def undo(self, request: pb.UndoRequest) -> pb.ApplyResult:
        self.sent.append(request)
        return self.undo_result

    async def export_kicad(
        self, branch: pb.BranchRef, kicad_target: str = "", accept_loss: bool = False
    ) -> pb.ExportResponse:
        self.sent.append(branch)
        self.export_asks.append((kicad_target, accept_loss))
        return self.export


async def opened(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, project: str = ""
) -> tuple[Workbench, FakeEngine]:
    """A Workbench on the fake engine with a new schematic named "beacon" open (or `project`)."""
    monkeypatch.setattr(tools, "Engine", FakeEngine)
    bench = Workbench(tmp_path, Path("no-engine"), "fake")
    await bench.open_schematic("" if project else "beacon", project)
    engine = bench._engine
    assert isinstance(engine, FakeEngine)
    return bench, engine


# --- the ops: the tool's shape into the engine's


def test_each_op_becomes_the_engines_op() -> None:
    source = Source(kind="datasheet", title="W25Q16JV", locator="p. 6, Table 1")
    ops: list[SchOp] = [
        AddSheet(op="add_sheet", name="power"),
        AddSymbol(
            op="add_symbol", id="r", prefix="R", symbol_text=SYMBOL, sheet="power", fields={"Value": "10k"}
        ),
        AddSymbol(op="add_symbol", prefix="R", library_name="Device:R"),
        SetFields(op="set_fields", part="@r", fields={"MPN": "x"}),
        Connect(
            op="connect", net="SDA", pins=[Pin(part="@r", pin="1")], sources=[source], rationale="pull-up"
        ),
        Disconnect(op="disconnect", pins=[Pin(part="R1", pin="1")]),
        NameNet(op="name_net", old_name="SDA", new_name="I2C_SDA"),
        MarkNoConnect(op="mark_no_connect", pin=Pin(part="U1", pin="7")),
        RemoveSymbol(op="remove_symbol", part="R2"),
    ]
    made = schematic.transaction(BRANCH, ops, "")
    assert made.intent == "change the schematic"
    assert not made.allow_partial  # all or nothing
    assert [op.op_id for op in made.ops] == ["op1", "r", "op3", "op4", "op5", "op6", "op7", "op8", "op9"]
    assert [op.WhichOneof("kind") for op in made.ops] == [
        "add_sheet", "add_symbol", "add_symbol", "set_fields", "connect", "disconnect", "name_net",
        "mark_no_connect", "remove_symbol",
    ]  # fmt: skip
    added = made.ops[1].add_symbol
    assert (added.refdes_prefix, added.symbol_text, added.symbol_lib_id, added.sheet) == (
        "R",
        SYMBOL,
        "",
        "power",
    )
    assert dict(added.fields) == {"Value": "10k"}
    assert made.ops[2].add_symbol.symbol_lib_id == "Device:R"
    assert made.ops[3].set_fields.symbol.refdes == "@r"
    connect = made.ops[4]
    assert (connect.connect.net, connect.connect.pins[0].refdes, connect.connect.pins[0].pin) == (
        "SDA",
        "@r",
        "1",
    )
    assert (connect.rationale, connect.sources[0].locator) == ("pull-up", "p. 6, Table 1")
    assert made.ops[7].mark_no_connect.pin.pin == "7"
    assert made.ops[8].remove_symbol.symbol.refdes == "R2"


def test_a_symbol_needs_its_text_or_a_library_name_not_both() -> None:
    both = AddSymbol(op="add_symbol", prefix="R", symbol_text=SYMBOL, library_name="Device:R")
    neither = AddSymbol(op="add_symbol", prefix="R")
    for op in (both, neither):
        with pytest.raises(ValueError, match="either as symbol_text"):
            schematic.transaction(BRANCH, [op], "x")
    with pytest.raises(ValueError, match="at least one op"):
        schematic.transaction(BRANCH, [], "x")


def test_an_op_of_unknown_kind_is_refused_by_its_schema() -> None:
    with pytest.raises(ValidationError):
        TypeAdapter[SchOp](SchOp).validate_python({"op": "add_bus", "name": "D[0..7]"})


def test_every_transaction_of_the_beacon_like_design_maps_op_for_op() -> None:
    """The live run's converter: each of the 11 transactions keeps every op, its id, kind and pins."""
    design = transactions()
    assert len(design) == 11
    for given in design:
        made = schematic.transaction(BRANCH, ops_of(given), given["intent"])
        assert [op.op_id for op in made.ops] == [op["op_id"] for op in given["ops"]]
        for op, sent in zip(given["ops"], made.ops, strict=True):
            kind = sent.WhichOneof("kind")
            assert kind in op
            if kind == "connect":
                assert [(p.refdes, p.pin) for p in sent.connect.pins] == [
                    (p["ref"], p["pin"]) for p in op["connect"]["pins"]
                ]
            if kind == "add_symbol":
                assert sent.add_symbol.symbol_text == op["add_symbol"]["symbol_text"]
                assert dict(sent.add_symbol.fields) == op["add_symbol"]["fields"]


def test_names_are_plain() -> None:
    assert schematic.check_name("beacon-1.v2", "x") == "beacon-1.v2"
    for bad in ("", ".hidden", "a/b", "..", "x" * 65, "a b"):
        with pytest.raises(ValueError, match="letters, digits"):
            schematic.check_name(bad, "x")


def test_a_project_must_be_inside_the_folder(tmp_path: Path) -> None:
    (tmp_path / "p").mkdir()
    (tmp_path / "p" / "p.kicad_pro").write_text("{}")
    assert schematic.project_path(tmp_path, "p/p.kicad_pro") == tmp_path / "p" / "p.kicad_pro"
    assert schematic.project_path(tmp_path, "p") == tmp_path / "p"
    with pytest.raises(ValueError, match="outside"):
        schematic.project_path(tmp_path / "p", "..")
    with pytest.raises(ValueError, match="no schematic project"):
        schematic.project_path(tmp_path, "p/missing.kicad_sch")
    assert "1 KiCad projects" in schematic.projects_answer(tmp_path)
    assert "p/p.kicad_pro" in schematic.projects_answer(tmp_path)


# --- the tools on a fake engine


async def test_open_a_new_schematic_or_a_project_read_only(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    assert engine.opened == [("beacon", None)]
    with pytest.raises(ValueError, match="not both"):
        await bench.open_schematic("a", "b")
    assert "To draw a new schematic" in await bench.open_schematic("", "")
    (tmp_path / "old").mkdir()
    engine.read_only = True
    answer = await bench.open_schematic("", "old")
    assert engine.closed == ["s"]  # the first schematic was closed
    assert engine.opened[-1] == ("", tmp_path / "old")
    assert "opened old: revision 0; sheets: /, /power/" in answer
    assert "READ_ONLY_PROJECT" in answer
    assert "save_schematic" in answer.splitlines()[-1]
    with pytest.raises(ValueError, match="nothing to undo"):
        await bench.undo_schematic(0)


async def test_a_board_and_a_schematic_are_never_open_together(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    (tmp_path / "b.kicad_pcb").write_text("(kicad_pcb (version 20241229))")
    await bench.open_board("b.kicad_pcb")
    assert engine.closed == ["s"]
    with pytest.raises(EngineError, match="NO_SCHEMATIC"):
        await bench.run_erc(5)
    await bench.open_schematic("again", "")
    assert engine.closed == ["s", "b"]
    with pytest.raises(EngineError, match="NO_BOARD"):
        await bench.metrics()


async def test_a_design_with_changes_not_saved_is_closed_only_when_told(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """Nothing is lost without the AI saying so: a schematic's work can't be brought back (B536)."""
    bench, engine = await opened(tmp_path, monkeypatch)
    engine.apply_result = pb.ApplyResult(committed=True, new_revision=2)
    await bench.apply_schematic([AddSheet(op="add_sheet", name="x")], "")
    (tmp_path / "b.kicad_pcb").write_text("(kicad_pcb (version 20241229))")
    for switch in (bench.open_board("b.kicad_pcb"), bench.open_schematic("other", "")):
        with pytest.raises(EngineError) as refused:
            await switch
        assert refused.value.code == "UNSAVED_DESIGN"
        assert "the new schematic 'beacon' (revision 2) has changes not saved" in refused.value.message
        assert "can't be brought back" in refused.value.message
        assert "save_schematic" in refused.value.hint and "discard" in refused.value.hint
    assert engine.closed == []  # still open, as it was
    # Saved: closed without a word more than its name.
    engine.export = pb.ExportResponse(files={"beacon.kicad_sch": b"x"})
    await bench.save_schematic("kept")
    answer = await bench.open_board("b.kicad_pcb")
    assert answer.endswith("closed the new schematic 'beacon' (revision 2)")
    # A board with changes is kept from a schematic, unless discarded; it closes with a plain line.
    board = bench._open
    assert board is not None
    board.history.changed(4)
    with pytest.raises(
        EngineError, match=re.escape("the board b.kicad_pcb (revision 4) has changes not saved")
    ):
        await bench.open_schematic("next", "")
    answer = await bench.open_schematic("next", "", discard=True)
    assert (
        "closed the board b.kicad_pcb (revision 4): its changes since the last save were discarded" in answer
    )
    # A schematic with changes, discarded by name.
    await bench.apply_schematic([AddSheet(op="add_sheet", name="y")], "")
    answer = await bench.open_board("b.kicad_pcb", discard=True)
    assert (
        "closed the new schematic 'next' (revision 2): its changes since the last save were discarded"
        in answer
    )
    # One board for another is never refused (the launch's rule).
    assert bench._open is not None
    bench._open.history.changed(5)
    await bench.open_board("b.kicad_pcb")


async def test_a_refused_undo_shows_the_proofs_findings(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    engine.apply_result = pb.ApplyResult(committed=True, new_revision=3)
    await bench.apply_schematic([AddSheet(op="add_sheet", name="x")], "")
    engine.undo_result = pb.ApplyResult(
        committed=False,
        new_revision=3,
        transaction_error=pb.ErrorInfo(code="PROOF_FAILED", message="the replay's drawing differs"),
        new_findings=[pb.Finding(checker="netlist_proof", type="split_net", message="GND is split")],
    )
    with pytest.raises(EngineError) as refused:
        await bench.undo_schematic(1)
    assert refused.value.code == "PROOF_FAILED"
    assert "* split_net: GND is split" in refused.value.message


async def test_no_schematic_open(tmp_path: Path) -> None:
    bench = Workbench(tmp_path, Path("no-engine"), "fake")
    with pytest.raises(EngineError) as refused:
        await bench.apply_schematic([AddSheet(op="add_sheet", name="x")], "")
    assert refused.value.code == "NO_SCHEMATIC"
    assert "open_schematic" in refused.value.hint


async def test_an_accepted_call_says_references_notes_flags_and_the_proof(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    engine.apply_result = pb.ApplyResult(
        committed=True,
        new_revision=3,
        results=[
            pb.OpResult(op_id="add_J1", status=pb.OpResult.STATUS_OK, reference="J1"),
            pb.OpResult(
                op_id="n1",
                status=pb.OpResult.STATUS_OK,
                notes=["pin J1.1 is on +BATT already: nothing changed"],
            ),
            pb.OpResult(op_id="rm", status=pb.OpResult.STATUS_OK, nets_left_short=["SDA"]),
        ],
        pwr_flags=[
            pb.PwrFlagNote(
                net="+BATT",
                pin=pb.PinRef(refdes="J1", pin="1"),
                reference="#FLG01",
                why="no power_out pin; fed through J1.1",
            )
        ],
    )
    answer = await bench.apply_schematic([AddSheet(op="add_sheet", name="power")], "the battery")
    assert answer.splitlines()[0] == (
        "revision 3: 3 ops applied (the battery); the proof passed: KiCad's netlist of the drawing "
        "equals the design"
    )
    assert "parts added: J1 (add_J1)" in answer
    assert "- n1; pin J1.1 is on +BATT already: nothing changed" in answer
    assert "- rm; nets left with one pin: SDA" in answer
    assert "PWR_FLAG #FLG01 added on +BATT at J1.1: no power_out pin; fed through J1.1" in answer
    sent = engine.sent[-1]
    assert isinstance(sent, pb.SchematicTransaction)
    assert sent.branch == BRANCH and sent.intent == "the battery"


async def test_a_refusal_names_each_op_and_the_proofs_findings(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    engine.apply_result = pb.ApplyResult(
        committed=False,
        new_revision=0,
        transaction_error=pb.ErrorInfo(code="PROOF_FAILED", message="the drawing differs", hint="report it"),
        results=[
            pb.OpResult(
                op_id="c1",
                status=pb.OpResult.STATUS_REJECTED,
                error=pb.ErrorInfo(
                    code="PIN_ON_OTHER_NET", message="R1.1 is on SCL", hint="disconnect it first"
                ),
            )
        ],
        new_findings=[
            pb.Finding(checker="netlist_proof", type="split_net", message="SDA is split: R1.1 | U1.3")
        ],
    )
    with pytest.raises(EngineError) as refused:
        await bench.apply_schematic([AddSheet(op="add_sheet", name="x")], "")
    assert refused.value.code == "PROOF_FAILED"
    text = refused.value.message
    assert text.startswith("nothing changed: PROOF_FAILED: the drawing differs (hint: report it)")
    assert "- c1: PIN_ON_OTHER_NET: R1.1 is on SCL (hint: disconnect it first)" in text
    assert "* split_net: SDA is split: R1.1 | U1.3" in text
    assert "the engine's drawing failing" in text
    # Nothing changed: an undo still has nothing to go back to.
    with pytest.raises(ValueError, match="nothing to undo yet"):
        await bench.undo_schematic(0)


async def test_undo_goes_to_an_earlier_revision(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    engine.apply_result = pb.ApplyResult(committed=True, new_revision=6)
    await bench.apply_schematic([AddSheet(op="add_sheet", name="x")], "")
    for bad in (-1, 6, 9):
        with pytest.raises(ValueError, match="to_revision must be 0 to 5"):
            await bench.undo_schematic(bad)
    answer = await bench.undo_schematic(2)
    assert answer.startswith("revision 7: the design and drawing of revision 2 again")
    request = engine.sent[-1]
    assert isinstance(request, pb.UndoRequest)
    assert (request.to_revision, request.intent, request.HasField("checks")) == (2, "", False)  # both refused
    with pytest.raises(ValueError, match="0 to 6"):
        await bench.undo_schematic(7)


def _finding(severity: pb.Finding.Severity.ValueType, kind: str, items: list[pb.SchItem]) -> pb.Finding:
    return pb.Finding(
        checker="erc",
        type=kind,
        severity=severity,
        message=f"{kind} here",
        sheet_path="/power/",
        location=pb.Vec2(x_nm=25_400_000, y_nm=12_700_000),
        sch_items=items,
    )


async def test_erc_counts_errors_and_warnings_apart_and_never_hides_a_skipped_check(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    error, warning = pb.Finding.SEVERITY_ERROR, pb.Finding.SEVERITY_WARNING
    pin = pb.SchItem(kind="pin", ref="U2", pin="5")
    engine.erc = pb.CheckReport(
        errors=2,
        warnings=3,
        counts=[
            pb.FindingCount(type="lib_symbol_issues", warnings=3),
            pb.FindingCount(type="power_pin_not_driven", errors=2),
        ],
        findings=[
            _finding(warning, "lib_symbol_issues", [pb.SchItem(kind="symbol", ref="R1")]),
            _finding(error, "power_pin_not_driven", [pin, pb.SchItem(kind="label", text="VDD")]),
            _finding(warning, "lib_symbol_issues", []),
            _finding(error, "power_pin_not_driven", [pb.SchItem(kind="other", description="Wire")]),
            _finding(warning, "lib_symbol_issues", []),
        ],
        types_not_checked=[
            pb.TypeNotChecked(
                type="footprint_link_issues",
                reason=pb.NOT_CHECKED_REASON_NEEDS_FOOTPRINTS,
                why="needs the footprint libraries (B513)",
            )
        ],
        board_disabled_rules=["similar_labels"],
        excluded_counts=[pb.FindingCount(type="pin_not_connected", warnings=1)],
    )
    answer = await bench.run_erc(3)
    lines = answer.splitlines()
    assert lines[:3] == [
        "ERC: 2 errors, 3 warnings",
        "- power_pin_not_driven: 2 errors",
        "- lib_symbol_issues: 3 warnings",
    ]
    assert "NOT checked: footprint_link_issues: needs the footprint libraries" in lines
    assert "turned off by the project: similar_labels" in lines
    assert "excluded by the project (the designer's choice, not counted above): pin_not_connected 1" in lines
    shown = [line for line in lines if line.startswith("* ")]
    assert len(shown) == 3 and shown[0].startswith(
        "* power_pin_not_driven (error) on /power/ at (25.4, 12.7) mm"
    )
    assert "[U2.5, label VDD]" in shown[0] and "[Wire]" in shown[1]
    assert lines[-1] == "... 2 more findings (max_findings)"
    assert engine.sent[-1] == BRANCH


async def test_the_sheet_view_is_cut_to_fit(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    engine.view = {"sheet": "/power/", "parts": [{"ref": f"R{i}", "value": "10k" * 10} for i in range(200)]}
    answer = await bench.schematic_sheet("power", 100)
    assert len(answer.encode()) <= 4096
    assert "note: cut to" in answer and "ask for fewer items" in answer
    request = engine.sent[-1]
    assert isinstance(request, pb.QueryRequest) and request.sheet == "power" and request.branch == BRANCH
    await bench.schematic_sheet("", 5)
    assert engine.sent[-1].sheet == "/"


async def test_a_picture_is_png_or_svg(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    with pytest.raises(ValueError, match="width_px must be 0"):
        await bench.render_sheet("power", "png", 99_999)
    image, summary = await bench.render_sheet("power", "png", 1568)
    assert image.startswith(b"\x89PNG") and summary.endswith("; 8 bytes")
    request = engine.sent[-1]
    assert (request.view, request.sheet, request.format, request.width_px) == (
        pb.RenderRequest.VIEW_SCHEMATIC, "power", pb.RenderRequest.FORMAT_PNG, 1568
    )  # fmt: skip
    await bench.render_sheet("", "svg", 800)
    assert (engine.sent[-1].format, engine.sent[-1].width_px, engine.sent[-1].sheet) == (
        pb.RenderRequest.FORMAT_SVG, 0, "/"
    )  # fmt: skip
    with pytest.raises(ValueError, match="png or svg"):
        await bench.render_sheet("", "pdf", 0)


async def test_save_writes_a_new_folder_and_says_what_it_is_not(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    engine.export = pb.ExportResponse(
        files={"beacon.kicad_sch": b"(kicad_sch)", "beacon.kicad_pro": b"{}", "sub/power.kicad_sch": b"(p)"},
        warnings=["the project's local settings (.kicad_prl: the editors' view state) are not copied"],
    )
    answer = await bench.save_schematic("first")
    folder = tmp_path / "perfboard-out" / "first"
    assert sorted(p.relative_to(folder).as_posix() for p in folder.rglob("*") if p.is_file()) == [
        "beacon.kicad_pro", "beacon.kicad_sch", "sub/power.kicad_sch",
    ]  # fmt: skip
    assert (folder / "sub" / "power.kicad_sch").read_bytes() == b"(p)"
    assert answer.startswith(f"saved into {tmp_path.name}/perfboard-out/first/ (a new folder")
    assert "- beacon.kicad_sch (11 bytes)" in answer
    assert schematic.PRL_NOT_COPIED in answer
    assert answer.count(".kicad_prl") == 1  # the engine's own note is said once, in our words
    assert schematic.OPENED_COPY not in answer  # a new schematic is not a copy of the user's files
    with pytest.raises(EngineError) as refused:
        await bench.save_schematic("first")
    assert refused.value.code == "SAVE_FAILED" and "there already" in refused.value.message
    assert (folder / "beacon.kicad_pro").read_bytes() == b"{}"  # untouched
    with pytest.raises(ValueError, match="letters, digits"):
        await bench.save_schematic("../out")


async def test_a_copy_of_an_opened_project_says_it_is_what_kicads_loading_made(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    (tmp_path / "old").mkdir()
    bench, engine = await opened(tmp_path, monkeypatch, project="old")
    engine.export = pb.ExportResponse(
        files={"old.kicad_sch": b"x"},
        warnings=[
            "old.kicad_sch was written by KiCad file version 20230121 (ours: 20250114); KiCad's load can "
            "change an older file, so this first copy may differ from it in more than its version (B516)"
        ],
    )
    answer = await bench.save_schematic("copy")
    assert schematic.OPENED_COPY in answer
    assert "note: old.kicad_sch was written by KiCad file version 20230121" in answer
    assert "B516" not in answer


def _written_for(target: str, version: int, files: dict[str, bytes]) -> pb.KicadDowngrade:
    return pb.KicadDowngrade(
        target=target, file_version=version, outcome=pb.KicadDowngrade.OUTCOME_WRITTEN, files=files
    )


async def test_a_new_schematic_is_saved_for_kicad_10_by_kicads_downgrade(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    older = {"beacon.kicad_sch": b"(kicad_sch\n\t(version 20260306)", "beacon.kicad_pro": b"{}"}
    engine.export = pb.ExportResponse(
        files={"beacon.kicad_sch": b"(kicad_sch\n\t(version 20261025)", "beacon.kicad_pro": b"{}"},
        downgrade=_written_for("KiCad 10.0", 20260306, older),
    )
    answer = await bench.save_schematic("ten")
    assert engine.export_asks == [("10.0", False)]
    folder = tmp_path / "perfboard-out" / "ten"
    assert (folder / "beacon.kicad_sch").read_bytes() == older["beacon.kicad_sch"]  # the copy for KiCad 10
    assert "Saved for KiCad 10.0 by KiCad's own downgrade (file 20260306)" in answer
    assert "a new schematic has no file of the user's to go by" in answer
    assert "Nothing was approximated or left out." in answer
    assert "Opens in: KiCad 10.0 or newer; KiCad 9.0 refuses them." in answer


async def test_an_opened_kicad_9_project_goes_back_as_kicad_9_files(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    (tmp_path / "old").mkdir()
    (tmp_path / "old" / "old.kicad_pro").write_text("{}")
    (tmp_path / "old" / "old.kicad_sch").write_text("(kicad_sch\n\t(version 20250114)\n)")
    bench, engine = await opened(tmp_path, monkeypatch, project="old")
    engine.export = pb.ExportResponse(
        files={"old.kicad_sch": b"(kicad_sch (version 20261025))"},
        downgrade=_written_for("KiCad 9.0", 20250114, {"old.kicad_sch": b"(kicad_sch (version 20250114))"}),
    )
    answer = await bench.save_schematic("nine")
    assert engine.export_asks == [("9.0", False)]
    assert "the oldest KiCad release that reads the user's files (version 20250114)" in answer
    assert "Opens in: KiCad 9.0 or newer." in answer


async def test_a_kicad_8_project_is_saved_for_the_oldest_release_that_reads_it(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    (tmp_path / "old").mkdir()
    (tmp_path / "old" / "old.kicad_pro").write_text("{}")
    (tmp_path / "old" / "old.kicad_sch").write_text("(kicad_sch\n\t(version 20231120)\n)")  # KiCad 8's
    bench, engine = await opened(tmp_path, monkeypatch, project="old")
    engine.export = pb.ExportResponse(
        files={"old.kicad_sch": b"(kicad_sch (version 20261025))"},
        downgrade=_written_for("KiCad 9.0", 20250114, {"old.kicad_sch": b"(kicad_sch (version 20250114))"}),
    )
    answer = await bench.save_schematic("eight")
    assert engine.export_asks == [("9.0", False)]
    assert "the oldest KiCad release that reads the user's files (version 20231120)" in answer
    assert "the release of the user's files" not in answer


async def test_a_lossy_copy_stays_newest_until_the_user_accepts_the_loss(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    with pytest.raises(ValueError, match="accept_loss answers a save_schematic answer"):
        await bench.save_schematic("x", accept_loss=True)
    newest = {"beacon.kicad_sch": b"(kicad_sch (version 20261025))"}
    lost = pb.DowngradeChange(kind=pb.DowngradeChange.KIND_LEAVE_OUT, feature="Net chains", count=1)
    engine.export = pb.ExportResponse(
        files=newest,
        downgrade=pb.KicadDowngrade(
            target="KiCad 10.0",
            file_version=20260306,
            outcome=pb.KicadDowngrade.OUTCOME_REFUSED_LOSS,
            changes=[lost],
            reason="Export would lose data",
        ),
    )
    answer = await bench.save_schematic("first")
    assert (tmp_path / "perfboard-out" / "first" / "beacon.kicad_sch").read_bytes() == newest[
        "beacon.kicad_sch"
    ]
    assert "KiCad 10.0 can't hold this schematic as it is: Net chains (1, left out)" in answer
    assert "call save_schematic again (a new folder) with accept_loss true" in answer
    assert "Opens in: a KiCad nightly (10.99)" in answer
    engine.export = pb.ExportResponse(
        files=newest,
        downgrade=pb.KicadDowngrade(
            target="KiCad 10.0",
            file_version=20260306,
            outcome=pb.KicadDowngrade.OUTCOME_WRITTEN,
            changes=[lost],
            files={"beacon.kicad_sch": b"(kicad_sch (version 20260306))"},
        ),
    )
    accepted = await bench.save_schematic("second", accept_loss=True)
    assert engine.export_asks[-1] == ("10.0", True)
    assert "With the losses the user accepted: Net chains (1, left out)." in accepted


async def test_a_nightlys_project_stays_in_the_newest_format(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    (tmp_path / "new").mkdir()
    (tmp_path / "new" / "new.kicad_sch").write_text("(kicad_sch (version 20261025))")
    bench, engine = await opened(tmp_path, monkeypatch, project="new/new.kicad_sch")
    engine.export = pb.ExportResponse(files={"new.kicad_sch": b"(kicad_sch (version 20261025))"})
    answer = await bench.save_schematic("x")
    assert engine.export_asks == [("", False)]
    assert (
        "Kept in the newest format only: the user's schematic files are newer than every KiCad release."
        in answer
    )
    with pytest.raises(ValueError, match="newest format"):
        await bench.save_schematic("y", accept_loss=True)


async def test_a_bad_export_name_writes_nothing(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    engine.export = pb.ExportResponse(files={"../escape.kicad_sch": b"x"})
    with pytest.raises(EngineError, match="not a plain path"):
        await bench.save_schematic("x")
    assert not (tmp_path / "perfboard-out" / "x").exists()
    assert not (tmp_path / "escape.kicad_sch").exists()


def test_save_named_takes_only_a_plain_folder_name(tmp_path: Path) -> None:
    for bad in ("../x", "a/b", ".hidden", "", ".."):
        with pytest.raises(saving.SaveError, match="not a plain folder name"):
            saving.save_named(tmp_path, bad, {"a.kicad_sch": b"x"})
    assert not (tmp_path / "perfboard-out" / "a").exists()


async def test_the_demo_folder_is_never_written(monkeypatch: pytest.MonkeyPatch) -> None:
    bench, _ = await opened(repo_root() / "third_party" / "kicad", monkeypatch)
    with pytest.raises(ValueError, match="third_party"):
        await bench.save_schematic("x")


# --- the tool sets


async def _names(**options: Any) -> set[str]:
    server = build_server(Workbench(Path("."), Path("no-engine"), None), **options)
    return {tool.name for tool in await server.list_tools()}


OP_KINDS = (
    "add_sheet", "add_symbol", "set_fields", "connect", "disconnect", "name_net", "mark_no_connect",
    "remove_symbol",
)  # fmt: skip
SCHEMATIC_TOOLS = {
    "open_schematic", "apply_schematic", "layout_schematic", "run_erc", "schematic_sheet", "render_sheet",
    "undo_schematic", "save_schematic",
}  # fmt: skip


async def test_the_schematic_tools_come_only_when_asked_for() -> None:
    assert not SCHEMATIC_TOOLS & await _names(tool_set="full")  # the launch's sets stay as they were
    full = await _names(tool_set="full", schematics=True)
    assert SCHEMATIC_TOOLS | {"schematic_playbook", "layout_playbook"} <= full
    assert "schematic_playbook" not in await _names(tool_set="full-no-playbook", schematics=True)
    assert not (SCHEMATIC_TOOLS | {"schematic_playbook"}) & await _names(tool_set="plain", schematics=True)
    unsaved = await _names(tool_set="full", schematics=True, save=False)
    assert "save_schematic" not in unsaved and "apply_schematic" in unsaved


# The image's tools as 0.1.0 shipped them (`mcp`: the full set, no Freerouting): 0.2.0 without `--schematic`
# must offer exactly these, with the same instructions.
IMAGE_TOOLS_0_1_0 = {
    "list_parts", "show_net", "show_unrouted", "show_regions", "show_decoupling", "move_parts", "undo",
    "check_drc", "metrics", "open_board", "place_parts", "refill_zones", "route_board", "picture",
    "check_physics", "calc_crystal_caps", "calc_regulator_heat", "calc_track_width", "calc_average_current",
    "calc_power_budget", "calc_battery_life", "save_board", "bug_report", "layout_playbook",
}  # fmt: skip


async def test_the_image_without_the_switch_offers_what_0_1_0_offered() -> None:
    bench = Workbench(Path("."), Path("no-engine"), None)
    default = build_server(bench, "full", freerouting=False)
    assert {tool.name for tool in await default.list_tools()} == IMAGE_TOOLS_0_1_0
    instructions = default.instructions or ""
    assert "schematic" not in instructions.lower()
    switched = build_server(bench, "full", freerouting=False, schematics=True)
    names = {tool.name for tool in await switched.list_tools()}
    assert names == IMAGE_TOOLS_0_1_0 | SCHEMATIC_TOOLS | {"schematic_playbook"}
    assert (switched.instructions or "").startswith(instructions)


def test_every_op_kind_of_the_proto_has_a_tool_op_or_is_refused_by_name() -> None:
    """A new SchOp kind in the proto must get a tool model, or be named here as one part 1 refuses."""
    refused = {"add_block", "add_sch_test_point"}  # UNSUPPORTED_OP in M8b-1 (B502, B506)
    # The proto's field for AddSchTestPoint is add_test_point.
    fields = pb.SchOp.DESCRIPTOR.oneofs_by_name["kind"].fields
    in_proto = {"add_sch_test_point" if f.name == "add_test_point" else f.name for f in fields}
    assert in_proto == set(OP_KINDS) | refused


async def test_open_board_names_the_schematic_only_beside_the_schematic_tools() -> None:
    for schematics in (False, True):
        server = build_server(Workbench(Path("."), Path("no-engine"), None), "full", schematics=schematics)
        tool = next(t for t in await server.list_tools() if t.name == "open_board")
        assert ("discard" in tool.input_schema["properties"]) is schematics
        assert ("schematic" in (tool.description or "")) is schematics


async def test_apply_schematics_schema_names_each_op_kind() -> None:
    server = build_server(Workbench(Path("."), Path("no-engine"), None), "full", schematics=True)
    tool = next(t for t in await server.list_tools() if t.name == "apply_schematic")
    text = json.dumps(tool.input_schema)
    for kind in OP_KINDS:
        assert f'"{kind}"' in text
    assert '"discriminator"' in text


# --- the schematic playbook

RULE = re.compile(
    r"^- \*\*Rule:\*\* (?P<rule>.+?)\n  - \*\*Why:\*\* (?P<why>.+?)\n  - \*\*Check:\*\* (?P<check>.+?)\n"
    r"  - \*\*Source:\*\* (?P<source>.+?)(?=\n- |\n\n|\Z)",
    re.MULTILINE | re.DOTALL,
)
CODE = re.compile(r"`([A-Z][A-Z_]{3,})`")
TOOL = re.compile(r"`([a-z]+_[a-z_]+)`")
ENGINE_SOURCES = (
    "src/perfboard/schematic",
    "src/perfboard/kicad_sch",
    "src/perfboard/kernel",
    "src/perfboard/api",
)


def test_every_schematic_rule_has_its_four_parts_and_each_section_fits() -> None:
    sections = playbook.sections("schematic")
    assert next(iter(sections)) == "order"
    for name, text in sections.items():
        assert len(text.encode()) <= 4096, name
        if name == "order":
            continue
        written = len(re.findall(r"^- \*\*Rule:\*\*", text, re.MULTILINE))
        assert written > 0 and len(RULE.findall(text)) == written, name
    assert len(playbook.answer("", "schematic").encode()) <= 4096


def test_every_code_the_schematic_playbook_names_is_the_engines() -> None:
    """A code in the playbook must be a string the engine's code has, so no rule names a refusal that can't
    come."""
    code = "".join(
        path.read_text(errors="replace")
        for folder in ENGINE_SOURCES
        for path in (repo_root() / folder).rglob("*.[ch]pp")
    )
    # A code has an underscore; these names in the text are not codes: a KiCad symbol and a net's name.
    named = {name for name in CODE.findall(playbook.whole("schematic")) if "_" in name} - {
        "PWR_FLAG",
        "LED_R",
    }
    assert len(named) >= 20
    missing = sorted(name for name in named if f'"{name}"' not in code)
    assert missing == []


async def test_every_tool_the_schematic_playbook_names_exists() -> None:
    tools_there = await _names(tool_set="full", schematics=True)
    # An op's fields, pin types and ERC's type keys.
    words = {"symbol_text", "library_name", "power_in", "power_out", "lib_symbol_issues", "pin_to_pin"}
    named = set(TOOL.findall(playbook.whole("schematic")))
    assert named - tools_there - set(OP_KINDS) - words == set()
