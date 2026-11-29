"""The calculators as tools (SK-T8): each worked example (tests/integration/requests/calc), given to its
tool, reaches the engine as the same CalculateRequest; the answers give every output's value, unit, formula
and source, the inputs' sources and calc_id, in at most 4 KB, and say how to get what didn't fit; and, with
the built engine, each worked example gives its source's number, and a bad input is a tool error with a code
and a hint.
"""

from __future__ import annotations

from pathlib import Path
from typing import Any

import pytest
from calc_examples import TOOLS, examples, mismatches, tool_call, value_at
from google.protobuf import json_format
from mcp.server.mcpserver.exceptions import ToolError
from mcp_types import CallToolResult
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import calculators
from perfboard_mcp.engine import default_engine_binary, repo_root
from perfboard_mcp.server import build_server
from perfboard_mcp.tools import Workbench

LIMIT = 4096
DEMOS = repo_root() / "third_party" / "kicad" / "demos"
OURS = {"kind": "user", "title": "what-if", "locator": "tests/test_calculators.py"}
CUT = "more left out to stay under 4 KB"

pytestmark = pytest.mark.anyio


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


def text_of(result: Any) -> str:
    assert isinstance(result, CallToolResult)
    return "\n".join(block.text for block in result.content if block.type == "text")


class Recorder(Workbench):
    """A workbench that keeps each calculation's request instead of asking an engine."""

    def __init__(self) -> None:
        super().__init__(Path("."), Path("no-engine"), None)
        self.requests: list[pb.CalculateRequest] = []

    async def calculate(self, request: pb.CalculateRequest, show: calculators.Show = "all") -> str:
        self.requests.append(request)
        return "recorded"


async def test_each_worked_example_reaches_the_engine_as_its_request() -> None:
    found = examples()
    assert len(found) == 23
    bench = Recorder()
    server = build_server(bench, "full")
    for example in found:
        tool, arguments = tool_call(example.request)
        result = await server.call_tool(tool, arguments)
        assert isinstance(result, CallToolResult)
        assert not result.is_error, (example.example, text_of(result))
        expected = json_format.ParseDict(example.request, pb.CalculateRequest())
        assert bench.requests[-1] == expected, example.example


async def test_the_calculators_are_in_the_full_set_only() -> None:
    full = {tool.name for tool in await build_server(Recorder(), "full").list_tools()}
    plain = {tool.name for tool in await build_server(Recorder(), "plain").list_tools()}
    calcs = set(TOOLS.values())
    assert len(calcs) == 6 and calcs <= full and len(full) == 24
    assert not calcs & plain and len(plain) == 10


async def test_bad_arguments_are_tool_errors_with_a_code_and_a_hint() -> None:
    server = build_server(Recorder(), "full")
    cited = {"value": 10_000, "source": OURS}
    huge = {"layer": "outer", "current_ma": cited, "copper_thickness_mm": {"value": 1e20, "source": OURS}}
    with pytest.raises(
        ToolError, match=r"INVALID_INPUT: track_width\.copper_thickness_mm is 1e\+20: not a length"
    ):
        await server.call_tool("calc_track_width", huge)
    both = {
        "layer": "outer",
        "current_ma": cited,
        "copper_thickness_mm": {"value": 0.06858, "source": OURS},
        "temperature_rise_c": {"value": 10, "source": OURS},
        "width_mm": {"value": 1, "source": OURS},
    }
    with pytest.raises(ToolError, match=r"INVALID_INPUT: track_width\.given has both .*\(hint: give"):
        await server.call_tool("calc_track_width", both)


def source(locator: str, quote: str = "") -> pb.Source:
    return pb.Source(kind="paper", title="a paper", locator=locator, quote=quote)


def a_reply(inputs: int = 2, quote: str = "a 2 oz board") -> pb.CalculateResponse:
    """A track width's reply, made by hand: two steps (one an output), `inputs` inputs, a warning."""
    arithmetic = pb.Source(kind="calc", title="track_width/1", locator="arithmetic on the cited inputs")
    reply = pb.CalculateResponse(
        method_version="track_width/1",
        calc_id="sha256:" + "a" * 64,
        method=source("Eq. 3-2, p. 11"),
        method_sources=[source("Eq. 3-2, p. 11")],
        warnings=["IPC-2152 itself may give another width."],
        track_width=pb.TrackWidthResult(width_nm=2_539_726, temperature_rise_c=39.97),
    )
    reply.steps.add(name="current_a", formula="current_ma / 1000", value=10.0, unit="A", source=arithmetic)
    reply.steps.add(name="width_nm", formula="rounded up", value=2_539_726.0, unit="nm", source=arithmetic)
    for i in range(inputs):
        reply.inputs.add(
            name=f"track_width.input_{i}", value=68_580.0, unit="nm", source=source("p. 33", quote)
        )
    return reply


def test_an_answer_gives_each_output_with_its_unit_formula_and_source() -> None:
    answer = calculators.answer(a_reply())
    lines = answer.splitlines()
    assert lines[0] == "track_width/1, calc_id sha256:" + "a" * 64
    assert lines[1:3] == ["result:", "width_nm = 2539726 nm (2.539726 mm): rounded up [2]"]
    assert "track_width.input_0 = 68580 nm (0.06858 mm) [3]" in lines
    assert lines[lines.index("sources:") + 1 :][:3] == [
        "[1] paper: a paper, Eq. 3-2, p. 11",
        "[2] calc: track_width/1, arithmetic on the cited inputs",
        '[3] paper: a paper, p. 33: "a 2 oz board"',
    ]
    assert "- IPC-2152 itself may give another width." in lines
    assert lines[-2:] == ["working:", "current_a = 10 A: current_ma / 1000 [2]"]
    assert value_at(answer, "/track_width/width_nm") == 2_539_726


