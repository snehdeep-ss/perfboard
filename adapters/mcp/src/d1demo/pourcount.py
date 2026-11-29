"""The power and ground join count (L1-V2, step 0; the M7c plan's "T6a's rule and design", point 6): which
pads no track of their net's width can leave, and where each one's stub and via would go, read from Loom's
trace. Step 0 places nothing, so every route is the same as without the plan.

    python -m d1demo.pourcount make --label <name> --engine PATH [--jobs N] [--open-boards]
    python -m d1demo.pourcount read --label <name> [--expect PATH]

- make: `perfboard-engine run --loom-trace` once on each placement: the count sheet's nine (countsheet.plan's
  default: the engineer's placement and seeds 1 to 3 of multichannel and One-Air-Max, the engineer's of
  kit-dev-coldfire; the held-out rows are refused there), and with --open-boards the engineer's
  placement of each open board fetched under build/open-boards/ (launchboards.read_open_list). The request
  lines are loom-ab's (loomab.request_lines: Loom from an empty board). A run that takes longer than
  RUN_LIMIT_S is stopped and counted as failed.
- read: from each trace the `pour_join` lines and the `pour_joins` stage line (the kernel's README lists their
  keys), and from each run's output the track list's hash. One row per placement: walled-in pads on nets with
  a pour, of them with a via site, with no site, placed, and walled-in pads on nets with no pour (BACKLOG
  B646); then every `pour_join` line. With --expect (a count sheet's runs.jsonl, such as
  build/loom-count/cloud-proof/runs.jsonl) each hash is compared with that sheet's for the same placement.

Output: build/pour-count/<label>/ (runs.jsonl, a folder per placement with its request file, output and
trace, sheet.md, sheet.json). Nothing in the repo.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from d1demo.boards import BAR_BOARDS, DemoBoard
from d1demo.countsheet import Placement, RefusedError, plan
from d1demo.launchboards import as_demo_board, read_open_list
from d1demo.loomab import read_output, request_lines, route_line
from perfboard_mcp.engine import repo_root

OUT_DIR = repo_root() / "build" / "pour-count"
RUN_LIMIT_S = 3600
# Our placement of an open board, as the MCP tool place_parts sends it with its defaults (launchboards'
# placement_job: seed 1, one seed, 60 s, no gap).
OURS_JOB: dict[str, Any] = {
    "intent": "place parts",
    "seed": 1,
    "seeds": 0,
    "time_budget_ms": 60_000,
    "gap_nm": 0,
}
_LABEL = re.compile(r"[A-Za-z0-9_-][A-Za-z0-9._-]*")


@dataclass(frozen=True)
class Target:
    """One placement to route: a board's key, the board, the placement; `is_ours`: an open board placed
    first by our placement job as the MCP tool place_parts sends it (OURS_JOB), not the engineer's."""

    key: str
    board: DemoBoard
    placement: Placement
    is_ours: bool = False

    @property
    def placement_name(self) -> str:
        return "ours" if self.is_ours else self.placement.name

    @property
    def folder_name(self) -> str:
        if self.is_ours:
            return f"{self.key}-ours"
        return f"{self.key}-{'control' if self.placement.seed is None else f'seed{self.placement.seed}'}"

    def requests(self) -> tuple[Path, list[dict[str, Any]]]:
        """The board file to open and the request lines."""
        if self.is_ours:
            return self.board.start, [{"optimize_placement": OURS_JOB}, route_line()]
        return request_lines(self.board, self.placement)


def targets(with_open_boards: bool, with_ours: bool = False) -> list[Target]:
    """The count sheet's nine placements, then the open boards' engineer's placements (if asked), then the
    open boards placed by our placement job (if asked)."""
    found = [Target(key, BAR_BOARDS[key], placement) for key, placement in plan(BAR_BOARDS, None, None)]
    open_boards = read_open_list() if with_open_boards or with_ours else []
    if with_open_boards:
        found += [Target(board.key, as_demo_board(board), Placement()) for board in open_boards]
    if with_ours:
        found += [Target(board.key, as_demo_board(board), Placement(), True) for board in open_boards]
    return found


