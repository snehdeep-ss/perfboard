"""The head-to-head's table (D1-T17, exit check 19), made again from a series' saved files alone: each run's
run.json and score.json, and each board's start score. One row per run, then each arm's medians per board."""

from __future__ import annotations

import json
import statistics
from collections.abc import Callable, Sequence
from pathlib import Path
from typing import Any

from headtohead import runs, settings

Row = dict[str, Any]


def collect(series: Path) -> list[Row]:
    """Every scored run of the series, in board, arm and run order."""
    rows = []
    for folder in sorted(series.iterdir()):
        if not (folder / "run.json").is_file():
            continue
        facts: Row = json.loads((folder / "run.json").read_text())
        score_file = folder / "score.json"
        facts["score"] = json.loads(score_file.read_text()) if score_file.is_file() else None
        rows.append(facts)
    order = {key: n for n, key in enumerate(settings.BOARDS)}
    rows.sort(key=lambda row: (order.get(row["board"], 99), row["arm"], row["run"]))
    return rows


def _mm(nm: Any) -> str:
    return "-" if nm is None else f"{nm / 1e6:,.1f}"


def _drc(by_type: dict[str, int] | None) -> str:
    if not by_type:
        return "none"
    return ", ".join(
        f"{kind} {count}" for kind, count in sorted(by_type.items(), key=lambda kv: (-kv[1], kv[0]))
    )


def _tokens_read(row: Row) -> int:
    t = row.get("tokens", {})
    return int(
        t.get("input_tokens", 0)
        + t.get("cache_read_input_tokens", 0)
        + t.get("cache_creation_input_tokens", 0)
    )


def _tokens(row: Row) -> str:
    return f"{_tokens_read(row) / 1000:,.0f}k / {row.get('tokens', {}).get('output_tokens', 0) / 1000:,.1f}k"


def _own_route(row: Row) -> str:
    """The full arm's own routing, as it left the board (a side column: the judgement routes again)."""
    if "mcp__perfboard__route_board" not in row.get("tool_calls", {}):
        return "-"
    left = (row.get("score") or {}).get("as_left", {})
    return f"{left.get('board_unrouted')} unrouted, {left.get('board_vias')} vias"


def _regions(placed: dict[str, Any]) -> int:
    """Region rules broken: parts outside their placement area, and parts in a keepout for their side."""
    return int(placed.get("area_violations", 0)) + int(placed.get("keepout_violations", 0))


def _decoupling(placed: dict[str, Any]) -> str:
    return f"{_mm(placed['pair_distance_nm'])} ({placed.get('decoupling_pairs', '?')} pairs)"


def playbook_read(row: Row) -> str:
    """The playbook sections a run read (SK-T10)."""
    return ", ".join(row.get("playbook_read") or []) or "-"


def last_search(row: Row) -> str:
    """What a run's last placement search was told to keep, or to move (SK-T10's rule: did the AI fix the
    parts that must line up before it?)."""
    searches = row.get("searches") or []
    if not searches:
        return "no search"
    last = searches[-1]
    told = [f"{key}: {', '.join(last[key])}" for key in ("fixed", "movable") if last.get(key)]
    return f"{len(searches)} searches; last " + ("; ".join(told) if told else "with no lists")


def ended(row: Row) -> str:
    """How a run ended: Claude Code's own word, or the error it ended with (a plan limit part-way, say), and
    whether its time limit stopped it from outside, which Claude Code's word needn't show."""
    if row.get("is_error"):
        word = f"error: {row.get('final_text') or row.get('ended', '?')}"
    else:
        word = str(row.get("ended", ""))
    return f"{word} (stopped at its time limit)" if row.get("stopped_by_time") else word


def run_cells(row: Row) -> list[str]:
    score = row.get("score")
    head = [row["board"], row["arm"], str(row["run"])]
    tail = [
        f"{row.get('wall_s', 0) / 60:.1f} min",
        _tokens(row),
        "-" if row.get("cost_usd") is None else f"${row['cost_usd']:.2f}",
        ended(row),
        _own_route(row),
        playbook_read(row),
        last_search(row),
    ]
    if score is None:
        return [*head, *["not scored"] * 10, *tail]
    placed, judged = score["placement"], score["judged"]
    placement = [
        _mm(placed["hpwl_nm"]),
        str(placed["overlap_pairs"]),
        str(placed["parts_outside"]),
        str(_regions(placed)),
        str(placed["fixed_moved"]),
        _decoupling(placed),
    ]
    if not judged.get("committed"):  # the judge's route was refused: no routed numbers
        return [*head, *placement, f"route refused: {judged.get('refused', '?')}", "-", "-", "-", *tail]
    completion = judged.get("completion")
    return [
        *head,
        *placement,
        "-" if completion is None else f"{completion * 100:.1f} %",
        "-" if judged.get("vias") is None else str(judged["vias"]),
        _mm(judged.get("routed_length_nm")),
        _drc(judged.get("drc_by_type")),
        *tail,
    ]


