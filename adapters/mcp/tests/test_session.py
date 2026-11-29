"""Exit check 18 (D1-T16): a scripted MCP client over stdio drives run.sh on multichannel: open -> place ->
route -> DRC -> picture in at most 90 s; 24 tools (17 for boards with check_physics, M5-T19; 6 calculators,
SK-T8; the playbook, SK-T9; 10 in plain); every text answer (views included) at most 4 KB; refusals the AI
can act on. SK exit check 6: each calculator, with no board open, gives each worked example's number. Exit
check 7: the AI reaches the playbook as a tool by section and as a prompt.

Needs the built engine (scripts/build.sh) and the pinned Freerouting (scripts/get-freerouting.sh); run with
`pytest -m engine` (scripts/smoke.sh does).
"""

from __future__ import annotations

import base64
import json
import subprocess
import time
from pathlib import Path
from typing import Any

import pytest
from calc_examples import examples, mismatches, tool_call
from mcp import Client
from mcp.client.stdio import StdioServerParameters
from mcp_types import CallToolResult

from perfboard_mcp.engine import default_engine_binary, repo_root

RUN = str(Path(__file__).resolve().parents[1] / "run.sh")
BOARD = "multichannel/multichannel_mixer-unrouted.kicad_pcb"
LIMIT = 4096
# Exit check 13's copper types: none may be an error after a route.
COPPER_TYPES = (
    "clearance",
    "shorting_items",
    "tracks_crossing",
    "hole_clearance",
    "track_dangling",
    "via_dangling",
)

pytestmark = [pytest.mark.engine, pytest.mark.anyio]


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


def text_of(result: CallToolResult) -> str:
    texts = [block.text for block in result.content if block.type == "text"]
    assert all(len(text.encode()) <= LIMIT for text in texts), [len(text.encode()) for text in texts]
    return "\n".join(texts)


def part_names(answer: str) -> list[str]:
    """The part names in a list_parts answer, in full or in the short form."""
    view = json.loads(answer.split("\n", 1)[1])
    if "parts" in view:
        return [row[0] for row in view["parts"]]
    return [p.get("name", p["ref"]) for p in view["footprints"]]


async def ignore_progress(progress: float, total: float | None, message: str | None) -> None:
    del progress, total, message


class Session:
    """Tool calls on one client, each answer checked to be at most 4 KB."""

    def __init__(self, client: Client) -> None:
        self._client = client

    async def ok(self, name: str, arguments: dict[str, Any]) -> CallToolResult:
        result = await self._client.call_tool(name, arguments, progress_callback=ignore_progress)
        assert not result.is_error, text_of(result)
        text_of(result)
        return result

    async def text(self, name: str, arguments: dict[str, Any]) -> str:
        return text_of(await self.ok(name, arguments))

    async def refused(self, name: str, arguments: dict[str, Any]) -> str:
        result = await self._client.call_tool(name, arguments)
        assert result.is_error, text_of(result)
        return text_of(result)


async def test_open_place_route_check_picture_in_90_seconds() -> None:
    start = time.monotonic()
    async with Client(StdioServerParameters(command=RUN)) as client:
        assert len((await client.list_tools()).tools) == 24
        session = Session(client)
        assert BOARD in await session.text("open_board", {})
        assert "114 parts" in await session.text("open_board", {"board": BOARD})
        crystal = next(example for example in examples() if "crystal_load" in example.request)
        assert not mismatches(
            crystal, await session.text(*tool_call(crystal.request))
        )  # the board stays open
        assert "legal: True" in await session.text("place_parts", {})
        routed = await session.text("route_board", {})
        assert "existing tracks: clear (parts moved" in routed
        assert "unrouted 0" in routed
        assert (await session.text("check_drc", {})).startswith("DRC: ")
        picture = await session.ok("picture", {"marks": ["drc", "decoupling"]})
        images = [block for block in picture.content if block.type == "image"]
        assert len(images) == 1
        assert base64.b64decode(images[0].data).startswith(b"\x89PNG")
        # A second route keeps the first one's tracks: they were made for this placement.
        assert "existing tracks: keep (no part moved" in await session.text("route_board", {})
    assert time.monotonic() - start <= 90


