"""Made-up runs of the launch board bar for its tests (L1-T8b): a run as `launchboards.routed_row` writes it,
with the route answer made by the adapter's own `answers.left_lines`, so tests judge a real answer's text."""

from __future__ import annotations

import asyncio
from collections.abc import Coroutine
from typing import Any

from d1demo.barlines import by_parts
from d1demo.clireport import joint_of_answer
from d1demo.findingkeys import Record
from perfboard_mcp import answers

# Two open connections: a pad to a pad, and a pad to a piece of copper (a via).
OPEN: list[tuple[str, str, str]] = [("GND", "C1.2", "U1.4"), ("+3V3", "U1.1", "via@12.5,30.1")]


def physics(**more: Any) -> dict[str, Any]:
    """A run's physics (exit check 3) as `launchboards.physics_facts` keeps it: three reports, two with
    findings, each of those naming a source or a heuristic. `more` replaces fields."""
    record: dict[str, Any] = {
        "result_sha256": "ef" * 32,
        "answer_sha256": "12" * 32,
        "reports": [
            {"kind": "ANALYSIS_KIND_RETURN_PATH", "findings": 2, "sources": 1, "heuristics": 2},
            {"kind": "ANALYSIS_KIND_LOOP_AREA", "findings": 1, "sources": 0, "heuristics": 1},
            {"kind": "ANALYSIS_KIND_TOO_THIN", "findings": 0, "sources": 0, "heuristics": 0},
        ],
    }
    return {**record, **more}


def finding(kind: str, *items: str, layer: int = 0) -> Record:
    """A copper finding as the bar keeps it: `items` are refdes, or `uuid:...` for a track, via or pour."""
    return {"type": kind, "layer": layer, "items": list(items)}


def item(kind: str, locked: bool = False, pending: bool = False) -> dict[str, Any]:
    """One item of a finding as the bar keeps what the engine says of it (`DrcItem`): `kind` is the enum's
    name without KIND_ ("PAD", "TRACK", "ARC_TRACK", "VIA", "ZONE")."""
    return {"kind": f"KIND_{kind}", "locked": locked, "fill_pending": pending}


def with_kinds(record: Record, *items: dict[str, Any]) -> Record:
    """The finding with its items' kinds and locks, in the order of its items."""
    return {**record, "drc_items": list(items)}


def answer_text(open_list: list[tuple[str, str, str]], left: int | None = None) -> str:
    """The route answer's lines for these open connections, as `route_board` writes them (the head and the
    router's line stand in for the parts of the answer that do not name connections)."""
    still_open = [
        answers.OpenConnection(net, a, b, 1.5, answers.NetKind.POWER_OR_GROUND) for net, a, b in open_list
    ]
    count = len(open_list) if left is None else left
    return "\n".join(
        [
            "routed with perfboard's in-house router in 7.3 s: 198 of 200 connections joined (99.0 %); "
            "tracks 100 mm, vias 3",
            *answers.left_lines(count, still_open),
            "the router's own count: first pass 1, passes 2; its plan did not draw 5 "
            "(KiCad's count above is what is left); its own check threw away 0 paths",
        ]
    )


