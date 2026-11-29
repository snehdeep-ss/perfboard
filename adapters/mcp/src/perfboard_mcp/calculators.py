"""The calculators as tools (SK-T8): their arguments, the engine's Calculate request made from them, and
the answer as text. Pure functions: no engine, no MCP. The contract: docs/design/calculators.md.

Every number is cited: `{value, source: {kind, title, locator, quote}}`. The engine refuses a number whose
source lacks a kind, a title or a locator (SOURCE_MISSING, with a hint), so here a source's fields may be
left out and the AI still learns what to do. Units are in the field names, as the engine's (pF, V, mA, mW,
°C, %, ms, mAh), except lengths: millimetres at the tool edge, as everywhere in the adapter (the engine
works in nm, and its answers say so).

The pydantic models are the tools' argument shapes (MCP gives the AI their JSON schema), not engine types: the
requests are the generated proto's, and a test sends every worked example through a tool and compares the
request it makes with the example's own, so the two can't drift apart.
"""

from __future__ import annotations

import math
from collections.abc import Callable, Sequence
from typing import Any, Literal

from perfboard.engine.v2 import perfboard_engine_pb2 as pb
from pydantic import BaseModel, Field

from perfboard_mcp import answers
from perfboard_mcp.engine import EngineError

# The largest length a CitedLength holds, in mm (an int64 of nm).
_MAX_LENGTH_MM = 9.2e12
# Bytes an answer keeps free for its "left out" notes, one per part at most.
_NOTE_ROOM = 5 * 90
# A source's quote is shown cut to this many characters (the engine keeps it whole).
_QUOTE_CHARS = 150

# The engine's hint for a number with no source (calc/InputChecks.cpp, k_sourceHint), word for word:
# check_physics refuses such a current before the engine is asked, in the calculators' own words (M5-T19).
SOURCE_HINT = (
    'cite where the number comes from, e.g. {"kind": "datasheet", "title": "<part> datasheet", "locator": '
    '"p. 5, Table 2"}; a what-if is kind "user", said so in its quote'
)


def missing_source(number: Cited) -> bool:
    """A number whose source lacks a kind, a title or a locator: the engine refuses it (SOURCE_MISSING)."""
    source = number.source
    return not (source.kind and source.title and source.locator)


# The parts of an answer a list calculator can give alone, when the whole answer doesn't fit in 4 KB.
Show = Literal["all", "rows", "inputs", "working"]


class Source(BaseModel):
    """Where a number comes from."""

    kind: str = Field(
        default="",
        description="datasheet, app_note, standard, paper, measurement, fab_rule, calc (a calculator run), "
        "user (a what-if or a choice of ours) or block_library",
    )
    title: str = Field(
        default="", description='the document, e.g. "TI LM26420 (SNVS579L)"; a run: its method'
    )
    locator: str = Field(default="", description='where in it, e.g. "Table 3, p. 25"; a run: its calc_id')
    quote: str = Field(default="", description="optional: the words read, or what a what-if is")


class Cited(BaseModel):
    """A number and its source."""

    value: float
    source: Source = Field(
        default_factory=Source,
        description="needed: kind, title and locator; a number without them is refused",
    )


class State(BaseModel):
    name: str
    current_ma: Cited
    duration_ms: Cited


class Mode(BaseModel):
    name: str
    duration_ms: Cited = Field(description="its time in the cycle, e.g. a day's hours as ms")


class ModeValue(BaseModel):
    mode: str
    value: Cited


class Rail(BaseModel):
    name: str
    fed_by: str = Field(default="", description="another rail's name; empty: the battery")
    voltage_v: Cited
    regulator: Literal["none", "linear", "switching"] = Field(description="none: a switch or a wire")
    ground_current_ma: list[ModeValue] = Field(
        default_factory=list, description="linear only: its own current in each mode, or none"
    )
    efficiency_percent: list[ModeValue] = Field(
        default_factory=list, description="switching only: in each mode, read at that mode's load"
    )


class Load(BaseModel):
    name: str
    rail: str
    current_ma: list[ModeValue] = Field(description="one per mode")


_REGULATORS = {
    "none": pb.REGULATOR_KIND_NONE,
    "linear": pb.REGULATOR_KIND_LINEAR,
    "switching": pb.REGULATOR_KIND_SWITCHING,
}
_LAYERS = {"outer": pb.TrackWidthRequest.LAYER_OUTER, "inner": pb.TrackWidthRequest.LAYER_INNER}


