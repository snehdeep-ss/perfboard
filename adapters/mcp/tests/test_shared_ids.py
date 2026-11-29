"""L1-F3 (B612): a board with parts, tracks or vias whose ID is not their own opens with a plain warning,
and every tool that would change it (move_parts, refill_zones, place_parts, route_board) refuses with one
plain line before the engine is asked; the tools that only read go on. No engine: the facts are made here as
the engine gives them (SessionInfo.open_facts.shared_id_items); the engine's own refusal is
SessionSharedIdsTest's, and the real board's is test_open_warnings_engine.py's."""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Any

import pytest
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import answers, tools
from perfboard_mcp.engine import EngineError, repo_root
from perfboard_mcp.tools import Move, Workbench

pytestmark = pytest.mark.anyio

OUTLINE = pb.Box2(min=pb.Vec2(x_nm=0, y_nm=0), max=pb.Vec2(x_nm=30_000_000, y_nm=20_000_000))
PART = pb.SharedIdItem.KIND_PART
VIA = pb.SharedIdItem.KIND_VIA
# tests/boards/shared-ids, as the engine names it (OpenFactsTest pins the engine's side).
SHARED_IDS_BOARD = [
    pb.SharedIdItem(kind=PART, id="0", name="R1", is_zero_id=True),
    pb.SharedIdItem(kind=pb.SharedIdItem.KIND_TRACK, id="0", name="N1", is_zero_id=True),
    pb.SharedIdItem(kind=VIA, id="v", name="+5V"),
    pb.SharedIdItem(kind=VIA, id="v", name="GND"),
]
NAMED = "part R1 (all-zero ID), track on N1 (all-zero ID), via on +5V (shared ID), via on GND (shared ID)"
FIX = (
    "open the board in KiCad's PCB editor and save it there (KiCad gives repeated IDs new ones when it "
    "opens a board, as its Tools > Repair Board does), then open it here again; an item KiCad leaves with "
    "the all-zero ID needs a new one: cut a part and paste it back in the same place (a paste gives new "
    "IDs), or delete a track or via and draw it again"
)
# The engine's hint, in its header (one constant for every shared-ID refusal of the engine).
ENGINE_HEADER = repo_root() / "src/perfboard/kicad/OpenFacts.hpp"


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


def board_info(items: list[pb.SharedIdItem]) -> pb.SessionInfo:
    """A 2-layer board with an outline; `items` its parts, tracks and vias whose ID is not their own."""
    return pb.SessionInfo(
        session_id="s",
        main_branch_id="main",
        copper_layer_count=2,
        outline_box=OUTLINE,
        open_facts=pb.OpenFacts(project_file="b.kicad_pro", shared_id_items=items),
    )


def test_the_warning_names_the_items_and_how_to_fix_them() -> None:
    assert answers.open_warnings(board_info(SHARED_IDS_BOARD)) == [
        f"parts, tracks or vias whose ID is not their own ({NAMED}): every change is refused on this board "
        "(moving, placing, routing, refilling); the views, check_drc and picture still work, but a DRC "
        f"finding on one of these items may name the other. To fix it, {FIX}"
    ]


def test_the_fix_is_the_engines_word_for_word() -> None:
    """The adapter's fix and the engine's hint (kicad::k_sharedIdsFix) must not drift apart."""
    found = re.search(r"k_sharedIdsFix =\s*((?:\"[^\"]*\"\s*)+);", ENGINE_HEADER.read_text())
    assert found is not None
    assert "".join(re.findall(r'"([^"]*)"', found.group(1))) == answers.SHARED_ID_FIX == FIX


def test_a_board_whose_items_have_their_own_ids_gets_no_warning_and_no_refusal() -> None:
    info = board_info([])
    assert answers.open_warnings(info) == []
    assert answers.shared_ids_refusal(info.open_facts) is None
    assert answers.shared_ids_refusal(None) is None  # an engine older than L1-F3: the engine decides


