"""The launch plan's exit check 8 (L1-T4), with the built engine: cm5 (6 layers), RoyalBlue54L-Feather (a
pair) and a board from a newer KiCad each get their warning or refusal at open, before any change;
multichannel and One-Air-Max get none. L1-F3: a board with shared IDs gets its warning and every change
refused. Run with `pytest -m engine` (scripts/smoke.sh does)."""

from __future__ import annotations

import shutil
from pathlib import Path

import pytest
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import answers
from perfboard_mcp.engine import EngineError, default_engine_binary, repo_root
from perfboard_mcp.tools import Move, Workbench

pytestmark = [pytest.mark.engine, pytest.mark.anyio]

DEMOS = repo_root() / "third_party/kicad/demos"
CLAIMED = (
    "multichannel/multichannel_mixer.kicad_pcb",
    "multichannel/multichannel_mixer-unrouted.kicad_pcb",
    "openair-max/One-Air-Max.kicad_pcb",
)
WARNINGS = "warnings (tell the user about them before any change):"


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


async def test_cm5_and_royalblue_are_warned_and_the_claimed_boards_are_not() -> None:
    bench = Workbench(DEMOS, default_engine_binary(), None)
    try:
        cm5 = await bench.open_board("cm5_minima/CM5_MINIMA_3.kicad_pcb")
        assert cm5.startswith("opened cm5_minima/CM5_MINIMA_3.kicad_pcb: 6 copper layers,")
        assert f"\n{WARNINGS}\n- 6 copper layers: perfboard is made and measured for 2- and 4-layer" in cm5
        assert "\n- pair or length rules (net class 100ohm: " in cm5
        royalblue = await bench.open_board("royalblue54L_feather/RoyalBlue54L-Feather.kicad_pcb")
        # 8 copper layers, so its first warning is the layers'; the pair's comes after it.
        assert f"\n{WARNINGS}\n- 8 copper layers:" in royalblue
        assert (
            "\n- pair or length rules (net class USB_DIFF: pair width 0.125 mm, gap 0.203 mm, "
            "1 pair, /Debugger/D+ and /Debugger/D-): perfboard routes each of these nets alone" in royalblue
        )
        for board in CLAIMED:
            text = await bench.open_board(board)
            assert WARNINGS not in text, text
            assert "\n- " not in text, text
    finally:
        await bench.shutdown()


async def test_a_board_from_a_newer_kicad_is_refused_with_both_versions(tmp_path: Path) -> None:
    newer = tmp_path / "ecc83" / "ecc83-pp.kicad_pcb"
    newer.parent.mkdir()
    shutil.copy(DEMOS / "ecc83/ecc83-pp.kicad_pro", newer.with_suffix(".kicad_pro"))
    text = (DEMOS / "ecc83/ecc83-pp.kicad_pcb").read_text()
    version = answers.board_file_version(text.encode())
    newer.write_text(text.replace(f"(version {version})", "(version 20991231)", 1))
    bench = Workbench(tmp_path, default_engine_binary(), None)
    try:
        with pytest.raises(EngineError, match="BOARD_TOO_NEW") as refused:
            await bench.open_board("ecc83/ecc83-pp.kicad_pcb")
        assert "is board file version 20991231" in refused.value.message
        assert f"reads board files up to version {answers.NEWEST_FILE_VERSION}" in refused.value.message
        # The same file at our own version opens: only the version refused it.
        newer.write_text(text.replace(f"(version {version})", f"(version {answers.NEWEST_FILE_VERSION})", 1))
        assert (await bench.open_board("ecc83/ecc83-pp.kicad_pcb")).startswith(
            "opened ecc83/ecc83-pp.kicad_pcb"
        )
    finally:
        await bench.shutdown()


async def no_progress(done: float, total: float, what: str) -> None:
    del done, total, what


async def test_a_board_with_shared_ids_is_warned_and_every_change_is_refused_twice() -> None:
    """L1-F3 (B612): tests/boards/shared-ids (its README) gets the warning at open; each tool that would
    change it refuses with SHARED_ITEM_IDS before the engine is asked; and the engine refuses such a change by
    itself (an edit sent past the adapter, as the harness would), the board unchanged."""
    bench = Workbench(repo_root() / "tests/boards", default_engine_binary(), None)
    try:
        opened = await bench.open_board("shared-ids/shared-ids.kicad_pcb")
        assert (
            f"\n{WARNINGS}\n- parts, tracks or vias whose ID is not their own (part R1 (all-zero ID), "
            "track on N1 (all-zero ID), via on +5V (shared ID), via on GND (shared ID)): " in opened
        )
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
        engine, branch = bench.engine_and_branch()
        turn = pb.Op(op_id="turn", rotate=pb.Rotate(item=pb.ItemRef(refdes="R1"), rotation_ddeg=900))
        result = await engine.apply(pb.Transaction(branch=branch, intent="past the adapter", ops=[turn]))
        assert not result.committed
        assert result.transaction_error.code == "SHARED_ITEM_IDS"
        assert "part R1 (all-zero ID), track on N1" in result.transaction_error.message
        assert "revision 0" in await bench.metrics()
        assert await bench.check_drc(5)  # reading goes on
        # Two parts with one ID: our model keeps parts by ID, so the engine refuses the open itself.
        with pytest.raises(EngineError) as not_opened:
            await bench.open_board("shared-ids/shared-parts.kicad_pcb")
        assert not_opened.value.code == "SHARED_ITEM_IDS"
        assert not_opened.value.message.startswith("not opened: two or more parts share one ID (part R")
        assert not_opened.value.hint == answers.SHARED_ID_FIX
        # serve goes on: a good board opens in the same engine.
        good = await bench.open_board("layer-rules/layer-rules.kicad_pcb")
        assert good.startswith("opened layer-rules/layer-rules.kicad_pcb: 2 copper layers,")
    finally:
        await bench.shutdown()