def _run(engine: Path, folder: Path, target: Target, is_joining: bool = True) -> dict[str, Any]:
    sub = folder / target.folder_name
    sub.mkdir(parents=True, exist_ok=True)
    board_file, lines = target.requests()
    requests = sub / "requests.jsonl"
    requests.write_text("".join(json.dumps(line) + "\n" for line in lines))
    trace = sub / "trace.jsonl"
    trace.unlink(missing_ok=True)
    out = sub / "run.out"
    record: dict[str, Any] = {
        "board": target.key,
        "placement": target.placement_name,
        "folder": target.folder_name,
    }
    command = [str(engine), "run", str(board_file), str(requests), "--loom-trace", str(trace)]
    if not is_joining:
        command.append("--loom-no-pour-joins")
    try:
        with out.open("w") as stdout, out.with_suffix(".err").open("w") as stderr:
            code = subprocess.run(
                command, stdout=stdout, stderr=stderr, cwd=repo_root(), check=False, timeout=RUN_LIMIT_S
            ).returncode
    except subprocess.TimeoutExpired:
        return {**record, "failed": f"stopped after {RUN_LIMIT_S} s"}
    return {**record, "exit_code": code, **read_output(out.read_text())}


def make(
    label: str,
    engine: Path,
    jobs: int,
    with_open_boards: bool,
    with_ours: bool = False,
    is_joining: bool = True,
) -> int:
    """Runs every target into build/pour-count/<label>/; 1 if any run failed."""
    folder = OUT_DIR / label
    folder.mkdir(parents=True, exist_ok=True)
    chosen = targets(with_open_boards, with_ours)
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        records = list(pool.map(lambda t: _run(engine, folder, t, is_joining), chosen))
    with (folder / "runs.jsonl").open("w") as runs:
        for record in records:
            runs.write(json.dumps(record) + "\n")
    failed = [r for r in records if "failed" in r or r.get("exit_code") != 0]
    for record in failed:
        print(
            f"pourcount: {record['board']} {record['placement']} failed: {record.get('failed', '')}",
            file=sys.stderr,
        )
    return 1 if failed else 0


# --- read ---


@dataclass
class Row:
    """What one placement's trace says of its pads."""

    board: str
    placement: str
    tracks_sha256: str = ""
    left: int | None = None
    expected_sha256: str | None = None
    stage: dict[str, Any] | None = None
    joins: list[dict[str, Any]] = field(default_factory=list)
    repairs: list[dict[str, Any]] = field(default_factory=list)  # the `repair_round` lines (B693)
    lost: list[dict[str, Any]] = field(default_factory=list)  # the `repair_lost` lines
    problem: str = ""


def read_trace(text: str) -> tuple[dict[str, Any] | None, list[dict[str, Any]]]:
    """The `pour_joins` stage line (None if there is none) and the `pour_join` lines of one trace."""
    stage: dict[str, Any] | None = None
    joins: list[dict[str, Any]] = []
    for line in text.splitlines():
        if not line.strip():
            continue
        data = json.loads(line)
        if data.get("ev") == "pour_join":
            joins.append(data)
        elif data.get("ev") == "stage" and data.get("name") == "pour_joins":
            stage = data
    return stage, joins


def read_repairs(text: str) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    """The `repair_round` and `repair_lost` lines of one trace (B693's count), in order."""
    rounds: list[dict[str, Any]] = []
    lost: list[dict[str, Any]] = []
    for line in text.splitlines():
        if line.strip():
            data = json.loads(line)
            if data.get("ev") == "repair_round":
                rounds.append(data)
            elif data.get("ev") == "repair_lost":
                lost.append(data)
    return rounds, lost


def expected_hashes(path: Path | None) -> dict[tuple[str, str], str]:
    """By (board, placement): the track list hash a count sheet's runs.jsonl names for it."""
    found: dict[tuple[str, str], str] = {}
    if path is None:
        return found
    for line in path.read_text().splitlines():
        if line.strip():
            data = json.loads(line)
            if data.get("tracks_sha256"):
                found[(str(data["board"]), str(data["placement"]))] = str(data["tracks_sha256"])
    return found


