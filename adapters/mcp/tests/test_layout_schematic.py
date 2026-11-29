"""The re-layout tool, layout_schematic (M8b2-T8), with test_schematic.py's fake engine: the request it sends,
the words of its answer (the engine's note, each page that grew or shrank, that every part may have moved and
how to take it back), and its refusals (nothing changed). The engine's own side is
tests/integration/api/SchematicLayoutApiTest.cpp.
"""

from __future__ import annotations

from pathlib import Path

import pytest
from perfboard.engine.v2 import perfboard_engine_pb2 as pb
from test_schematic import opened

from perfboard_mcp.engine import EngineError
from perfboard_mcp.server import build_server
from perfboard_mcp.tools import Workbench

pytestmark = pytest.mark.anyio

NOTE = (
    "laid out anew at once by the tidy rules: the root page and sheet power; 12 part(s) placed anew, so "
    "every part on them may have moved; an undo brings the drawing before back"
)


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


async def test_the_re_layout_sends_the_sheets_and_says_what_moved(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    engine.layout_result = pb.ApplyResult(
        committed=True,
        new_revision=4,
        results=[pb.OpResult(op_id="layout", status=pb.OpResult.STATUS_OK, notes=[NOTE])],
        new_findings=[
            pb.Finding(
                checker="schematic_layout",
                type="page_shrunk",
                severity=pb.Finding.SEVERITY_INFO,
                message="the root page shrank from A2 to A3: laid out again, it fits A3",
            )
        ],
    )
    answer = await bench.layout_schematic(["/", "power"])
    request = engine.sent[-1]
    assert isinstance(request, pb.LayoutSchematicRequest)
    assert list(request.sheets) == ["/", "power"]
    assert request.branch.session_id == "s"
    assert answer.startswith(f"revision 4: {NOTE}; the proof passed")
    assert "- the root page shrank from A2 to A3: laid out again, it fits A3" in answer
    assert "undo_schematic to the revision before brings the old drawing back" in answer
    # The revision moved: an undo may now go back to 3, the drawing before the re-layout.
    engine.undo_result = pb.ApplyResult(committed=True, new_revision=5)
    assert (await bench.undo_schematic(3)).startswith("revision 5: the design and drawing of revision 3")


async def test_a_refused_re_layout_is_an_error_with_its_hint(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    bench, engine = await opened(tmp_path, monkeypatch)
    engine.layout_result = pb.ApplyResult(
        committed=False,
        new_revision=0,
        transaction_error=pb.ErrorInfo(
            code="UNKNOWN_SHEET",
            message='the design has no sheet "nope"',
            hint='name a sheet the design has: "/" (the root page), "power"; or name none to lay out '
            "every page",
        ),
        results=[pb.OpResult(op_id="layout", status=pb.OpResult.STATUS_SKIPPED)],
    )
    with pytest.raises(EngineError) as refused:
        await bench.layout_schematic(["nope"])
    assert refused.value.code == "UNKNOWN_SHEET"
    assert refused.value.message.startswith('nothing changed: UNKNOWN_SHEET: the design has no sheet "nope"')
    with pytest.raises(ValueError, match="nothing to undo yet"):
        await bench.undo_schematic(0)


async def test_the_tool_tells_the_ai_when_to_call_it_and_that_it_moves_every_part() -> None:
    server = build_server(Workbench(Path("."), Path("no-engine"), None), "full", schematics=True)
    tool = next(t for t in await server.list_tools() if t.name == "layout_schematic")
    words = " ".join((tool.description or "").split())
    assert "once the design is in and before a person looks" in words
    assert "not after every change" in words
    assert "moves EVERY part of the sheets it is given" in words
    assert "undo_schematic takes back" in words
    assert tool.input_schema["properties"]["sheets"]["default"] == []
