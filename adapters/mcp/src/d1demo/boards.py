"""The demo's two boards and how their cycle starts (the D1 plan's T18 section; the user's answers there)."""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

from perfboard_mcp.engine import repo_root

DEMOS = repo_root() / "third_party" / "kicad" / "demos"
REQUESTS = repo_root() / "tests" / "integration" / "requests"
# Exit check 14: the cycle's time is the median of this many separate runs (T18 decision 1: multichannel
# only).
TIMED_RUNS = 5
# Both demo boards come with KiCad and are shared under this licence (third_party/kicad/LICENSE.README), so
# the finished boards and their pictures are too.
LICENCE = "CC BY-SA 4.0"
LICENCE_URL = "https://creativecommons.org/licenses/by-sa/4.0/"
# D1c-T3, T5: the room every part keeps from the next for tracks and vias (1 mm: with it One-Air-Max routed 1
# connection more than the engineer's placement, median of 3 seeds). The cycle puts it into each board's
# placement job (the request files stay as they were).
GAP_NM = 1_000_000


@dataclass(frozen=True)
class DemoBoard:
    """One demo board: the engineer's finished board, the board the cycle opens, and its jobs."""

    key: str  # "multichannel", "one-air-max"
    title: str
    reference: Path  # the engineer's board as shipped: the reference and control rows
    start: Path  # the board the cycle opens
    start_is_routed: bool  # it keeps the engineer's tracks until the route step clears them (B132)
    setup_requests: Path | None  # `apply` lines run before the cycle (One-Air-Max's heap); not timed
    job_requests: Path  # the file whose `optimize_placement` line is the cycle's placement job
    ground: str  # the net the ground picture highlights
    is_timed: bool  # exit check 14 times it (T18 decision 1: multichannel only)
    target_s: float | None  # exit check 14's limit for the cycle
    credit: str  # who made the board (its licence asks for it)
    # M7b's held-out boards: Loom did not route their job seeds before M7b's measured run (its count-run
    # rule, point 7). Since M7c their seeds are visible (the M7c plan, "Boards and placements"), but the flag
    # still keeps them out of the route bar's Loom runs (--router loom only with --control-only) and out of
    # the count sheet's default placements, so a sheet with no --placements routes nine placements (M7b's ten,
    # less one more board, no longer used since 2026-11: BACKLOG B947). The
    # rows held out now are HELD_OUT_SEEDS below.
    seeds_held_out: bool = False

    @property
    def saved_stem(self) -> str:
        """The finished board's file name without its extension: never the name of a board KiCad ships."""
        return f"{self.reference.stem}-perfboard"


BOARDS: dict[str, DemoBoard] = {
    "multichannel": DemoBoard(
        key="multichannel",
        title="multichannel mixer: KiCad's demo with 19 parts left off the board",
        reference=DEMOS / "multichannel" / "multichannel_mixer.kicad_pcb",
        start=DEMOS / "multichannel" / "multichannel_mixer-unrouted.kicad_pcb",
        start_is_routed=False,
        setup_requests=None,
        job_requests=REQUESTS / "multichannel-finish.jsonl",
        ground="GND",
        is_timed=True,
        target_s=60.0,
        credit="KiCad's multichannel mixer demo, by the KiCad project",
    ),
    "one-air-max": DemoBoard(
        key="one-air-max",
        title="One-Air-Max: 191 parts taken off the board into a heap, then placed again",
        reference=DEMOS / "openair-max" / "One-Air-Max.kicad_pcb",
        start=DEMOS / "openair-max" / "One-Air-Max.kicad_pcb",
        start_is_routed=True,
        setup_requests=REQUESTS / "one-air-max-heap.jsonl",
        job_requests=REQUESTS / "one-air-max-heap.jsonl",
        ground="GND",
        is_timed=False,
        target_s=None,
        credit="Open Air Max by AirGradient, one of KiCad's demos",
    ),
}

# The route bar's boards: the demo's two, and the board added to the bar later (M7b-T4). It stays out of
# BOARDS, so the D1 demo and its page keep their two boards.
BAR_BOARDS: dict[str, DemoBoard] = {
    **BOARDS,
    # kit-dev-coldfire (M7b-T4): 4 copper layers, all open to tracks; 160 parts. The job moves 157 of them,
    # from a heap left of the board; the other 3 are the DB9 connectors UARTCAN201 to 203 (BACKLOG B394). Its
    # job seeds are held out from Loom until M7b's measured run (the count-run rule, point 7); Freerouting may
    # route them, but none of its runs has finished within 2 hours yet (BACKLOG B391).
    # Licence: CC BY-SA 4.0, as the demo's two boards (its folder has no licence file; KiCad's LICENSE.README
    # covers all demo files); it stays out of BOARDS only so the D1 demo keeps its two boards.
    "kit-dev-coldfire": DemoBoard(
        key="kit-dev-coldfire",
        title="kit-dev-coldfire: 157 parts taken off the board into a heap, then placed again",
        reference=DEMOS / "kit-dev-coldfire-xilinx_5213" / "kit-dev-coldfire-xilinx_5213.kicad_pcb",
        start=DEMOS / "kit-dev-coldfire-xilinx_5213" / "kit-dev-coldfire-xilinx_5213.kicad_pcb",
        start_is_routed=True,
        setup_requests=REQUESTS / "kit-dev-coldfire-heap.jsonl",
        job_requests=REQUESTS / "kit-dev-coldfire-heap.jsonl",
        ground="GND",
        is_timed=False,
        target_s=None,
        credit="KiCad's dev kit coldfire 5213 demo, by the KiCad project",
        seeds_held_out=True,
    ),
}

# The held-out rows (M7c's Q32 a): placements Loom may not route before M7c's measured run (M7c-T9), by board
# and job seed. One list for every tool: the count sheet and the via sheet refuse them by name before anything
# starts. If our placement job can't place one of them legally, the next legal seed takes its place, named
# here before any route (Q32 a).
HELD_OUT_SEEDS: dict[str, frozenset[int]] = {"one-air-max": frozenset({4, 5})}


def is_held_out_seed(board: str, seed: int | None) -> bool:
    """Whether job seed `seed` of board `board` is a held-out row (None: the engineer's placement, never)."""
    return seed is not None and seed in HELD_OUT_SEEDS.get(board, frozenset())


def held_out_message(board: str, placement: str) -> str:
    """Why a held-out row is refused; `placement` is its name ("seed 4")."""
    rows = "; ".join(
        f"{key} seed{'s' if len(seeds) > 1 else ''} {', '.join(map(str, sorted(seeds)))}"
        for key, seeds in sorted(HELD_OUT_SEEDS.items())
    )
    return (
        f"refused: {board} {placement} is held out (M7c's Q32 a, docs/plan/milestones/M7c-loom-stage2.md): "
        f"Loom does not route it before the measured run (M7c-T9). The held-out rows: {rows}."
    )
