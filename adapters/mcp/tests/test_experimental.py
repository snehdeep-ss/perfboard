"""Placement is experimental, said in words (L1-P3): the tool's text, the open answer's "Next:" line and the
playbook's order of work. The launch is "route and check the board you placed"; `place_parts` stays in, and
only when the user asks. `move_parts` (one move by hand) is not experimental. The plain tool set (the
head-to-head's plain arm, as it was measured) has no placement search and none of these words."""

from __future__ import annotations

from pathlib import Path

import pytest

from perfboard_mcp import playbook, tools
from perfboard_mcp.server import ToolSet, build_server
from perfboard_mcp.tools import Workbench

pytestmark = pytest.mark.anyio

# The head-to-head's plain arm: these ten tools, nothing else (D1-T17).
PLAIN_TOOLS = [
    "check_drc",
    "list_parts",
    "metrics",
    "move_parts",
    "open_board",
    "show_decoupling",
    "show_net",
    "show_regions",
    "show_unrouted",
    "undo",
]


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


async def _descriptions(tool_set: ToolSet) -> dict[str, str]:
    """Every tool's description as the AI reads it, on one line."""
    server = build_server(Workbench(Path("."), Path("no-engine"), None), tool_set)
    return {tool.name: " ".join((tool.description or "").split()) for tool in await server.list_tools()}


@pytest.mark.parametrize("tool_set", ["full", "full-no-playbook"])
async def test_place_parts_says_it_is_experimental_in_plain_words(tool_set: ToolSet) -> None:
    text = (await _descriptions(tool_set))["place_parts"]
    assert "experimental" in text.lower()
    # L1-P1: the copper check before the commit, and what it does not judge (B664)
    assert "KiCad's clearance, short and hole-clearance checks judge the parts it moved" in text
    assert '"not legal: copper"' in text
    assert "Pours, the old tracks and the other DRC types are not judged then" in text
    assert "not copper" not in text  # no longer true
    assert "it may refuse" in text  # a board packed tighter than our rule allows
    # L1-P2: the refusal says each part's rule and whether the board as given breaks it (B664)
    assert "a refusal names each part's rule and the other part" in text
    assert "already broke the rule before the job" in text
    assert "Always check the result" in text
    assert "route and check it as placed first" in text
    assert "place parts only when the user asks (a task that asks for placement counts as asking)" in text
    assert "has room" not in text  # not true today: legality looks at boxes, not copper


async def test_move_parts_and_the_router_are_not_called_experimental() -> None:
    for name, text in (await _descriptions("full")).items():
        assert ("experimental" in text.lower()) == (name == "place_parts"), name


async def test_the_plain_set_is_the_same_ten_tools_and_names_no_placement_search() -> None:
    texts = await _descriptions("plain")
    assert sorted(texts) == PLAIN_TOOLS
    assert "experimental" not in " ".join(texts.values()).lower()
    plain = build_server(Workbench(Path("."), Path("no-engine"), None), "plain")
    assert "experimental" not in (plain.instructions or "").lower()
    assert tools._NEXT[False] == "Next: list_parts, show_unrouted, show_decoupling, check_drc, move_parts."


def test_the_open_answer_offers_route_board_before_place_parts() -> None:
    line = tools._NEXT[True]
    assert line.index("route_board") < line.index("place_parts")
    assert "place_parts (experimental: only when the user asks)" in line


def test_the_playbook_says_route_first_and_place_only_when_asked() -> None:
    order = " ".join(playbook.sections()["order"].split())
    first_step = order.index("1. `open_board`")
    before = order[:first_step]
    assert "Route the board as the user placed it first" in before
    assert "only when the user asks (a task that asks for placement counts as asking)" in before
    assert "steps 3 and 4 are for then" in before
    assert "KiCad's clearance, short and hole-clearance checks judge the parts it moved" in before
    assert "Pours, the old tracks and the other DRC types are not judged then" in before
    assert "A refusal names each part's rule and the other part" in before  # L1-P2
    assert "already broke the rule before the job" in before
    assert "has room" not in before
    assert "experimental" in playbook.answer("")  # the index, the first thing the AI reads