def test_five_items_are_named_then_counted() -> None:
    many = [pb.SharedIdItem(kind=VIA, id="v", name=f"N{i}") for i in range(8)]
    refused = answers.shared_ids_refusal(board_info(many).open_facts)
    assert refused is not None
    assert "via on N4 (shared ID) and 3 more), and" in refused[1]
    assert "N5" not in refused[1]
    # A track with no net, and an arc, in plain words.
    odd = [
        pb.SharedIdItem(kind=pb.SharedIdItem.KIND_ARC, id="a", name="GND"),
        pb.SharedIdItem(kind=pb.SharedIdItem.KIND_TRACK, id="0", name="", is_zero_id=True),
    ]
    assert answers.shared_id_names(board_info(odd).open_facts) == (
        "arc on GND (shared ID), track with no net (all-zero ID)"
    )


def test_the_refusal_is_one_plain_line_with_the_reason_and_the_fix() -> None:
    refused = answers.shared_ids_refusal(board_info(SHARED_IDS_BOARD).open_facts)
    assert refused == (
        "SHARED_ITEM_IDS",
        f"nothing changed: this board has parts, tracks or vias whose ID is not their own ({NAMED}), and "
        "perfboard finds items by their ID to change, undo, check and record an edit, so an edit here could "
        "land on another item than the one meant",
        f"tell the user: {FIX}. The views, check_drc and picture still work",
    )
    assert all("\n" not in text for text in refused)


class FakeEngine:
    """The engine calls of the tools below; it records every call that would change the board."""

    changes: list[str] = []  # noqa: RUF012  (one list for the class: what the test reads)

    def __init__(self, address: str) -> None:
        pass

    async def open_session(self, board: Path) -> pb.SessionInfo:
        return board_info(SHARED_IDS_BOARD)

    async def close_session(self, session_id: str) -> None:
        pass

    async def close(self) -> None:
        pass

    async def query(self, request: pb.QueryRequest) -> pb.QueryResponse:
        view = {"footprints": [{"ref": "R1", "at": [10, 10]}, {"ref": "R2", "at": [20, 10]}]}
        return pb.QueryResponse(summary="2 parts", items_json=json.dumps(view).encode())

    async def run_drc(self, branch: pb.BranchRef, **_: Any) -> pb.CheckReport:
        return pb.CheckReport()

    async def apply(self, transaction: pb.Transaction) -> pb.ApplyResult:
        FakeEngine.changes.append("apply")
        return pb.ApplyResult()

    def place(self, job: pb.PlacementJob) -> Any:
        FakeEngine.changes.append("place")
        raise AssertionError("the placement job reached the engine")

    def route(self, job: pb.RouteJob) -> Any:
        FakeEngine.changes.append("route")
        raise AssertionError("the route job reached the engine")


async def no_progress(done: float, total: float, what: str) -> None:
    del done, total, what


async def test_every_tool_that_would_change_the_board_refuses_before_the_engine(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(tools, "Engine", FakeEngine)
    monkeypatch.setattr(FakeEngine, "changes", [])
    (tmp_path / "shared-ids.kicad_pcb").write_text("(kicad_pcb\n\t(version 20171130)\n)\n")
    bench = Workbench(tmp_path, Path("no-engine"), "fake")
    opened = await bench.open_board("shared-ids.kicad_pcb")
    assert f"- parts, tracks or vias whose ID is not their own ({NAMED}): " in opened
    changes = {
        "move_parts": bench.move_parts([Move(part="R1", turn_deg=90)], ""),
        "refill_zones": bench.refill_zones(),
        "place_parts": bench.place_parts([], [], 1, 10, "", no_progress),
        "route_board": bench.route_board("auto", 10, "", no_progress),
    }
    for tool, call in changes.items():
        with pytest.raises(EngineError) as refused:
            await call
        assert refused.value.code == "SHARED_ITEM_IDS", tool
        assert refused.value.message.startswith("nothing changed: this board has parts"), tool
    assert FakeEngine.changes == []  # the engine was never asked
    # What only reads goes on.
    assert "2 parts" in await bench.list_parts([], None, 10)
    assert await bench.check_drc(5)
    await bench.shutdown()
