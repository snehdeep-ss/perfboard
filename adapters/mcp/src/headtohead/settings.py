"""The head-to-head's fixed settings (D1-T17; the user's answers are in the D1 plan's T17 section).

Both arms get the same model, board, limits and prompt; only one paragraph, naming the tools, differs.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

from perfboard_mcp.engine import repo_root

# T17 decision 4: the model of the user's live session.
MODEL = "claude-opus-5-5"
RUNS_PER_ARM = 3
ARMS = ("full", "plain")
# SK-T10: the layout playbook measured: the same tools and brief, with and without it. Each run may use at
# most this much, by board (multichannel's runs cost $0.66 to $1.15; One-Air-Max's route takes about 8 minutes
# and every search and route costs more turns, and its limit must not decide a run).
PLAYBOOK_ARMS = ("full", "full-no-playbook")
PLAYBOOK_BOARD = "multichannel"
PLAYBOOK_RUN_BUDGET_USD = {"multichannel": 2.0, "one-air-max": 5.0}
ALL_ARMS = (*ARMS, "full-no-playbook")
# How long after its own limit a run is stopped from outside (Claude is told the limit and should stop first).
GRACE_S = 120


@dataclass(frozen=True)
class Board:
    """One board of the head-to-head: where it comes from, how its start is made, and the run limits (T17
    decision 6)."""

    key: str  # "multichannel", "one-air-max"
    title: str
    source: Path  # the board in the repo
    start_requests: Path | None  # `perfboard-engine run` requests that make the start board (None: as is)
    start_name: str  # the start board's file name, which the AI opens
    time_limit_s: int
    budget_usd: float


_DEMOS = repo_root() / "third_party" / "kicad" / "demos"

BOARDS: dict[str, Board] = {
    "multichannel": Board(
        key="multichannel",
        title="multichannel mixer (108 parts in a heap left of the board; the jacks in place)",
        source=_DEMOS / "multichannel" / "multichannel_mixer-unrouted.kicad_pcb",
        start_requests=Path(__file__).resolve().parent / "start" / "multichannel-heap.jsonl",
        start_name="multichannel_mixer-unrouted.kicad_pcb",
        time_limit_s=30 * 60,
        budget_usd=10.0,
    ),
    "one-air-max": Board(
        key="one-air-max",
        title="One-Air-Max (181 parts in a heap left of the board; connectors in place)",
        source=_DEMOS / "openair-max" / "One-Air-Max.kicad_pcb",
        start_requests=Path(__file__).resolve().parent / "start" / "one-air-max-heap.jsonl",
        start_name="One-Air-Max.kicad_pcb",
        time_limit_s=60 * 60,
        budget_usd=25.0,
    ),
}

# T17 decision 8: the brief both arms get; {tools} is the one paragraph that differs.
PROMPT = """You are working on a printed circuit board through the perfboard tools. The board is {board}: \
open it with open_board.

Finish this board: place every part that is off the board inside its outline, keep the placed parts unless \
moving one clearly helps, keep decoupling capacitors close to their chips' pins, leave no overlaps or rule \
errors you can fix. When you stop, your placement is routed with Freerouting and judged on the result.

{tools}

You have {minutes} minutes. Work on your own: nobody will answer questions. When you are done, say so in one \
short paragraph."""

TOOLS = {
    "full": (
        "Your tools: the views (list_parts, show_net, show_unrouted, show_regions, show_decoupling, "
        "metrics), "
        "move_parts and undo, check_drc, the placement search (place_parts), the router (route_board) and "
        "pictures (picture). You may route to check your placement; the judgement routes it again from an "
        "empty board."
    ),
    "plain": (
        "Your tools: the views (list_parts, show_net, show_unrouted, show_regions, show_decoupling, "
        "metrics), "
        "move_parts and undo, and check_drc."
    ),
}
TOOLS["full-no-playbook"] = TOOLS["full"]  # the same brief: only what the adapter offers differs (SK-T10)


def prompt(board: Board, arm: str) -> str:
    return PROMPT.format(board=board.start_name, tools=TOOLS[arm], minutes=board.time_limit_s // 60)


# The judgement's route (T17 decision 9): every final placement from an empty board, the same Freerouting
# settings (Freerouting by name: Loom is the engine's default since M7b-T16, and D1's runs were judged by
# Freerouting). 60 minutes, as D1c's route bar: a route of over 2,000 s has been measured on One-Air-Max.
JUDGE_ROUTE = (
    '{"route": {"router": "freerouting", "intent": "the head-to-head: every final placement routed the same '
    'way", "clear_existing": true, "time_budget_ms": 3600000}}\n'
)
