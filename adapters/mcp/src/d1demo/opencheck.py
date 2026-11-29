"""L1's exit check 7 (L1-T3): boards saved by save_board open in the user's own KiCad. The two halves around
the containers that scripts/kicad-open-check.sh runs:

save --out DIR    each board from its original demo file, twice: a copy of its demo folder in
                  DIR/boards/<way>/, then the adapter (its Workbench, with its own engine) opens it, changes
                  it one of two ways, runs our full DRC and saves it with save_board. The ways: `routed`
                  (Loom, the board's tracks cleared) and `kept` (one part nudged 0.1 mm to the right, the
                  engineer's tracks and vias kept: the case of a user's partly routed board, B487).
                  DIR/ours.json: per board and way the saved board file (relative to DIR/boards), save_board's
                  answer, our counts (parts, tracks, arcs, vias, zones, filled polygons, from the session's
                  newest-format export) and our DRC by type.
table --out DIR   DIR/ours.json beside what KiCad 9.0 and 10.0 said (DIR/facts-<release>.jsonl from
                  scripts/kicad_board_facts.py, DIR/drc-<release>-<board>.json from their kicad-cli) as
                  DIR/table.md. Exit 1 if a saved file writes an ID twice that its original didn't, if a board
                  isn't saved for a KiCad release, if it doesn't open in a KiCad that reads its file (or opens
                  in one that must refuse it: a board saved for KiCad 10.0) or a count differs from ours. The
                  DRC counts by type are shown beside ours, never compared (BACKLOG B471: two DRC versions).
"""

from __future__ import annotations

import argparse
import asyncio
import json
import shutil
import sys
from collections import Counter
from pathlib import Path
from typing import Any

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from d1demo.boardfile import Node, parse
from d1demo.roundtrip import duplicate_ids
from perfboard_mcp import answers
from perfboard_mcp.engine import default_engine_binary, repo_root
from perfboard_mcp.tools import Move, Workbench

DEMOS = repo_root() / "third_party" / "kicad" / "demos"
# The S1b set, its fourth board replaced in 2026-11 (BACKLOG B947): each board's demo folder and its original
# board file.
BOARDS = {
    "multichannel": ("multichannel", "multichannel_mixer.kicad_pcb"),
    "one-air-max": ("openair-max", "One-Air-Max.kicad_pcb"),
    "ecc83": ("ecc83", "ecc83-pp.kicad_pcb"),
    "pic_programmer": ("pic_programmer", "pic_programmer.kicad_pcb"),
}
RELEASES = ("9.0", "10.0")
# The two ways a session changes a board before it is saved (module docstring).
WAYS = ("routed", "kept")
NUDGE_MM = 0.1
# Every footprint on any board (as tools.py asks the view for them).
_EVERYWHERE = pb.Box2(min=pb.Vec2(x_nm=-(10**12), y_nm=-(10**12)), max=pb.Vec2(x_nm=10**12, y_nm=10**12))
# The newest board file each release reads: a board saved for KiCad 10.0 (from a user's file newer than 9.0's,
# as pic_programmer's) must be refused by KiCad 9.0.
_NEWEST_FILE = {name: newest for newest, name in answers.KICAD_RELEASES}
# What is counted on both sides (scripts/kicad_board_facts.py counts the same in KiCad).
COUNTED = ("footprints", "tracks", "arcs", "vias", "zones", "filled_polygons")
# A Loom route of One-Air-Max takes minutes; this only stops one that hangs.
ROUTE_LIMIT_S = 1800


async def _quiet(value: float, total: float, stage: str) -> None:
    """Route progress: not shown."""


def counts(board_text: str) -> dict[str, int]:
    """What `COUNTED` names, from a board file's text: its top-level items, and the filled polygons in its
    zones (one per `filled_polygon`, as KiCad reads each into one outline)."""
    tree = parse(board_text)
    found = Counter[str]()
    for node in tree[1:] if isinstance(tree, list) else []:
        if not isinstance(node, list) or not node or not isinstance(node[0], str):
            continue
        name = {"footprint": "footprints", "segment": "tracks", "arc": "arcs", "via": "vias", "zone": "zones"}
        if node[0] in name:
            found[name[node[0]]] += 1
        if node[0] == "zone":
            found["filled_polygons"] += sum(1 for child in node if _is(child, "filled_polygon"))
    return {key: found[key] for key in COUNTED}


def _is(node: Node, name: str) -> bool:
    return isinstance(node, list) and bool(node) and node[0] == name


async def _change(bench: Workbench, way: str) -> str:
    """The session's one change, `way` (module docstring); its answer's first line."""
    if way == "routed":
        return (await bench.route_board("clear", ROUTE_LIMIT_S, "exit check 7", _quiet)).splitlines()[0]
    engine, branch = bench.engine_and_branch()
    view = await engine.query(pb.QueryRequest(branch=branch, region=_EVERYWHERE, max_items=10**6))
    free = sorted(
        (part.get("name", part["ref"]), float(part["at"][0]))
        for part in json.loads(view.items_json)["footprints"]
        if "lock" not in part  # a locked part (or one in a locked group) is refused
    )
    name, x_mm = free[0]
    nudge = Move(part=name, x_mm=x_mm + NUDGE_MM)
    return (await bench.move_parts([nudge], "exit check 7: a small edit")).splitlines()[0]