HEADER = [
    "Board", "Arm", "Run", "HPWL mm", "Overlaps", "Outside", "Region rules broken", "Fixed moved",
    "Decoupling mm (pairs)", "Routed", "Vias", "Track mm", "DRC by type (routed; errors and warnings)",
    "Time", "Tokens in / out", "Cost", "Ended", "Own route", "Playbook read", "Last search",
]  # fmt: skip


def _median(rows: Sequence[Row], value: Callable[[Row], float | None]) -> float | None:
    values = [v for v in (value(row) for row in rows) if v is not None]
    return statistics.median(values) if values else None


def summary_cells(board: str, arm: str, rows: Sequence[Row]) -> list[str]:
    scored = [row for row in rows if row.get("score")]

    def placed(key: str) -> Callable[[Row], float | None]:
        return lambda row: row["score"]["placement"][key]

    def judged(key: str) -> Callable[[Row], float | None]:
        return lambda row: row["score"]["judged"].get(key)

    def fmt(value: float | None, unit: Callable[[float], str] = lambda v: f"{v:g}") -> str:
        return "-" if value is None else unit(value)

    completion = _median(scored, judged("completion"))
    refused = sum(1 for row in scored if not row["score"]["judged"].get("committed"))
    cost = _median(rows, lambda row: row.get("cost_usd"))
    wall = _median(rows, lambda row: row.get("wall_s"))
    read = _median(rows, lambda row: _tokens_read(row) or None)
    written = _median(rows, lambda row: row.get("tokens", {}).get("output_tokens") or None)
    tokens = "-" if read is None or written is None else f"{read / 1000:,.0f}k / {written / 1000:,.1f}k"
    return [
        board,
        arm,
        f"median of {len(scored)} scored ({len(rows)} runs)",
        _mm(_median(scored, placed("hpwl_nm"))),
        fmt(_median(scored, placed("overlap_pairs"))),
        fmt(_median(scored, placed("parts_outside"))),
        fmt(_median(scored, lambda row: _regions(row["score"]["placement"]))),
        fmt(_median(scored, placed("fixed_moved"))),
        _mm(_median(scored, placed("pair_distance_nm"))),
        fmt(completion, lambda v: f"{v * 100:.1f} %") + (f" ({refused} refused)" if refused else ""),
        fmt(_median(scored, judged("vias"))),
        _mm(_median(scored, judged("routed_length_nm"))),
        fmt(_median(scored, judged("drc_errors")), lambda v: f"{v:g} errors"),
        fmt(wall, lambda v: f"{v / 60:.1f} min"),
        tokens,
        fmt(cost, lambda v: f"${v:.2f}"),
        "",
        "",
        "",
        "",
    ]


def start_cells(board: settings.Board) -> list[str]:
    """The start board's own score: what both arms began from."""
    path = runs.OUT / "start" / board.key / "start-score.json"
    if not path.is_file():
        return [board.key, "start", "-", *[""] * (len(HEADER) - 3)]
    placed = json.loads(path.read_text())
    cells = [board.key, "start", "-", _mm(placed["hpwl_nm"]), str(placed["overlap_pairs"])]
    cells += [str(placed["parts_outside"]), str(_regions(placed)), "-", _decoupling(placed)]
    return cells + [""] * (len(HEADER) - len(cells))


def markdown(rows: Sequence[Row]) -> str:
    lines = ["| " + " | ".join(HEADER) + " |", "|" + "---|" * len(HEADER)]
    for key, board in settings.BOARDS.items():
        board_rows = [row for row in rows if row["board"] == key]
        if not board_rows:
            continue
        lines.append("| " + " | ".join(start_cells(board)) + " |")
        lines.extend("| " + " | ".join(run_cells(row)) + " |" for row in board_rows)
        for arm in settings.ALL_ARMS:
            arm_rows = [row for row in board_rows if row["arm"] == arm]
            if arm_rows:
                lines.append("| " + " | ".join(summary_cells(key, f"**{arm}**", arm_rows)) + " |")
    return "\n".join(lines) + "\n"


def write(series: Path) -> str:
    """results.json and table.md in the series folder, from its runs' files; returns the table."""
    rows = collect(series)
    (series / "results.json").write_text(json.dumps(rows, indent=1))
    table = markdown(rows)
    (series / "table.md").write_text(table)
    return table