def _source(source: Source) -> pb.Source:
    return pb.Source(kind=source.kind, title=source.title, locator=source.locator, quote=source.quote)


def cited(number: Cited) -> pb.CitedNumber:
    """A cited number as the engine takes it (the calculators', and check_physics' currents: M5-T19)."""
    return pb.CitedNumber(value=number.value, source=_source(number.source))


def _length(number: Cited, name: str) -> pb.CitedLength:
    """A length given in mm, for the engine in nm."""
    if not math.isfinite(number.value) or abs(number.value) > _MAX_LENGTH_MM:
        raise EngineError(
            "INVALID_INPUT",
            f"track_width.{name} is {number.value}: not a length in mm",
            "give it in mm: 2 oz copper is 0.06858",
        )
    return pb.CitedLength(value_nm=answers.to_nm(number.value), source=_source(number.source))


def _mode_values(values: Sequence[ModeValue]) -> list[pb.PowerBudgetRequest.ModeValue]:
    return [pb.PowerBudgetRequest.ModeValue(mode=value.mode, value=cited(value.value)) for value in values]


def crystal_caps_request(load_capacitance_pf: Cited, stray_capacitance_pf: Cited) -> pb.CalculateRequest:
    return pb.CalculateRequest(
        crystal_load=pb.CrystalLoadRequest(
            load_capacitance_pf=cited(load_capacitance_pf), stray_capacitance_pf=cited(stray_capacitance_pf)
        )
    )


def regulator_heat_request(
    kind: Literal["linear", "switching"],
    input_voltage_v: Cited,
    output_voltage_v: Cited,
    output_current_ma: Cited,
    theta_ja_c_per_w: Cited,
    ambient_c: Cited,
    max_junction_c: Cited,
    ground_current_ma: Cited | None = None,
    efficiency_percent: Cited | None = None,
    outside_loss_mw: Cited | None = None,
) -> pb.CalculateRequest:
    """The last three are left out when None (the engine refuses one the kind doesn't use)."""
    request = pb.RegulatorHeatRequest(
        kind=_REGULATORS[kind],
        input_voltage_v=cited(input_voltage_v),
        output_voltage_v=cited(output_voltage_v),
        output_current_ma=cited(output_current_ma),
        theta_ja_c_per_w=cited(theta_ja_c_per_w),
        ambient_c=cited(ambient_c),
        max_junction_c=cited(max_junction_c),
    )
    if ground_current_ma is not None:
        request.ground_current_ma.CopyFrom(cited(ground_current_ma))
    if efficiency_percent is not None:
        request.efficiency_percent.CopyFrom(cited(efficiency_percent))
    if outside_loss_mw is not None:
        request.outside_loss_mw.CopyFrom(cited(outside_loss_mw))
    return pb.CalculateRequest(regulator_heat=request)


def average_current_request(states: Sequence[State]) -> pb.CalculateRequest:
    return pb.CalculateRequest(
        average_current=pb.AverageCurrentRequest(
            states=[
                pb.AverageCurrentRequest.State(
                    name=state.name,
                    current_ma=cited(state.current_ma),
                    duration_ms=cited(state.duration_ms),
                )
                for state in states
            ]
        )
    )


def power_budget_request(
    battery_voltage_v: Cited, modes: Sequence[Mode], rails: Sequence[Rail], loads: Sequence[Load]
) -> pb.CalculateRequest:
    budget = pb.PowerBudgetRequest(battery_voltage_v=cited(battery_voltage_v))
    budget.modes.extend(
        pb.PowerBudgetRequest.Mode(name=mode.name, duration_ms=cited(mode.duration_ms)) for mode in modes
    )
    budget.rails.extend(
        pb.PowerBudgetRequest.Rail(
            name=rail.name,
            fed_by=rail.fed_by,
            voltage_v=cited(rail.voltage_v),
            regulator=_REGULATORS[rail.regulator],
            ground_current_ma=_mode_values(rail.ground_current_ma),
            efficiency_percent=_mode_values(rail.efficiency_percent),
        )
        for rail in rails
    )
    budget.loads.extend(
        pb.PowerBudgetRequest.Load(name=load.name, rail=load.rail, current_ma=_mode_values(load.current_ma))
        for load in loads
    )
    return pb.CalculateRequest(power_budget=budget)


def battery_life_request(capacity_mah: Cited, average_current_ma: Cited) -> pb.CalculateRequest:
    return pb.CalculateRequest(
        battery_life=pb.BatteryLifeRequest(
            capacity_mah=cited(capacity_mah), average_current_ma=cited(average_current_ma)
        )
    )