def test_a_long_quote_is_cut_in_the_answer() -> None:
    answer = calculators.answer(a_reply(quote="q" * 3000))
    assert len(answer.encode()) < 1500
    assert '[3] paper: a paper, p. 33: "' + "q" * 150 + '…"' in answer


def test_a_long_answer_keeps_the_result_and_the_warnings_and_says_how_to_get_the_rest() -> None:
    answer = calculators.answer(a_reply(inputs=500))
    assert len(answer.encode()) <= LIMIT
    assert "width_nm = 2539726 nm" in answer and "calc_id sha256:" in answer
    assert "- IPC-2152 itself may give another width." in answer
    assert 'more left out to stay under 4 KB: ask again with show="inputs"' in answer
    alone = calculators.answer(a_reply(inputs=500), show="inputs")
    assert "result:" not in alone and "track_width.input_0 = " in alone and "working:" not in alone


def test_a_rows_extra_steps_are_working_and_each_row_is_one_line() -> None:
    reply = pb.CalculateResponse(method_version="power_budget/1", calc_id="sha256:b")
    reply.power_budget.battery_average_ma = 1.0
    arithmetic = pb.Source(kind="calc", title="power_budget/1", locator="arithmetic on the cited inputs")
    for name, formula in [
        ("rail_modes[3V3][on].current_ma", "Σ its loads"),
        ("rail_modes[3V3][on].input_current_ma", "what it draws from its feed"),  # no RailMode field
        ("rail_modes[3V3][off].current_ma", "Σ its loads"),
        ("battery_average_ma", "Σ current / Σ duration"),
    ]:
        reply.steps.add(name=name, formula=formula, value=1.0, unit="mA", source=arithmetic)
    lines = calculators.answer(reply).splitlines()
    assert lines[1:6] == [
        "result:",
        "battery_average_ma = 1 mA: Σ current / Σ duration [1]",
        "rail_modes: current_ma",
        "[3V3][on]: 1 mA F1",
        "[3V3][off]: 1 mA F1",
    ]
    assert lines[lines.index("formulas:") + 1] == "F1 Σ its loads [1]"
    assert lines[-1] == "rail_modes[3V3][on].input_current_ma = 1 mA: what it draws from its feed [1]"


needs_engine = pytest.mark.skipif(
    not default_engine_binary().is_file(), reason="needs the engine: scripts/build.sh"
)


def a_budget(rails: int, modes: int, loads: int) -> dict[str, Any]:
    """A power budget: a switcher from the battery, linear rails from it, and loads spread over them."""
    names = [f"mode{m}" for m in range(modes)]

    def each(value: float) -> list[dict[str, Any]]:
        return [{"mode": name, "value": {"value": value, "source": OURS}} for name in names]

    built = [{"name": "3V3", "voltage_v": {"value": 3.3, "source": OURS}, "regulator": "switching",
              "efficiency_percent": each(90.0)}]  # fmt: skip
    for r in range(1, rails):
        built.append({"name": f"1V{r}", "fed_by": "3V3", "voltage_v": {"value": 1.0 + r / 10, "source": OURS},
                      "regulator": "linear", "ground_current_ma": each(0.05)})  # fmt: skip
    return {
        "battery_voltage_v": {"value": 3.7, "source": OURS},
        "modes": [{"name": name, "duration_ms": {"value": 1000.0, "source": OURS}} for name in names],
        "rails": built,
        "loads": [
            {"name": f"load{n}", "rail": built[n % rails]["name"], "current_ma": each(1.0)}
            for n in range(loads)
        ],
    }


@needs_engine
async def test_a_budget_of_4_rails_4_modes_and_6_loads_keeps_every_output_and_warning() -> None:
    bench = Workbench(DEMOS, default_engine_binary(), None)
    server = build_server(bench, "full")
    try:
        answer = text_of(await server.call_tool("calc_power_budget", a_budget(4, 4, 6)))
        assert len(answer.encode()) <= LIMIT
        result = answer.split("\ninputs:")[0]
        assert CUT not in result and result.count("\n[") == 16 + 4
        warnings = answer.split("\nwarnings:\n")[1].split("\nworking:")[0]
        assert CUT not in warnings and warnings.count("\n- ") >= 2
        if 'show="inputs"' in answer:
            inputs = text_of(
                await server.call_tool("calc_power_budget", {**a_budget(4, 4, 6), "show": "inputs"})
            )
            assert "power_budget.loads[load5].current_ma[mode3] = 1 mA" in inputs
    finally:
        await bench.shutdown()


@needs_engine
async def test_each_worked_example_gives_its_sources_number() -> None:
    bench = Workbench(DEMOS, default_engine_binary(), None)
    server = build_server(bench, "full")
    try:
        for example in examples():
            tool, arguments = tool_call(example.request)
            answer = text_of(await server.call_tool(tool, arguments))
            assert len(answer.encode()) <= LIMIT and CUT not in answer, example.example
            assert "calc_id sha256:" in answer and "sources:" in answer, example.example
            assert not mismatches(example, answer)
        crystal = next(example for example in examples() if "crystal_load" in example.request)
        tool, arguments = tool_call(crystal.request)
        arguments["load_capacitance_pf"]["source"] = {"kind": "user", "title": "what-if"}  # no locator
        with pytest.raises(ToolError, match=r"SOURCE_MISSING: .*\(hint: cite where the number comes from"):
            await server.call_tool(tool, arguments)
    finally:
        await bench.shutdown()
