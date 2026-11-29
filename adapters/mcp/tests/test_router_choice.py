"""route_board with and without Freerouting (BACKLOG B494): the container image starts the adapter with
--no-freerouting, so its route_board offers perfboard's in-house router only, and a Freerouting route gets a
plain answer instead of the build tree's hint. Without the option nothing changes."""

from __future__ import annotations

import json
from pathlib import Path
from typing import Any

import pytest
from mcp.server.mcpserver.exceptions import ToolError

from perfboard_mcp import answers
from perfboard_mcp.__main__ import parse_args
from perfboard_mcp.engine import EngineError
from perfboard_mcp.server import build_server
from perfboard_mcp.tools import Workbench

pytestmark = pytest.mark.anyio


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


def _bench() -> Workbench:
    return Workbench(Path("."), Path("no-engine"), None)


async def _route_tool(freerouting: bool) -> dict[str, Any]:
    """route_board as the AI sees it: its description and its arguments' schema."""
    tools = await build_server(_bench(), "full", freerouting=freerouting).list_tools()
    tool = next(tool for tool in tools if tool.name == "route_board")
    return {"description": tool.description or "", "schema": tool.input_schema}


async def test_by_default_both_routers_and_rip_up_are_offered() -> None:
    tool = await _route_tool(freerouting=True)
    properties = tool["schema"]["properties"]
    assert properties["router"]["enum"] == ["in-house", "freerouting"]
    assert "rip_up" in properties["existing_tracks"]["enum"]
    assert "Freerouting" in tool["description"]


async def test_without_freerouting_its_name_and_rip_up_are_gone() -> None:
    tool = await _route_tool(freerouting=False)
    assert "freerouting" not in json.dumps(tool).lower()
    assert "rip_up" not in tool["schema"]["properties"]["existing_tracks"]["enum"]
    assert "perfboard's in-house router" in tool["description"]


async def test_the_option_changes_no_other_tool() -> None:
    names = [
        [tool.name for tool in await build_server(_bench(), "full", freerouting=choice).list_tools()]
        for choice in (True, False)
    ]
    assert names[0] == names[1]


async def test_a_router_named_anyway_gets_the_plain_answer_and_nothing_runs(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    bench = _bench()

    async def never(*_: object) -> str:
        raise AssertionError("route_board ran")

    monkeypatch.setattr(bench, "route_board", never)
    server = build_server(bench, "full", freerouting=False)
    with pytest.raises(ToolError) as refused:
        await server.call_tool("route_board", {"router": "freerouting"})
    assert str(refused.value).endswith(
        answers.NO_FREEROUTING
    )  # the SDK puts "Error executing tool ..." first


async def test_the_engines_router_unavailable_becomes_the_plain_answer(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    bench = _bench()

    async def unavailable(*_: object) -> str:
        raise EngineError(
            "ROUTER_UNAVAILABLE",
            "no Freerouting at /opt/tools/freerouting-2.5.0-linux-x64/bin/freerouting",
            "run scripts/get-freerouting.sh: it fetches the pinned Freerouting into build/tools/",
        )

    monkeypatch.setattr(bench, "route_board", unavailable)
    with pytest.raises(ToolError) as refused:
        await build_server(bench, "full", freerouting=False).call_tool("route_board", {})
    assert str(refused.value).endswith(
        answers.NO_FREEROUTING
    )  # the SDK puts "Error executing tool ..." first
    assert "scripts/" not in str(refused.value)
    assert "build perfboard from source" in str(refused.value)


async def test_with_freerouting_the_engines_own_words_stay(monkeypatch: pytest.MonkeyPatch) -> None:
    bench = _bench()

    async def unavailable(*_: object) -> str:
        raise EngineError(
            "ROUTER_UNAVAILABLE", "no Freerouting at build/tools", "run scripts/get-freerouting.sh"
        )

    monkeypatch.setattr(bench, "route_board", unavailable)
    with pytest.raises(ToolError, match=r"scripts/get-freerouting\.sh"):
        await build_server(bench, "full").call_tool("route_board", {"router": "freerouting"})


def test_the_option_is_off_unless_given() -> None:
    assert not parse_args([]).no_freerouting
    assert parse_args(["--no-freerouting"]).no_freerouting