def run(
    placement: str = "engineer's",
    repeat: int = 1,
    open_list: list[tuple[str, str, str]] | None = None,
    **more: Any,
) -> dict[str, Any]:
    """A run that routed, with every field the new bar writes, consistent with each other (the answer, the
    open list and KiCad's DRC all say the same two connections are open). `more` replaces fields."""
    connections = OPEN if open_list is None else open_list
    record: dict[str, Any] = {
        "board": "demo",
        "placement": placement,
        "repeat": repeat,
        "unrouted": len(connections),
        "track_mm": 100.0,
        "vias": 3,
        "connections": 200,
        "routed": 0.99,
        "router": "loom 2.0",
        "tracks_sha256": "ab" * 32,
        "placement_sha256": "cd" * 32,
        "may_have_hit_time_limit": False,
        "rip_up_cut_short": False,
        "drc": {"errors": 0, "warnings": 0, "by_type": {}, "errors_by_type": {}, "capped": []},
        "copper_findings": [],
        "answer": answer_text(connections),
        "open_list": [list(connection) for connection in connections],
        "drc_unconnected": len(connections),
        "drc_joints": sorted(list(by_parts(net, a, b)) for net, a, b in connections),
        "left": [{"net": n, "a": a, "b": b, "len_mm": 1.5} for n, a, b in connections],
        "left_more": 0,
        "save": {"target": "9.0", "outcome": "OUTCOME_WRITTEN", "changes": [], "notes": []},
        "steps_ms": {"open": 100.0, "route": 7000.0, "drc": 300.0, "save": 100.0},
        "physics": physics(),
        "loads": [[0.0, 1.0], [8.0, 1.0]],
    }
    if placement == "ours":
        record["placed_copper_findings"] = []
        record["old_tracks_known"] = True
        record["placement_facts"] = {
            "seed": 1, "legal": True, "repeatable": True, "parts": 10, "movable": 8, "fixed": 2,
            "seeds_legal": 3, "seeds": 8, "hpwl_before_mm": 10.0, "hpwl_after_mm": 9.0,
        }  # fmt: skip
        record["steps_ms"]["place"] = 2000.0
    return {**record, **more}


def shipped(**more: Any) -> dict[str, Any]:
    """The as-shipped run of the same board."""
    record: dict[str, Any] = {
        "board": "demo",
        "placement": "as shipped",
        "repeat": 1,
        "parts": 10,
        "copper_layers": 2,
        "has_outline": True,
        "unrouted": 0,
        "track_mm": 120.0,
        "vias": 5,
        "rails": {"GND": "ground", "+3V3": "power"},
        "drc": {"errors": 0, "warnings": 0, "by_type": {}, "errors_by_type": {}, "capped": []},
        "copper_findings": [],
        "steps_ms": {"open": 100.0, "drc": 300.0, "analyze": 50.0},
        "physics": physics(),
        "engine_commit": "abc1234",
        "kicad_commit": "137344c0",
        "loads": [[0.0, 1.0], [0.5, 1.0]],
    }
    return {**record, **more}


def hung(placement: str = "engineer's", repeat: int = 1, after_s: float = 661.0) -> dict[str, Any]:
    """A run that was stopped at its limit, as `launchboards.one_run` writes it."""
    return {
        "board": "demo",
        "placement": placement,
        "repeat": repeat,
        "hung": {
            "limit_s": 660.0,
            "stopped_s": 660.0,
            "after_s": after_s,
            "engine_ended": "killed (SIGKILL)",
            "engine_log_tail": "",
        },
        "loads": [[0.0, 1.0], [after_s, 1.0]],
    }


def refused(
    repeat: int = 1, message: str = "no seed of 8 placed every part legally", digest: str | None = "cd" * 32
) -> dict[str, Any]:
    """A run whose placement the engine refused (`digest`: the board's placement hash then; the same as the
    engineer's row's when nothing moved; None: a record made before L1-T8b)."""
    extra = {} if digest is None else {"placement_sha256": digest}
    return {
        **extra,
        "board": "demo",
        "placement": "ours",
        "repeat": repeat,
        "placement_refused": {"code": "PLACEMENT_NOT_LEGAL", "message": message},
        "physics": physics(),
        "steps_ms": {"open": 100.0, "place": 2000.0},
        "loads": [[0.0, 1.0], [2.2, 1.0]],
    }


def with_cli(record: dict[str, Any], **more: Any) -> dict[str, Any]:
    """`record` with kicad-cli's report on the saved board as the bar keeps it (`cli_unconnected`,
    `cli_joints`), made from the record's own open list: the pads' numbers kept, any other end "copper"."""
    joints = sorted(list(joint_of_answer(n, a, b)) for n, a, b in record["open_list"])
    return {**record, "cli_unconnected": len(joints), "cli_joints": joints, "cli_not_understood": [], **more}


def aio[T](coroutine: Coroutine[Any, Any, T], seconds: float = 20.0) -> T:
    """Runs a coroutine with a time limit (a test of the stop must not be able to hang): TimeoutError after
    `seconds`."""
    return asyncio.run(asyncio.wait_for(coroutine, seconds))