async def test_the_live_sessions_mixer_steps_route_without_copper_errors() -> None:
    """The user's live session (2026-10-31, D1-T16b): its placement, then R34 moved out of a full channel and
    the board routed from empty. Before the clearance margin a track ended 0.1994 mm from RV2's pad (the
    rule: 0.2)."""
    jacks_and_knobs = ["J1", "J5", "J6", "J7", "J8", "J9", *(f"RV{i}" for i in range(1, 17))]
    async with Client(StdioServerParameters(command=RUN)) as client:
        session = Session(client)
        await session.ok("open_board", {"board": BOARD})
        placed = await session.text("place_parts", {"fixed": jacks_and_knobs, "time_limit_s": 120})
        assert "legal: True" in placed
        # What the AI couldn't see then: where R34's pins go.
        assert '"pins":[["1","Net-(IC4B-OUT)"],' in await session.text("list_parts", {"parts": ["R34"]})
        r34 = {"part": "R34", "x_mm": 177, "y_mm": 136.75, "angle_deg": 0}
        await session.ok("move_parts", {"moves": [r34]})
        assert "existing tracks: clear (parts moved" in await session.text("route_board", {})
        drc = await session.text("check_drc", {"max_findings": 5})
        copper = [
            line
            for line in drc.splitlines()
            if line.startswith("- ") and line.endswith("(error)") and line[2:].split(":")[0] in COPPER_TYPES
        ]
        assert not copper, drc


async def test_views_and_refusals_stay_small_and_say_what_to_do() -> None:
    async with Client(StdioServerParameters(command=RUN, args=["--tools", "plain"])) as client:
        tools = {tool.name for tool in (await client.list_tools()).tools}
        assert len(tools) == 10
        assert not tools & {"place_parts", "route_board", "picture"}
        session = Session(client)
        assert "NO_BOARD" in await session.refused("metrics", {})
        refused = await session.refused("open_board", {"board": "../../README.md"})
        assert "outside the folder you gave perfboard" in refused  # B725's words
        await session.ok("open_board", {"board": BOARD})
        views: list[tuple[str, dict[str, Any]]] = [
            ("list_parts", {"max_items": 1000}),
            ("show_net", {"net": "GND", "max_items": 1000}),
            ("show_unrouted", {"max_items": 1000}),
            ("show_regions", {"max_items": 1000}),
            ("show_decoupling", {"max_items": 1000}),
            ("check_drc", {"max_findings": 1000}),
        ]
        for view, arguments in views:
            await session.ok(view, arguments)  # each at most 4 KB, however many items were asked for
        everything = await session.text("list_parts", {"max_items": 1000})
        assert "short form to fit 4 KB" in everything  # all 114 parts, each in one short row
        names = part_names(everything)
        assert len(names) == 114
        knobs = await session.text("list_parts", {"parts": ["RV*"]})
        assert part_names(knobs) == [f"RV{i}" for i in range(1, 17)]
        resistors = await session.text("list_parts", {"parts": ["R*"], "max_items": 1000})
        assert "short form to fit 4 KB" in resistors  # a long named list too
        assert all(name.startswith("R") for name in part_names(resistors))
        assert "no part matches 'RX*'; closest names:" in await session.refused(
            "list_parts", {"parts": ["RX*"]}
        )
        far = [{"part": name, "x_mm": 1e5, "y_mm": 1e5} for name in names]
        assert (await session.refused("move_parts", {"moves": far})).count("nothing changed") == 1
        twice = [{"part": "R1", "x_mm": 100}, {"part": "R1", "side": "bottom"}]
        assert "R1 named more than once" in await session.refused("move_parts", {"moves": twice})
        assert "no part named 'R999'" in await session.refused(
            "move_parts", {"moves": [{"part": "R999", "y_mm": 1}]}
        )
        assert "nothing to undo yet" in await session.refused("undo", {})