def track_width_request(
    layer: Literal["outer", "inner"],
    current_ma: Cited,
    copper_thickness_mm: Cited,
    temperature_rise_c: Cited | None,
    width_mm: Cited | None,
) -> pb.CalculateRequest:
    """The rise gives the width, the width gives the rise. Both is refused here, as the engine refuses it: the
    proto's oneof would keep only the last one set."""
    if temperature_rise_c is not None and width_mm is not None:
        raise EngineError(
            "INVALID_INPUT",
            "track_width.given has both temperature_rise_c and width_mm",
            "give temperature_rise_c to get the width, or width_mm to get the rise",
        )
    request = pb.TrackWidthRequest(
        layer=_LAYERS[layer],
        current_ma=cited(current_ma),
        copper_thickness=_length(copper_thickness_mm, "copper_thickness_mm"),
    )
    if temperature_rise_c is not None:
        request.temperature_rise_c.CopyFrom(cited(temperature_rise_c))
    if width_mm is not None:
        request.width.CopyFrom(_length(width_mm, "width_mm"))
    return pb.CalculateRequest(track_width=request)


# ---- The answer ----


def _number(value: float) -> str:
    """A value as the answers write it: 10 significant digits ("39.96504126", "2540000", "inf")."""
    return f"{value:.10g}"


def _with_mm(value: float, unit: str) -> str:
    """`value unit`, and for nm the same in mm (the tools take lengths in mm)."""
    text = f"{_number(value)} {unit}".rstrip()
    return f"{text} ({_number(value / answers.NM_PER_MM)} mm)" if unit == "nm" else text


class _Numbered:
    """Lines an answer refers to by number ("[2]", "F1"), numbered in the order they are first used."""

    def __init__(self, prefix: str) -> None:
        self._prefix = prefix
        self._numbers: dict[tuple[str, ...], int] = {}
        self.lines: list[str] = []

    def number(self, key: tuple[str, ...], line: str) -> str:
        """The reference for `key`, its `line` listed the first time."""
        if key not in self._numbers:
            self._numbers[key] = len(self._numbers) + 1
            self.lines.append(f"{self._ref(len(self._numbers))} {line}")
        return self._ref(self._numbers[key])

    def _ref(self, n: int) -> str:
        return f"[{n}]" if not self._prefix else f"{self._prefix}{n}"

    def keep_first(self, count: int) -> None:
        """Back to the first `count` (a line that didn't fit took the others)."""
        for key in [key for key, value in self._numbers.items() if value > count]:
            del self._numbers[key]
        del self.lines[count:]


def _source_line(source: pb.Source) -> str:
    quote = source.quote if len(source.quote) <= _QUOTE_CHARS else source.quote[:_QUOTE_CHARS] + "…"
    return f"{source.kind}: {source.title}, {source.locator}" + (f': "{quote}"' if quote else "")


class _Parts:
    """What an answer has: single numbers, the result's rows, the inputs, the other steps."""

    def __init__(self, response: pb.CalculateResponse) -> None:
        which = response.WhichOneof("result")
        result: Any = getattr(response, which) if which is not None else None
        fields = {field.name: field for field in result.DESCRIPTOR.fields} if result is not None else {}
        self.singles: list[pb.CalcStep] = []
        self.rows: dict[str, list[pb.CalcStep]] = {}  # "rail_modes[1V2][on]" → its fields' steps
        self.working: list[pb.CalcStep] = []
        for step in response.steps:
            head, _, field = step.name.rpartition(".")
            rows = head.split("[", 1)[0]
            row_type = fields[rows].message_type if rows in fields and head.endswith("]") else None
            if step.name in fields and fields[step.name].message_type is None:
                self.singles.append(step)
            elif row_type is not None and field in row_type.fields_by_name:
                self.rows.setdefault(head, []).append(step)
            else:
                self.working.append(step)


# A line of an answer, and the header it goes under ("" for none): a list's rows share one, naming columns.
_Line = tuple[str, str]