async def save_one(key: str, way: str, boards: Path) -> dict[str, Any]:
    """One board through the adapter: open, one change `way`, our DRC, save_board; what the table needs."""
    folder, file = BOARDS[key]
    shutil.copytree(DEMOS / folder, boards / way / folder)
    bench = Workbench(boards / way, default_engine_binary(), None)
    try:
        await bench.open_board(f"{folder}/{file}")
        changed = await _change(bench, way)
        # The session's own board and DRC (no tool gives the counts as data).
        engine, branch = bench.engine_and_branch()
        report = await engine.run_drc(branch, max_findings_per_type=1)
        newest = (await engine.export_kicad(branch)).files[file]
        answer = await bench.save_board()
    finally:
        await bench.shutdown()
    saved = next(line for line in answer.splitlines() if line.startswith("saved revision"))
    saved_folder = saved.split(" into ", 1)[1].split("/" + answers.NEW_FOLDER_WORDS, 1)[0]
    stem = Path(saved_folder).name
    return {
        "board": f"{key}-{way}",
        "saved": f"{way}/{saved_folder}/{stem}.kicad_pcb",
        "original": f"{way}/{folder}/{file}",
        "route": changed,
        "answer": answer,
        "counts": counts(newest.decode()),
        "drc": {count.type: count.errors + count.warnings for count in report.counts},
    }


async def save_all(out: Path) -> list[dict[str, Any]]:
    boards = out / "boards"
    boards.mkdir(parents=True)
    return [await save_one(key, way, boards) for way in WAYS for key in BOARDS]


def _kicad_drc(path: Path) -> dict[str, int] | None:
    """kicad-cli's DRC report as counts by type (findings and unconnected items), or None if it wrote none."""
    if not path.is_file():
        return None
    found = json.loads(path.read_text())
    return dict(
        Counter(item["type"] for item in found.get("violations", []) + found.get("unconnected_items", []))
    )


def _facts(out: Path, release: str) -> dict[str, dict[str, Any]]:
    """KiCad's facts by saved board file (relative to DIR/boards)."""
    path = out / f"facts-{release}.jsonl"
    rows = [json.loads(line) for line in path.read_text().splitlines()] if path.is_file() else []
    return {row["file"]: row for row in rows}


def table(out: Path) -> tuple[str, bool]:
    """The markdown table, and whether every board opened in both KiCads with our counts."""
    ours = json.loads((out / "ours.json").read_text())
    facts = {release: _facts(out, release) for release in RELEASES}
    lines = ["# Exit check 7: saved boards in KiCad 9.0 and 10.0 (L1-T3)", ""]
    lines += [
        "| board | saved file | " + " | ".join(f"KiCad {r}" for r in RELEASES) + " |",
        "|---|---|---|---|",
    ]
    good = True
    drc_rows: list[str] = []
    for row in ours:
        cells = []
        saved_text = (out / "boards" / row["saved"]).read_text()
        version = answers.board_file_version(saved_text[:500].encode())
        doubled = duplicate_ids(saved_text) - duplicate_ids((out / "boards" / row["original"]).read_text())
        if doubled:  # two items with one ID in the user's file
            good = False
            lines.append(f"| {row['board']} | {row['saved']} | {len(doubled)} IDs written twice | |")
            continue
        if version is None or version > max(_NEWEST_FILE.values()):
            # save_board kept the newest format: the user's KiCad can't open it (all four demo files are a
            # release's), so the check fails whatever the KiCads say
            good = False
            lines.append(
                f"| {row['board']} | {row['saved']} | NOT saved for a KiCad release (file {version}) | |"
            )
            continue
        for release in RELEASES:
            fact = facts[release].get(row["saved"])
            if version is None or version > _NEWEST_FILE[release]:  # save_board saved it for a newer KiCad
                refused = fact is not None and not fact.get("opens")
                good = good and refused
                cells.append(
                    f"refused, as it must be (file {version})" if refused else f"OPENS a {version} file"
                )
                continue
            if fact is None or not fact.get("opens"):
                good = False
                cells.append("does NOT open: " + (fact or {}).get("error", "no answer"))
                continue
            theirs = {key: fact.get(key) for key in COUNTED}
            same = theirs == row["counts"]
            good = good and same
            cells.append(
                ("opens, counts equal" if same else f"opens, counts DIFFER {theirs}") + f" ({fact['kicad']})"
            )
        lines.append(f"| {row['board']} | {row['saved']} | " + " | ".join(cells) + " |")
        drc = {release: _kicad_drc(out / f"drc-{release}-{row['board']}.json") or {} for release in RELEASES}
        drc_rows += [f"### {row['board']}: DRC by type (shown, not compared: B471)", ""]
        drc_rows += ["| type | ours | KiCad 9.0 | KiCad 10.0 |", "|---|---|---|---|"]
        for kind in sorted(set(row["drc"]) | set(drc["9.0"]) | set(drc["10.0"])):
            values = [row["drc"].get(kind, 0), drc["9.0"].get(kind, 0), drc["10.0"].get(kind, 0)]
            drc_rows.append(f"| {kind} | " + " | ".join(str(value) for value in values) + " |")
        drc_rows.append("")
    lines += ["", "Our counts (" + ", ".join(COUNTED) + "):", ""]
    lines += [f"- {row['board']}: {row['counts']}; {row['route']}" for row in ours]
    return "\n".join([*lines, "", *drc_rows]), good


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="kicad-open-check", description=__doc__.split("\n\n")[0])
    parser.add_argument("command", choices=("save", "table"))
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args(argv)
    if args.command == "save":
        rows = asyncio.run(save_all(args.out))
        (args.out / "ours.json").write_text(json.dumps(rows, indent=1) + "\n")
        for row in rows:
            print(f"{row['board']}: saved {row['saved']}; {row['counts']}", flush=True)
        return 0
    text, good = table(args.out)
    (args.out / "table.md").write_text(text + "\n")
    print(text)
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