async def test_names_read_as_kicad_shows_them_and_are_taken_back_in_both_forms() -> None:
    """B837: pic_programmer's net KiCad keeps as "/VPP{slash}MCLR" reads "/VPP/MCLR" in every answer, and
    show_net takes either form. B723: check_drc names each item's kind ("reference text of")."""
    async with Client(StdioServerParameters(command=RUN, args=["--tools", "plain"])) as client:
        session = Session(client)
        await session.ok("open_board", {"board": "pic_programmer/pic_programmer.kicad_pcb"})
        as_read = await session.text("show_net", {"net": "/VPP/MCLR"})
        assert as_read == await session.text("show_net", {"net": "/VPP{slash}MCLR"})
        assert "/VPP/MCLR" in as_read
        views: list[tuple[str, dict[str, Any]]] = [
            ("show_unrouted", {"max_items": 1000}),
            ("check_drc", {"max_findings": 1000}),
        ]
        for view, arguments in views:
            assert "{slash}" not in await session.text(view, arguments), view
        await session.ok("open_board", {"board": BOARD})
        drc = await session.text("check_drc", {"max_findings": 1})
        assert "reference text of R3" in drc, drc


async def test_an_edit_says_what_it_made_new_and_its_undo_what_it_fixed() -> None:
    """M5-T9: every move and undo comes with the engine's quick DRC of it, against the last full DRC. B609
    (M5-T11): open_board runs one full DRC, so even the first move, before any check_drc, says what it made
    new or fixed."""
    async with Client(StdioServerParameters(command=RUN, args=["--tools", "plain"])) as client:
        session = Session(client)
        await session.ok("open_board", {"board": BOARD})
        before_any = await session.text("move_parts", {"moves": [{"part": "R1", "turn_deg": 90}]})
        assert "new or fixed isn't known" not in before_any
        assert "quick DRC of this change: " in before_any
        assert "NOT checked by this quick check" in before_any
        await session.ok("check_drc", {})
        r2 = json.loads((await session.text("list_parts", {"parts": ["R2"]})).split("\n", 1)[1])
        x_mm, y_mm = r2["footprints"][0]["at"]
        onto = await session.text("move_parts", {"moves": [{"part": "R1", "x_mm": x_mm, "y_mm": y_mm}]})
        assert "quick DRC of this change: " in onto
        assert any(line.startswith("+ new courtyards_overlap") and "R1" in line for line in onto.splitlines())
        assert "NOT checked by this quick check" in onto
        undone = await session.text("undo", {})
        assert any(line.startswith("- fixed courtyards_overlap") for line in undone.splitlines())


async def test_a_refill_makes_stale_pours_fresh_and_says_how_old_they_were() -> None:
    """M5-T10: after a move the pours are stale; refill_zones refills them as one revision and says what it
    did; a full check_drc then reads fresh pours, and undo takes the refill back."""
    async with Client(StdioServerParameters(command=RUN)) as client:
        session = Session(client)
        await session.ok("open_board", {"board": "openair-max/One-Air-Max.kicad_pcb"})
        moved = await session.text("move_parts", {"moves": [{"part": "C13", "turn_deg": 90}]})
        assert "copper pours are stale since revision 1" in moved
        assert "refill_zones refills them" in moved
        refilled = await session.text("refill_zones", {})
        assert refilled.startswith("revision 2: refilled ")
        assert "they were stale since revision 1, now fresh" in refilled
        assert "run check_drc with no parts" in refilled
        assert "copper fills are from before" not in await session.text("check_drc", {"max_findings": 1})
        undone = await session.text("undo", {})
        assert undone.startswith("revision 3: undid 1 change(s)")
        assert "copper pours are stale since revision 1" in undone


