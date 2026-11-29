"""The calculators' worked examples for the adapter's tests (SK-T8): the engine's request files
(tests/integration/requests/calc/*.json, each a CalculateRequest in protobuf's JSON with the numbers its
source prints), turned into each tool's arguments, and a printed number read back from a tool's answer.
"""

from __future__ import annotations

import copy
import json
import re
from dataclasses import dataclass
from typing import Any

from perfboard_mcp.engine import repo_root

# The tool for each calculation in CalculateRequest.
TOOLS = {
    "crystal_load": "calc_crystal_caps",
    "regulator_heat": "calc_regulator_heat",
    "average_current": "calc_average_current",
    "power_budget": "calc_power_budget",
    "battery_life": "calc_battery_life",
    "track_width": "calc_track_width",
}


@dataclass(frozen=True)
class Printed:
    """A number the source prints: where it is in the reply's result (a JSON pointer, as the files give it),
    its value, and how far off an answer may be."""

    at: str
    value: float
    within: float


@dataclass(frozen=True)
class Example:
    example: str  # the source and what it prints
    request: dict[str, Any]  # a CalculateRequest in protobuf's JSON
    printed: tuple[Printed, ...]


def examples() -> list[Example]:
    """Every worked example, file by file in name order."""
    found = []
    for path in sorted((repo_root() / "tests" / "integration" / "requests" / "calc").glob("*.json")):
        for item in json.loads(path.read_text())["examples"]:
            printed = tuple(Printed(p["at"], float(p["value"]), float(p["within"])) for p in item["printed"])
            found.append(Example(item["example"], item["request"], printed))
    return found


def tool_call(request: dict[str, Any]) -> tuple[str, dict[str, Any]]:
    """The tool and its arguments for a CalculateRequest in protobuf's JSON: the reverse of the tools' own
    requests (enums by their short names, lengths in mm)."""
    ((calculation, body),) = request.items()
    arguments = copy.deepcopy(body)
    if calculation == "regulator_heat":
        arguments["kind"] = arguments["kind"].removeprefix("REGULATOR_KIND_").lower()
    for rail in arguments.get("rails", []) if calculation == "power_budget" else []:
        rail["regulator"] = rail["regulator"].removeprefix("REGULATOR_KIND_").lower()
    if calculation == "track_width":
        arguments["layer"] = arguments["layer"].removeprefix("LAYER_").lower()
        for name in ("copper_thickness", "width"):
            if name in arguments:
                length = arguments.pop(name)
                arguments[f"{name}_mm"] = {"value": int(length["value_nm"]) / 1e6, "source": length["source"]}
    return TOOLS[calculation], arguments


def value_at(answer: str, at: str) -> float:
    """The number a tool's answer gives for `at`, a pointer into the reply's result: "/track_width/width_nm"
    is the line "width_nm = ...", and "/power_budget/rail_modes/0/regulator_loss_mw" the column
    regulator_loss_mw in the first row under "rail_modes: current_ma, ...", a line "[1V2][on]: ..."."""
    parts = at.strip("/").split("/")[1:]  # without the calculation's name
    if len(parts) == 1:
        found = re.search(rf"^{re.escape(parts[0])} = (\S+)", answer, re.MULTILINE)
        if found is None:
            raise AssertionError(f"no line for {at} in:\n{answer}")
        return float(found.group(1))
    rows, index, field = parts
    found = re.search(rf"^{re.escape(rows)}: (.*)\n((?:\[.*\n?)*)", answer, re.MULTILINE)
    if found is None:
        raise AssertionError(f"no rows for {at} in:\n{answer}")
    columns = found.group(1).split(", ")
    lines = found.group(2).splitlines()
    if field not in columns or len(lines) <= int(index):
        raise AssertionError(f"no row cell for {at} in:\n{answer}")
    cells = lines[int(index)].split(": ", 1)[1].split(", ")
    return float(cells[columns.index(field)].split(" ", 1)[0])


def mismatches(example: Example, answer: str) -> list[str]:
    """Where a tool's answer differs from the numbers the example's source prints (empty: none)."""
    found = []
    for printed in example.printed:
        got = value_at(answer, printed.at)
        if not abs(got - printed.value) <= printed.within:
            found.append(f"{example.example}: {printed.at} is {got}, the source prints {printed.value}")
    return found