class _Answer:
    """An answer being filled: the lines of each part kept so far, and the sources and formulas they cite."""

    def __init__(self, response: pb.CalculateResponse, show: Show, limit: int) -> None:
        self._response = response
        self._show = show
        self._limit = limit
        self._sources = _Numbered("")
        self._formulas = _Numbered("F")
        for source in response.method_sources:
            self.cite(source)
        self._parts: dict[str, list[_Line]] = {
            name: [] for name in ("singles", "warnings", "rows", "inputs", "working")
        }
        self._left_out: dict[str, int] = {}

    def shows(self, part: str) -> bool:
        return self._show == "all" or self._show == part or (part == "singles" and self._show == "rows")

    def cite(self, source: pb.Source) -> str:
        return self._sources.number((source.SerializeToString().hex(),), _source_line(source))

    def formula(self, step: pb.CalcStep) -> str:
        key = (step.formula, step.source.SerializeToString().hex())
        return self._formulas.number(key, f"{step.formula} {self.cite(step.source)}")

    def fill(self, part: str, makers: Sequence[Callable[[], _Line]]) -> None:
        """Each line `makers` make, kept if the answer still fits; one that doesn't is counted as left out."""
        if not self.shows(part):
            return
        for make in makers:
            kept = (len(self._sources.lines), len(self._formulas.lines))
            self._parts[part].append(make())
            if len(self.text().encode()) > self._limit - _NOTE_ROOM:
                self._parts[part].pop()
                self._sources.keep_first(kept[0])
                self._formulas.keep_first(kept[1])
                self._left_out[part] = self._left_out.get(part, 0) + 1

    def _part(self, part: str, title: str = "") -> list[str]:
        lines = (
            [title] if title and (self._parts[part] or part in self._left_out or part in ("inputs",)) else []
        )
        header = ""
        for line_header, line in self._parts[part]:
            if line_header and line_header != header:
                lines.append(line_header)
            header = line_header
            lines.append(line)
        if part in self._left_out:
            ask = (
                f': ask again with show="{part}"'
                if self._show == "all" and part in ("rows", "inputs", "working")
                else ""
            )
            lines.append(f"... {self._left_out[part]} more left out to stay under 4 KB{ask}")
        return lines

    def text(self) -> str:
        lines = [f"{self._response.method_version}, calc_id {self._response.calc_id}"]
        if self.shows("rows"):
            lines += ["result:", *self._part("singles"), *self._part("rows")]
        if self.shows("inputs"):
            lines += self._part("inputs", "inputs:")
        if self._formulas.lines:
            lines += ["formulas:", *self._formulas.lines]
        lines += ["sources:", *self._sources.lines, *self._part("warnings", "warnings:")]
        if self.shows("working"):
            lines += self._part("working", "working:")
        return "\n".join(lines)


def answer(response: pb.CalculateResponse, show: Show = "all", limit: int = answers.MAX_ANSWER_BYTES) -> str:
    """The answer as text, at most `limit` bytes. In order: the method and calc_id; the result, its single
    numbers (value, unit, formula and source) then its lists' rows (a header naming a list's columns, then
    one line a row, formulas numbered F1, F2, ...);
    the inputs as read; the formulas; the sources, numbered; the warnings; the other steps of the working.
    Lines are kept in order of need: the single numbers, the warnings, the rows, the inputs, the working. A
    line that doesn't fit is left out and counted, and the answer says how to get it: `show` gives one part
    ("rows", "inputs", "working") alone."""
    parts = _Parts(response)
    filled = _Answer(response, show, limit)

    def single(step: pb.CalcStep) -> Callable[[], _Line]:
        return lambda: (
            "",
            f"{step.name} = {_with_mm(step.value, step.unit)}: {step.formula} {filled.cite(step.source)}",
        )

    def row(head: str, steps: Sequence[pb.CalcStep]) -> Callable[[], _Line]:
        """`rail_modes: current_ma, power_mw` once, then `[3V3][on]: 6.15 mA F1, 20.3 mW F2` per row."""
        rows = head.split("[", 1)[0]
        header = f"{rows}: " + ", ".join(step.name.rpartition(".")[2] for step in steps)

        def make() -> _Line:
            cells = [f"{_with_mm(step.value, step.unit)} {filled.formula(step)}" for step in steps]
            return header, f"{head[len(rows) :]}: " + ", ".join(cells)

        return make

    def given(item: pb.CalcInput) -> Callable[[], _Line]:
        return lambda: ("", f"{item.name} = {_with_mm(item.value, item.unit)} {filled.cite(item.source)}")

    def warned(warning: str) -> Callable[[], _Line]:
        return lambda: ("", f"- {warning}")

    filled.fill("singles", [single(step) for step in parts.singles])
    filled.fill("warnings", [warned(warning) for warning in response.warnings])
    filled.fill("rows", [row(head, steps) for head, steps in parts.rows.items()])
    filled.fill("inputs", [given(item) for item in response.inputs])
    filled.fill("working", [single(step) for step in parts.working])
    return answers.fit(filled.text(), limit)