def read_rows(folder: Path, expect: Path | None) -> list[Row]:
    """One row per run of runs.jsonl, in its order."""
    expected = expected_hashes(expect)
    rows: list[Row] = []
    for line in (folder / "runs.jsonl").read_text().splitlines():
        record = json.loads(line)
        row = Row(str(record["board"]), str(record["placement"]))
        row.tracks_sha256 = str(record.get("tracks_sha256", ""))
        row.left = record.get("left")
        row.expected_sha256 = expected.get((row.board, row.placement))
        row.problem = str(record.get("failed", ""))
        name = f"{row.board}-{'control' if row.placement == 'control' else row.placement.replace(' ', '')}"
        trace = folder / str(record.get("folder", name)) / "trace.jsonl"
        if trace.is_file():
            text = trace.read_text()
            row.stage, row.joins = read_trace(text)
            row.repairs, row.lost = read_repairs(text)
        if row.stage is None and not row.problem:
            row.problem = "no pour_joins line in the trace"
        rows.append(row)
    return rows


def _count(row: Row, key: str) -> str:
    return "—" if row.stage is None else str(row.stage.get(key, 0))


def _placed(row: Row) -> str:
    if row.stage is None:
        return "—"
    return "yes" if row.stage.get("placed") else "no"


def _hash_cell(row: Row) -> str:
    short = row.tracks_sha256[:8] or "—"
    if row.expected_sha256 is None:
        return f"`{short}`"
    return f"`{short}` ({'equal' if row.tracks_sha256 == row.expected_sha256 else 'DIFFERS'})"