async def test_a_repeated_refdes_is_moved_by_its_unique_name() -> None:
    async with Client(StdioServerParameters(command=RUN, args=["--tools", "plain"])) as client:
        session = Session(client)
        await session.ok("open_board", {"board": "microwave/microwave.kicad_pcb"})
        name = next(n for n in part_names(await session.text("list_parts", {"max_items": 1000})) if "@" in n)
        moved = await session.text("move_parts", {"moves": [{"part": name, "turn_deg": 90}]})
        assert moved.startswith(f"revision 1: moved {name}")
        assert (await session.text("undo", {})).startswith("revision 2: undid 1 change(s)")


async def test_the_saved_journal_rebuilds_the_board_the_session_made(tmp_path: Path) -> None:
    """D1-T17 (B165): `--journal-out` keeps every change, so `perfboard-engine replay` rebuilds the board
    after the session is gone; the plain tools' answers name only their own tools; an existing file is never
    written over."""
    journal = tmp_path / "journal.jsonl"
    args = ["--tools", "plain", "--journal-out", str(journal)]
    async with Client(StdioServerParameters(command=RUN, args=args)) as client:
        session = Session(client)
        opened = await session.text("open_board", {"board": BOARD})
        assert "place_parts" not in opened and "route_board" not in opened and "picture" not in opened
        await session.ok("move_parts", {"moves": [{"part": "R1", "turn_deg": 90}]})
        await session.ok("move_parts", {"moves": [{"part": "C1", "x_mm": 150}]})
        await session.ok("undo", {})
    board = repo_root() / "third_party" / "kicad" / "demos" / BOARD
    replay = subprocess.run(
        [str(default_engine_binary()), "replay", str(board), str(journal)],
        capture_output=True, text=True, check=False, stdin=subprocess.DEVNULL,
    )  # fmt: skip
    assert '"fingerprint_match":true' in replay.stdout and '"entries_replayed":3' in replay.stdout
    refused = subprocess.run(
        [RUN, *args], capture_output=True, text=True, check=False, stdin=subprocess.DEVNULL
    )
    assert refused.returncode != 0 and "exists" in refused.stderr


async def test_each_calculator_gives_its_worked_examples_numbers_with_no_board_open() -> None:
    """SK exit check 6: every worked example through its tool, over stdio; a number with no source is refused
    with the engine's code and hint."""
    async with Client(StdioServerParameters(command=RUN)) as client:
        session = Session(client)
        for example in examples():
            tool, arguments = tool_call(example.request)
            assert not mismatches(example, await session.text(tool, arguments))
        crystal = next(example for example in examples() if "crystal_load" in example.request)
        tool, arguments = tool_call(crystal.request)
        arguments["stray_capacitance_pf"]["source"] = {"kind": "user", "locator": "here"}  # no title
        refused = await session.refused(tool, arguments)
        assert "SOURCE_MISSING: crystal_load.stray_capacitance_pf: no source title" in refused
        assert "(hint: cite where the number comes from" in refused


async def test_the_playbook_is_a_tool_by_section_and_a_prompt() -> None:
    """SK exit check 7. The full set has it; the plain set has neither the tool nor the prompt."""
    async with Client(StdioServerParameters(command=RUN)) as client:
        session = Session(client)
        index = await session.text("layout_playbook", {})
        assert "- crystals: Crystals" in index and "`open_board`" in index
        assert "Mount the crystal as close as possible" in await session.text(
            "layout_playbook", {"section": "crystals"}
        )
        assert "no section named 'nothing'; the sections: order," in await session.refused(
            "layout_playbook", {"section": "nothing"}
        )
        prompt = await client.get_prompt("layout_playbook")
        [message] = prompt.messages
        assert message.content.type == "text"
        assert "## crystals: Crystals" in message.content.text and "## radio:" in message.content.text
    async with Client(StdioServerParameters(command=RUN, args=["--tools", "plain"])) as client:
        assert "layout_playbook" not in {tool.name for tool in (await client.list_tools()).tools}
        assert not (await client.list_prompts()).prompts