def sheet_md(label: str, rows: list[Row]) -> str:
    """The table, then every pour_join line."""
    out = [
        f'# The power and ground join count, `{label}` (L1-V2; "Placed": whether the run put the joins in, '
        "from each trace's `pour_joins` line)",
        "",
        "| Board | Placement | Track list | Left | Walled-in pour pads | Via site | No site | Placed | "
        "Walled-in signal pads | Problem |",
        "|---|---|---|---|---|---|---|---|---|---|---|",
    ]
    for row in rows:
        left = "—" if row.left is None else str(row.left)
        out.append(
            f"| {row.board} | {row.placement} | {_hash_cell(row)} | {left} | "
            f"{_count(row, 'walled_in')} | {_count(row, 'via')} | "
            f"{_count(row, 'no_site')} | {_placed(row)} | {_count(row, 'signal_walled_in')} | {row.problem} |"
        )
    out += ["", "## Each walled-in pad of a net with a pour", ""]
    out += [
        "| Board | Placement | Pad | Net | Why | Wall | End | Neck mm | Stub mm | Shape | Via at mm "
        "| Pour layer |"
    ]
    out += ["|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for row in rows:
        for join in row.joins:
            via = (
                "" if join["via_x_nm"] < 0 else f"{join['via_x_nm'] / 1e6:.3f}, {join['via_y_nm'] / 1e6:.3f}"
            )
            end = join["end"] + (f" ({join['no_site_why']})" if join["no_site_why"] else "")
            out.append(
                f"| {row.board} | {row.placement} | {join['pad']} | {join['net']} | {join['why']} | "
                f"{join['wall_kind']} {join['wall_pad']} | {end} | {join['neck_nm'] / 1e6:.3f} | "
                f"{join['stub_nm'] / 1e6:.2f} | {shape_words(join)} | {via} | {join['pour_layer']} |"
            )
    out += shape_counts(rows)
    out += repair_md(rows)
    out += ["", "## Walled-in pads of nets with no pour (B646)", ""]
    for row in rows:
        if row.stage is not None and row.stage.get("signal_pads"):
            out.append(f"- {row.board} {row.placement}: {', '.join(row.stage['signal_pads'])}")
    return "\n".join(out) + "\n"


DIRECTIONS = ("E", "SE", "S", "SW", "W", "NW", "N", "NE")  # 0 east, then each 45 degrees clockwise (y down)


def shape_words(join: dict[str, Any]) -> str:
    """A stub's shape: its legs by direction and steps of 0.05 mm, and "away" when its first leg points away
    from the part's centre; "" with no site (or from a trace made before the shape was written)."""
    first = int(join.get("dir", -1))
    if first < 0:
        return ""
    words = f"{DIRECTIONS[first]} {join['first_steps']}"
    if join.get("turn"):
        second = (first + (7 if join["turn"] == "left" else 1)) % 8
        words += f" + {DIRECTIONS[second]} {join['second_steps']}"
    return words + ("" if join.get("toward_centre", True) else " (away)")


def shape_counts(rows: list[Row]) -> list[str]:
    """Per placement with joins: how many stubs are straight, how many take a 45-degree second leg, and how
    many point away from the part's centre."""
    out = ["", "| Board | Placement | Sites | Straight | With a second leg | Away from the centre |"]
    out += ["|---|---|---|---|---|---|"]
    for row in rows:
        sites = [j for j in row.joins if int(j.get("dir", -1)) >= 0]
        if sites:
            bent = sum(1 for j in sites if j.get("turn"))
            away = sum(1 for j in sites if not j.get("toward_centre", True))
            out.append(
                f"| {row.board} | {row.placement} | {len(sites)} | {len(sites) - bent} | {bent} | {away} |"
            )
    return out


def repair_md(rows: list[Row]) -> list[str]:
    """B693's count: per placement, what the thermal repair took out, drew again and lost; then each lost
    connection with the rings at its ends."""
    out = ["", "## The thermal repair (B693)", ""]
    out += ["| Board | Placement | Repairs | Rings | Taken out | Opened | Drawn again | Lost |"]
    out += ["|---|---|---|---|---|---|---|---|"]
    for row in rows:
        rings = sum(len(r["rings"]) for r in row.repairs)
        taken = sum(len(r["taken_out"]) for r in row.repairs)
        opened = sum(int(r["opened"]) for r in row.repairs)
        redrawn = sum(int(r["redrawn"]) for r in row.repairs)
        lost = sum(len(r["lost"]) for r in row.repairs)
        out.append(
            f"| {row.board} | {row.placement} | {len(row.repairs)} | {rings} | {taken} | {opened} | "
            f"{redrawn} | {lost} |"
        )
    out += [
        "",
        "| Board | Placement | Lost connection | Net | Rings at its ends (pad: ring's pad, net, layer) |",
    ]
    out += ["|---|---|---|---|---|"]
    for row in rows:
        for line in row.lost:
            at_ends = "; ".join(
                f"{r['pad']}: {r['ring_pad']} ({r['ring_net']}, {r['layer']}, {r['short_nm']} nm short)"
                for r in line["rings_at_ends"]
            )
            out.append(
                f"| {row.board} | {row.placement} | {line['from']} to {line['to']} | {line['net']} | "
                f"{at_ends or 'none: the ends are clear'} |"
            )
    return out


def read(label: str, expect: Path | None) -> int:
    """Writes sheet.md and sheet.json; 1 if a run has a problem or a hash differs from --expect's."""
    folder = OUT_DIR / label
    rows = read_rows(folder, expect)
    (folder / "sheet.md").write_text(sheet_md(label, rows))
    (folder / "sheet.json").write_text(json.dumps([row.__dict__ for row in rows], indent=1) + "\n")
    bad = [
        r
        for r in rows
        if r.problem or (r.expected_sha256 is not None and r.expected_sha256 != r.tracks_sha256)
    ]
    print(f"pourcount: {len(rows)} rows, {len(bad)} with a problem or another hash: {folder / 'sheet.md'}")
    return 1 if bad else 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="python -m d1demo.pourcount", description=__doc__.split("\n\n")[0])
    sub = parser.add_subparsers(dest="half", required=True)
    making = sub.add_parser("make")
    making.add_argument("--label", required=True)
    making.add_argument("--engine", required=True, type=Path)
    making.add_argument("--jobs", type=int, default=4)
    making.add_argument("--open-boards", action="store_true")
    making.add_argument("--ours", action="store_true")
    making.add_argument("--no-pour-joins", action="store_true", help="the engine's --loom-no-pour-joins")
    reading = sub.add_parser("read")
    reading.add_argument("--label", required=True)
    reading.add_argument("--expect", type=Path)
    args = parser.parse_args(argv)
    if not _LABEL.fullmatch(args.label):
        parser.error(f"--label: `{args.label}` is not a folder name (letters, digits, dot, dash, underscore)")
    try:
        if args.half == "make":
            return make(
                args.label,
                args.engine.resolve(),
                args.jobs,
                args.open_boards,
                args.ours,
                not args.no_pour_joins,
            )
        return read(args.label, args.expect)
    except RefusedError as error:
        print(f"pourcount: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
