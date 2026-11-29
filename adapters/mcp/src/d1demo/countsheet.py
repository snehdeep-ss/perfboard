"""The count sheet (M7b-T3): Loom routes several placements, each twice, and one Markdown table shows the
counts. The rule is "The count-run rule" in docs/plan/milestones/M7b-loom-stage1.md.

    scripts/loom-count.sh --label <name> [--boards a,b] [--placements control,1,2,3] [--jobs N]
                          [--engine PATH] [--compare <label>] [--fallback on|off]

- A placement is the engineer's ("control": the board's own placement, its tracks cleared) or one of our
  seeds (the demo's placement job with that job seed). Each is routed twice with router `loom`, every run in
  a fresh engine, `--jobs` runs at a time.
- Counts only. A run keeps: the connections left (KiCad's count after the refill), vias, track length, the
  copper findings from a full DRC (bartable.py's types), whether a clock limit may have changed the route,
  the track list's hash, and the step's time. The time is shown, marked "not judged".
- The two hashes of a placement must be equal and not empty. If not, or if a run failed, the sheet is VOID,
  and the program exits with 1.
- Freerouting's saved rows stand beside Loom's, and an earlier sheet's left and vias with `--compare`. A
  saved row is shown only if it is a Freerouting row (it has a session hash and no track list hash), and, for
  a seed, it was made with no job fields and the same placement (the same HPWL) as this run's. The sheet says
  where the rows come from: the file, its date, the engine's and KiCad's commits.
- The held-out rows are refused by name: boards.HELD_OUT_SEEDS (M7c's Q32 a: One-Air-Max's seeds 4 and 5),
  the list the via sheet uses too. A board flagged `seeds_held_out` in boards.py (M7b's held-out boards)
  gets only its engineer's placement when --placements is left out; its seeds named on their own are routed.
- Loom's own counts (M7b-T9) come in the gRPC route report: what is left by its own count (it must equal
  KiCad's, exit check 4: a row says so if not), the connections drawn by the first pass, the passes and the
  fallback, the paths our own exact check refused, and the cross-check's differences: every run's engine is
  started with `--loom-cross-check` (the plan's rule, point 8; the sheet's times are never judged, and on a
  sheet they include the cross-check's time). An engine kept before M7b-T9 does not know that switch: its
  `serve` stops at once, every run fails, and it can make no sheet any more.
- `--fallback on|off` (M7b-T8, the user's Q17 a: gate G2's sheet is made both ways) sets Loom's fallback in
  every route job; left out, the jobs say nothing and the engine's default holds (off since the user's
  Q18 a). The sheet's "Router:" line and made.json say which it was. An engine kept before M7b-T8's second
  commit doesn't know the switch and ignores it (protobuf keeps an unknown field quietly): use one built
  since.
- A bold "Check:" line at the top names every placement where Loom's own count of what is left is not
  KiCad's, the cross-check found differences, did not run or could not run, or the two runs gave other
  Loom counts. It does not make the sheet VOID: only the hashes do (the count-run rule, point 2).

Output: build/loom-count/<label>/runs.jsonl, made.json and sheet.md (nothing in the repo).
"""

from __future__ import annotations

import argparse
import asyncio
import datetime
import functools
import json
import math
import os
import re
import sys
import tempfile
from collections.abc import Awaitable, Callable
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from d1demo.bartable import (
    copper,
    loom_cross_check,
    loom_drawn,
    loom_left,
    loom_left_differs,
    loom_refused,
)
from d1demo.boards import BAR_BOARDS, DemoBoard, held_out_message, is_held_out_seed
from d1demo.cycle import run_cycle
from d1demo.demo import (
    EngineCommitError,
    FreshEngine,
    engine_commit,
    now_utc,
    provenance,
    reference_row,
    route_row,
)
from d1demo.routebar import in_parallel, logged, with_dangling_checked
from perfboard_mcp.engine import default_engine_binary, repo_root

OUT_DIR = repo_root() / "build" / "loom-count"
ROUTE_BAR_DIR = repo_root() / "build" / "route-bar"
ROUTER = "loom"
RUNS_PER_PLACEMENT = 2
# --fallback's words and what the route job gets (M7b-T8).
FALLBACK_SWITCH = {"on": True, "off": False}
DEFAULT_PLACEMENTS = "control,1,2,3"
# Where the saved Freerouting rows of a board are, under build/route-bar/<board>/: its control's runs and
# its seeds' runs. A board not named here has the route bar's own folders (control/ and ours/).
FREEROUTING_ROWS: dict[str, tuple[str, str]] = {
    "multichannel": ("control/runs.jsonl", "t7-quiet/runs.jsonl"),
    "one-air-max": ("control/runs.jsonl", "t12p-fr/runs.jsonl"),
    # M7b-T4. Its seeds' rows are for the measured run: the sheet never shows them (held out).
    "kit-dev-coldfire": ("control/runs.jsonl", "fr-m7b/runs.jsonl"),
}
_DEFAULT_FREEROUTING_ROWS = ("control/runs.jsonl", "ours/runs.jsonl")
_LABEL = re.compile(r"[A-Za-z0-9_-][A-Za-z0-9._-]*")
_SEED_WORD = re.compile(r"[0-9]+")  # ASCII digits only
# The line a route bar table starts with, for a folder that has no made.json (made before M7b-T4). The commit
# may end in "-dirty": the engine was built from a tree with changes (B825).
_TABLE_MADE = re.compile(
    r"^Made (\d{4}-\d\d-\d\d \d\d:\d\d) UTC, commit `([0-9a-f]+(?:-dirty)?)`", re.MULTILINE
)


class RefusedError(ValueError):
    """The request is not allowed or can't be understood; the message says why."""


@dataclass(frozen=True)
class Placement:
    """The engineer's placement (`seed` is None) or our placement job with job seed `seed`."""

    seed: int | None = None

    @property
    def name(self) -> str:
        return "control" if self.seed is None else f"seed {self.seed}"

    @property
    def words(self) -> str:
        return "engineer's" if self.seed is None else f"seed {self.seed}"


def parse_placements(text: str) -> list[Placement]:
    """ "control,1,2,3" as placements; RefusedError for a word that is neither "control" nor a seed number."""
    found: list[Placement] = []
    for word in (part.strip() for part in text.split(",")):
        if word == "control":
            placement = Placement()
        elif _SEED_WORD.fullmatch(word) and int(word) >= 1:
            placement = Placement(int(word))
        else:
            raise RefusedError(f"--placements: `{word}` is not `control` or a seed number (1 or more)")
        if placement not in found:
            found.append(placement)
    return found


def plan(
    available: dict[str, DemoBoard], boards: list[str] | None, placements: list[Placement] | None
) -> list[tuple[str, Placement]]:
    """The (board, placement) pairs to route, in order, each pair once (a board named twice is planned
    once). `boards` None: every board of `available`; `placements` None: the engineer's and seeds 1 to 3,
    but only the engineer's on a board flagged `seeds_held_out`. A held-out row (boards.HELD_OUT_SEEDS) is
    refused before anything else, even on a board `available` does not have yet."""
    chosen = list(dict.fromkeys(boards)) if boards is not None else list(available)
    pairs: list[tuple[str, Placement]] = []
    for key in chosen:
        asked = placements if placements is not None else parse_placements(DEFAULT_PLACEMENTS)
        for placement in asked:
            if is_held_out_seed(key, placement.seed):
                raise RefusedError(held_out_message(key, placement.name))
            flagged = key in available and available[key].seeds_held_out
            if placements is None and flagged and placement.seed is not None:
                continue
            pairs.append((key, placement))
    for key in dict.fromkeys(key for key, _ in pairs):
        if key not in available:
            raise RefusedError(f"unknown board `{key}`: the boards are {', '.join(available)}")
    return pairs


# --- one run ---


def _flags(route: dict[str, Any]) -> dict[str, Any]:
    """The route report's facts that tell whether the count could depend on the machine's speed (absent
    fields in the report are false)."""
    return {
        "may_have_hit_time_limit": bool(route.get("may_have_hit_time_limit", False)),
        "rip_up_cut_short": bool(route.get("rip_up_cut_short", False)),
        "unrouted_after": route.get("unrouted_after", 0),
        "unrouted_before": route.get("unrouted_before", 0),
        "nets_not_tried": route.get("nets_not_tried", []),
    }


async def _control(board: DemoBoard, fallback: bool | None, cross_check: bool = True) -> dict[str, Any]:
    """The engineer's placement, tracks cleared, routed by Loom in a fresh engine that cross-checks it
    (`cross_check`: not for a timed run, M7b-T15). `fallback`: the route job's switch (None: not set)."""
    async with FreshEngine(board.start.parent, cross_check=cross_check) as engine:
        return await reference_row(
            engine, board, control=True, router=ROUTER, flags=_flags, loom_fallback=fallback
        )


async def _seed(
    board: DemoBoard, seed: int, fallback: bool | None, cross_check: bool = True
) -> dict[str, Any]:
    """Our placement job with job seed `seed`, placed and routed by Loom in a fresh engine that cross-checks
    the route (`cross_check`: not for a timed run, M7b-T15). The run's record keeps the placement's facts
    (HPWL and more) as `placement_facts`: `placement` holds the name. `fallback`: the route job's switch
    (None: not set)."""
    async with FreshEngine(board.start.parent, cross_check=cross_check) as engine:
        cycle = await run_cycle(
            engine, board, for_page=False, job_fields={"seed": seed}, router=ROUTER, loom_fallback=fallback
        )
    row = route_row(f"seed {seed}", cycle.board, cycle.drc, cycle.route)
    return {**row, **_flags(cycle.route), "placement_facts": cycle.placement}


async def one_run(
    board: DemoBoard,
    placement: Placement,
    repeat: int,
    fallback: bool | None = None,
    cross_check: bool = True,
) -> dict[str, Any]:
    """One run of `placement` on `board`: its record, or how the engine failed it (`failed`). `fallback`:
    Loom's fallback switch for the route job (None: the job says nothing, so the engine's default holds).
    `cross_check`: the engine checks the route (a count sheet always does; the measured run's timed runs
    don't, M7b-T15)."""

    async def work() -> dict[str, Any]:
        if placement.seed is None:
            return await _control(board, fallback, cross_check)
        return await _seed(board, placement.seed, fallback, cross_check)

    record = {"board": board.key, "placement": placement.name, "repeat": repeat}
    return await logged(record, work)


# --- the checks and the table ---


def _by_placement(rows: list[dict[str, Any]]) -> dict[tuple[str, str], list[dict[str, Any]]]:
    grouped: dict[tuple[str, str], list[dict[str, Any]]] = {}
    for row in sorted(rows, key=lambda r: r["repeat"]):
        grouped.setdefault((row["board"], row["placement"]), []).append(row)
    return grouped


def _track_hash(run: dict[str, Any]) -> str:
    """Loom's track list hash of a run; empty if the run has none (the sheet is VOID then)."""
    return str(run.get("tracks_sha256") or "")


def problems(planned: list[tuple[str, Placement]], rows: list[dict[str, Any]]) -> list[str]:
    """What makes the sheet VOID: a run that failed, a run with no track list hash, or two or more runs of a
    placement with other track lists. A placement whose runs are not all in yet is not a problem (the sheet
    is partial), but the runs that are in are compared."""
    found: list[str] = []
    grouped = _by_placement(rows)
    for key, placement in planned:
        runs = grouped.get((key, placement.name), [])
        label = f"{key} {placement.name}"
        failed = [run for run in runs if "failed" in run]
        if failed:
            found.append(f"{label}: run {failed[0]['repeat']} failed ({failed[0]['failed']['code']})")
            continue
        if bare := [run for run in runs if not _track_hash(run)]:
            found.append(f"{label}: run {bare[0]['repeat']} has no track list hash, so it can't be compared")
            continue
        if len(runs) >= 2 and len({_track_hash(run) for run in runs}) > 1:
            hashes = " and ".join(f"`{_track_hash(run)[:8]}`" for run in runs)
            found.append(f"{label}: the runs gave different track lists ({hashes})")
    return found


def _first_good(runs: list[dict[str, Any]]) -> dict[str, Any] | None:
    return next((run for run in runs if "failed" not in run), None)


def _loom_findings(run: dict[str, Any]) -> list[str]:
    """What a good run's Loom counts ask the reader to look at (M7b-T9): Loom's count of what is left not
    KiCad's, cross-check differences, a cross-check that did not run or could not run."""
    if (loom := run.get("loom")) is None:
        return ["no Loom counts (an engine from before M7b-T9)"]
    found = [f"Loom's own count {loom_left(run)}"] if loom_left_differs(run) else []
    if (check := loom.get("cross_check")) is None:
        found.append("cross-check not run")
    elif check.get("error"):
        found.append(f"cross-check {loom_cross_check(run)}")
    elif int(check.get("differences", 0)):
        found.append(f"cross-check differences {loom_cross_check(run)}")
    return found


def checks(
    planned: list[tuple[str, Placement]], rows: list[dict[str, Any]], fallback: str | None = None
) -> list[str]:
    """The "Check:" line's items (M7b-T9), by placement: its first good run's _loom_findings, and whether its
    good runs gave other Loom counts (with the same hash or not). M7b-T8: with `fallback` "off", a good run
    whose fallback tried something (the engine ignored the switch: one kept from before it). Never VOID: only
    the hashes void a sheet."""
    found: list[str] = []
    grouped = _by_placement(rows)
    for key, placement in planned:
        good = [run for run in grouped.get((key, placement.name), []) if "failed" not in run]
        if not good:
            continue
        said = _loom_findings(good[0])
        if len({json.dumps(run.get("loom"), sort_keys=True) for run in good}) > 1:
            said.append("the runs gave other Loom counts")
        if fallback == "off" and any(int((run.get("loom") or {}).get("fallback_tries", 0)) for run in good):
            said.append(
                "the fallback tried something with --fallback off (an engine from before the switch?)"
            )
        if said:
            found.append(f"{key} {placement.name}: {', '.join(said)}")
    return found


def _read_lines(path: Path) -> list[dict[str, Any]]:
    """The JSON objects of a .jsonl file, none if it isn't there; RefusedError for a line that is not JSON."""
    if not path.exists():
        return []
    found: list[dict[str, Any]] = []
    for number, line in enumerate(path.read_text().splitlines(), 1):
        if not line.strip():
            continue
        try:
            found.append(json.loads(line))
        except json.JSONDecodeError as error:
            raise RefusedError(f"{path}:{number}: not JSON ({error})") from error
    return found


# --- the saved Freerouting rows ---


@dataclass(frozen=True)
class SourceInfo:
    """Where saved rows come from: the file (under build/route-bar/), when and by which commits it was made
    (empty: not recorded there)."""

    file: str
    made: str
    engine_commit: str = ""
    kicad_commit: str = ""


@dataclass(frozen=True)
class SavedRows:
    """A board's saved rows by placement name ("control", "seed 1") and the files they came from."""

    rows: dict[str, dict[str, Any]] = field(default_factory=dict)
    sources: tuple[SourceInfo, ...] = ()


def source_info(path: Path, root: Path) -> SourceInfo:
    """Where the rows in `path` were made, from the folder's made.json (the route bar's provenance), or, for
    a folder that has none, its table's first line (the date and the engine's commit; KiCad's is not
    recorded there), or, if neither is there, the file's own date."""
    name = str(path.relative_to(root))
    made_file, table_file = path.parent / "made.json", path.parent / "table.md"
    if made_file.exists():
        try:
            made = json.loads(made_file.read_text())
        except json.JSONDecodeError as error:
            raise RefusedError(f"{made_file}: not JSON ({error})") from error
        return SourceInfo(
            name,
            str(made.get("made", "")),
            str(made.get("engine_commit", "")),
            str(made.get("kicad_commit", "")),
        )
    if table_file.exists() and (found := _TABLE_MADE.search(table_file.read_text())):
        return SourceInfo(name, f"{found[1]} UTC", found[2])
    stamp = datetime.datetime.fromtimestamp(path.stat().st_mtime, datetime.UTC).strftime("%Y-%m-%d")
    return SourceInfo(name, stamp)


def freerouting_rows(board: str, folder: Path = ROUTE_BAR_DIR) -> SavedRows:
    """The saved rows of `board` by placement name: the first run of each that did not fail, and where they
    came from. Placements without a saved row are left out. Whether a row is Freerouting's, and the same
    placement as a run's, is checked when the sheet shows it (saved_row_problem)."""
    control_file, seeds_file = FREEROUTING_ROWS.get(board, _DEFAULT_FREEROUTING_ROWS)
    found: dict[str, dict[str, Any]] = {}
    sources: list[SourceInfo] = []
    files: list[tuple[str, Callable[[dict[str, Any]], str | None]]] = [
        (control_file, _control_name),
        (seeds_file, _seed_name),
    ]
    for file, name_of in files:
        taken = False
        for row in _read_lines(folder / board / file):
            name = name_of(row)
            if "failed" not in row and name is not None and name not in found:
                found[name] = row
                taken = True
        if taken:
            sources.append(source_info(folder / board / file, folder))
    return SavedRows(found, tuple(sources))


def _control_name(_row: dict[str, Any]) -> str | None:
    return "control"


def _seed_name(row: dict[str, Any]) -> str | None:
    return f"seed {row['seed']}" if "seed" in row else None


def is_freerouting_row(row: dict[str, Any]) -> bool:
    """Whether a saved row was made by Freerouting. The marker is in the hashes the route bar saves: a
    Freerouting row has a `session_sha256` and an empty or missing `tracks_sha256`; a Loom row has the
    track list hash and no session hash (demo.route_row)."""
    return bool(row.get("session_sha256")) and not row.get("tracks_sha256")


def saved_row_problem(placement: Placement, saved: dict[str, Any], run: dict[str, Any]) -> str | None:
    """Why a saved row can't stand beside `run` (a good run of `placement`), or None if it can. For a seed
    the row must have no job fields, and the same HPWL as the run's placement facts; a run made before the
    facts were saved is not checked for the HPWL (the sheet says so)."""
    if not is_freerouting_row(saved):
        return "it is not a Freerouting row (it has a track list hash or no session hash)"
    if placement.seed is None:
        return None
    if saved.get("job_fields") != {}:
        return f"it was made with job fields {json.dumps(saved.get('job_fields'), sort_keys=True)}"
    facts = run.get("placement_facts")
    if facts is None:
        return None
    theirs = (saved.get("placement") or {}).get("hpwl_after_mm")
    mine = facts.get("hpwl_after_mm")
    if theirs is None or mine is None:
        return "it has no HPWL saved to compare with"
    if not math.isclose(theirs, mine, abs_tol=0.05):
        return f"its placement is another one (HPWL {theirs:,.1f} mm, this run's {mine:,.1f} mm)"
    return None


def earlier_sheet(label: str, out_dir: Path = OUT_DIR) -> dict[tuple[str, str], dict[str, Any]]:
    """An earlier sheet's first good run of each placement, by (board, placement name). RefusedError if there
    is no such sheet."""
    path = out_dir / label / "runs.jsonl"
    if not path.exists():
        raise RefusedError(f"--compare {label}: no sheet at {path}")
    return {
        key: good for key, runs in _by_placement(_read_lines(path)).items() if (good := _first_good(runs))
    }


# --- the table ---


def _times(runs: list[dict[str, Any]]) -> str:
    return " / ".join(f"{run['step_ms'] / 1000:,.1f}" for run in runs if "failed" not in run) or "—"


def _limit(runs: list[dict[str, Any]]) -> str:
    fired = [run for run in runs if run.get("may_have_hit_time_limit") or run.get("rip_up_cut_short")]
    return "MAYBE" if fired else "no"


def _left_vias(row: dict[str, Any] | None) -> str:
    """The connections left and the vias of a saved row or an earlier sheet's run."""
    return "— | —" if row is None else f"{row['unrouted']} | {row['vias']}"


def _note(notes: list[str], text: str) -> int:
    """The number of footnote `text`, added to `notes` if it is not there."""
    if text not in notes:
        notes.append(text)
    return notes.index(text) + 1


def _saved_cells(
    key: str, placement: Placement, run: dict[str, Any], saved: SavedRows | None, notes: list[str]
) -> str:
    """Freerouting's two cells for a placement: its saved row if it may stand beside `run`, else "—" and a
    footnote saying why."""
    row = saved.rows.get(placement.name) if saved else None
    if row is None:
        return _left_vias(None)
    if problem := saved_row_problem(placement, row, run):
        mark = _note(notes, f"{key} {placement.name}: the saved Freerouting row is not shown: {problem}.")
        return f"— [{mark}] | —"
    if placement.seed is not None and "placement_facts" not in run:
        mark = _note(
            notes,
            "This run's record was made before the placement's facts were saved, so the saved row is matched "
            "by seed number and job fields only, not by the placement's HPWL.",
        )
        return f"{row['unrouted']} [{mark}] | {row['vias']}"
    return _left_vias(row)


def _table_head(earlier_label: str | None) -> list[str]:
    head = "| Board | Placement | Left | Loom's own count | Vias | Track (mm) | Copper findings "
    head += "| Track list | Limit fired? | Step (s), not judged | Drawn: first + passes + fallback (tries) "
    head += "| Refused by our check | Cross-check differences | Freerouting left | Freerouting vias "
    rules = "|---" * 15 + "|"
    if earlier_label is not None:
        head += f"| {earlier_label} left | {earlier_label} vias "
        rules += "---|---|"
    return [head + "|", rules]


def _row_line(
    key: str,
    placement: Placement,
    runs: list[dict[str, Any]],
    saved: SavedRows | None,
    earlier: dict[tuple[str, str], dict[str, Any]] | None,
    notes: list[str],
) -> str:
    """One table row: a placement's runs side by side with Freerouting's saved row and the earlier sheet's."""
    good = _first_good(runs)
    prefix = f"| {key} | {placement.words} |"
    empty_cells = 12 + (2 if earlier is not None else 0)  # every cell after Left
    if good is None:
        state = "failed" if runs else "waiting"
        return f"{prefix} {state} |" + " |" * empty_cells
    hashes = {_track_hash(run) for run in runs}
    differ = len(runs) >= 2 and len(hashes) > 1
    same = len(runs) == RUNS_PER_PLACEMENT and len(hashes) == 1 and "" not in hashes
    hash_cell = f"`{_track_hash(good)[:8]}`" if _track_hash(good) else "none"
    hash_cell += " (x2, equal)" if same else " VOID: differ" if differ else ""
    cells = [
        str(good["unrouted"]),
        loom_left(good),
        str(good["vias"]),
        f"{good['track_mm']:,.1f}",
        copper(good),  # the same words as the route bar's table
        hash_cell,
        _limit(runs),
        _times(runs),
        loom_drawn(good),
        loom_refused(good),
        loom_cross_check(good),
        _saved_cells(key, placement, good, saved, notes),
    ]
    line = f"{prefix} " + " | ".join(cells) + " |"
    if earlier is not None:
        line += f" {_left_vias(earlier.get((key, placement.name)))} |"
    return line


def _heading(
    label: str,
    made: dict[str, Any],
    found: list[str],
    waiting: list[str],
    looked: list[str] | None = None,
) -> list[str]:
    """The title, what makes the sheet VOID or partial, what to check (`looked`: the checks function's
    items), and what made it (machine, engine, commits)."""
    lines = [f"# Loom count sheet: {label}", ""]
    if found:
        lines += [f"**VOID: {'; '.join(found)}.**", ""]
    if looked:
        lines += [f"**Check: {'; '.join(looked)}.**", ""]
    if waiting:
        lines += [f"**Not complete: still waiting for {', '.join(waiting)}.**", ""]
    dirty = " (with changes not committed)" if made["checkout_dirty"] else ""
    fallback = made.get("fallback") or "not named, so the engine's default"
    return [
        *lines,
        f"Made {made['made']}, {made['machine']}.",
        f"Engine: `{made['engine_path']}`, commit `{made['engine_commit']}` (its journal header; KiCad "
        f"`{made['kicad_commit']}`). Checkout's HEAD when the sheet was made: `{made['checkout_head']}`"
        f"{dirty}. Router: Loom, its fallback {fallback}, {made['jobs']} run(s) at a time, each placement "
        f"routed {RUNS_PER_PLACEMENT} times.",
        "",
    ]


def _source_line(source: SourceInfo, kicad_commit: str) -> str:
    """One saved file's origin as a sentence; a KiCad commit that is not the sheet's engine's is said."""
    engine = f", engine `{source.engine_commit}`" if source.engine_commit else ", engine commit not recorded"
    if not source.kicad_commit:
        kicad = ", KiCad commit not recorded"
    elif source.kicad_commit == kicad_commit:
        kicad = f", KiCad `{source.kicad_commit}`"
    else:
        kicad = f", KiCad `{source.kicad_commit}`, NOT the `{kicad_commit}` of this sheet's engine"
    return f"`{source.file}` (made {source.made}{engine}{kicad})"


def _footnotes(
    made: dict[str, Any],
    planned: list[tuple[str, Placement]],
    rows: list[dict[str, Any]],
    freerouting: dict[str, SavedRows],
    notes: list[str],
) -> list[str]:
    """The text under the table: what each column means, where the saved rows come from, the numbered notes,
    and the cases where a reader could be misled (a DRC on a copy, a clock limit)."""
    lines = [
        "**Left** is KiCad's count of connections still open after the zone refill. **Loom's own count** is "
        "the connections Loom counts as left; it must equal Left (exit check 4), or the cell says so. "
        "**Drawn** is the connections joined by Loom's first pass, then more by its passes, then by the "
        "fallback (KiCad's router), with the fallback's tries. **Refused by our check** is the paths our own "
        "exact check refused before they were written, by reason (walls, other nets' copper, a via of the "
        'path\'s own net); "no access N": N connections were left with no search, because no track of '
        "their net's width can end at one of their pads' centre points. "
        "**Cross-check differences** is the pieces of the finished route that KiCad's "
        "router's own check refuses, of the pieces checked (the engine runs with --loom-cross-check; \"not "
        'checked" if it did not). These come from the first run; n/a: a run made before the route report '
        "had them (M7b-T9). The work counts (searches, states closed) are not shown. **Copper findings** are "
        "bartable.py's "
        "types (errors, and dangling tracks, dangling vias and co-located holes at any severity) from a full "
        "DRC with the zones refilled. **Step** is the whole route step of each of the two runs; times are "
        "shown, never judged (the count-run rule, point 3). On a count sheet it includes the cross-check's "
        "time, so it is never a time to compare.",
        "**Freerouting** is a saved row of the route bar (each board's files are named in countsheet.py, "
        "FREEROUTING_ROWS): for the engineer's placement its control, for a seed its saved run. A row is "
        "shown only if it is Freerouting's, was made with no job fields, and has this run's placement (the "
        "same HPWL); — means none is saved, or the row is not shown (a note says why).",
    ]
    for key in dict.fromkeys(key for key, _ in planned):
        sources = freerouting[key].sources if key in freerouting else ()
        if sources:
            said = "; ".join(_source_line(source, made["kicad_commit"]) for source in sources)
            lines.append(f"Freerouting rows of {key} come from {said}.")
    lines += [f"[{number}] {text}" for number, text in enumerate(notes, 1)]
    for key in dict.fromkeys(key for key, _ in planned):
        if kinds := made.get("boards_with_dangling_turned_on", {}).get(key):
            lines.append(
                f"{key}'s project ignores {', '.join(kinds)}: its runs were checked on a copy that reports "
                "them as warnings."
            )
    if _limit(rows) == "MAYBE":
        lines.append(
            "**A clock limit may have fired in a run marked MAYBE:** that count may depend on the machine's "
            "speed."
        )
    return lines


def sheet(
    label: str,
    made: dict[str, Any],
    planned: list[tuple[str, Placement]],
    rows: list[dict[str, Any]],
    freerouting: dict[str, SavedRows],
    earlier: dict[tuple[str, str], dict[str, Any]] | None = None,
    earlier_label: str = "",
) -> str:
    """The sheet as Markdown. `freerouting` is freerouting_rows by board; `earlier` an earlier sheet's runs
    (earlier_sheet), shown beside Loom's."""
    grouped = _by_placement(rows)
    waiting = [
        f"{key} {placement.name}"
        for key, placement in planned
        if len(grouped.get((key, placement.name), [])) < RUNS_PER_PLACEMENT
    ]
    notes: list[str] = []
    table = [
        _row_line(
            key, placement, grouped.get((key, placement.name), []), freerouting.get(key), earlier, notes
        )
        for key, placement in planned
    ]
    lines = [
        *_heading(label, made, problems(planned, rows), waiting, checks(planned, rows, made.get("fallback"))),
        *_table_head(earlier_label if earlier is not None else None),
        *table,
        "",
        *_footnotes(made, planned, rows, freerouting, notes),
    ]
    return "\n".join(lines) + "\n"


# --- the run ---


def _append(path: Path, record: dict[str, Any]) -> None:
    with path.open("a") as out:
        out.write(json.dumps(record) + "\n")


async def run_sheet(
    label: str,
    planned: list[tuple[str, Placement]],
    jobs: int,
    earlier_label: str | None,
    engine_path: Path,
    *,
    fallback: str | None = None,
) -> tuple[Path, list[str]]:
    """Routes every planned placement twice, `jobs` at a time, writing each run as it ends and the sheet after
    each. The sheet's path and what makes it VOID (empty if nothing). Everything that can be refused is read
    first (the saved rows, the earlier sheet, the engine's commit), so a refusal leaves no folder behind.
    `fallback`: --fallback's word ("on", "off"), or None to leave the route jobs' switch unset."""
    earlier = earlier_sheet(earlier_label, OUT_DIR) if earlier_label else None
    freerouting = {key: freerouting_rows(key, ROUTE_BAR_DIR) for key in dict.fromkeys(k for k, _ in planned)}
    rows: list[dict[str, Any]] = []
    with tempfile.TemporaryDirectory(prefix="perfboard-loom-count-") as scratch:
        boards: dict[str, DemoBoard] = {}
        turned_on: dict[str, list[str]] = {}
        for key in dict.fromkeys(key for key, _ in planned):
            boards[key], turned_on[key] = with_dangling_checked(BAR_BOARDS[key], Path(scratch) / key)
        commits = await engine_commit(boards[planned[0][0]])
        checkout = provenance()
        made = {
            **checkout,
            **commits,  # the binary's own commits replace the checkout's
            "checkout_head": checkout["engine_commit"],
            "checkout_dirty": checkout["engine_dirty"],
            "engine_path": str(engine_path),
            "jobs": jobs,
            "fallback": fallback,
            "boards_with_dangling_turned_on": turned_on,
            "started_utc": now_utc(),
        }
        folder = OUT_DIR / label
        folder.mkdir(parents=True, exist_ok=True)
        runs_path, sheet_path = folder / "runs.jsonl", folder / "sheet.md"
        runs_path.write_text("")
        (folder / "made.json").write_text(json.dumps(made) + "\n")

        def write_sheet() -> None:
            sheet_path.write_text(
                sheet(label, made, planned, rows, freerouting, earlier, earlier_label or "")
            )

        def done(record: dict[str, Any]) -> None:
            rows.append(record)
            _append(runs_path, record)
            said = f"failed ({record['failed']['code']})" if "failed" in record else (
                f"left {record['unrouted']}, vias {record['vias']}, track list {_track_hash(record)[:8]}"
            )  # fmt: skip
            print(f"{record['board']} {record['placement']} run {record['repeat']}: {said}", flush=True)
            write_sheet()

        switch = FALLBACK_SWITCH[fallback] if fallback is not None else None
        work: list[Callable[[], Awaitable[dict[str, Any]]]] = [
            functools.partial(one_run, boards[key], placement, repeat, switch)
            for key, placement in planned
            for repeat in range(1, RUNS_PER_PLACEMENT + 1)
        ]
        write_sheet()
        await in_parallel(work, jobs, done)
    return sheet_path, problems(planned, rows)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="loom-count", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--label", required=True, help="the sheet's folder: build/loom-count/<label>/")
    parser.add_argument("--boards", default=None, help="comma-separated board keys (default: every board)")
    parser.add_argument(
        "--placements",
        default=None,
        help=f"comma-separated: control and seed numbers (default {DEFAULT_PLACEMENTS}; on a board flagged "
        "seeds_held_out: control)",
    )
    parser.add_argument("--jobs", type=int, default=4, help="runs at the same time (default 4)")
    parser.add_argument(
        "--engine", default=None, help="the perfboard-engine to use (default: the usual build)"
    )
    parser.add_argument("--compare", default=None, metavar="LABEL", help="an earlier sheet to show beside")
    parser.add_argument(
        "--fallback",
        default=None,
        choices=sorted(FALLBACK_SWITCH),
        help="Loom's fallback in every route job (default: not named, so the engine's default)",
    )
    args = parser.parse_args(argv)
    if not _LABEL.fullmatch(args.label):
        parser.error("--label is letters, digits, - _ and . (not first)")
    if args.jobs < 1:
        parser.error("--jobs is at least 1")
    try:
        boards = [key.strip() for key in args.boards.split(",")] if args.boards else None
        placements = parse_placements(args.placements) if args.placements else None
        planned = plan(BAR_BOARDS, boards, placements)
        if args.compare:
            earlier_sheet(args.compare, OUT_DIR)
    except RefusedError as error:
        parser.error(str(error))
    if not planned:
        parser.error("nothing to route")
    if (OUT_DIR / args.label / "runs.jsonl").exists():
        parser.error(
            f"--label {args.label}: build/loom-count/{args.label}/ already has a sheet; pick another"
        )
    engine = Path(args.engine).resolve() if args.engine else default_engine_binary()
    if not engine.is_file():
        parser.error(f"no engine at {engine}: run scripts/build.sh, or name one with --engine")
    # The adapter reads the engine's path from this variable (perfboard_mcp.engine.default_engine_binary).
    os.environ["PERFBOARD_ENGINE"] = str(engine)
    try:
        path, void = asyncio.run(
            run_sheet(args.label, planned, args.jobs, args.compare, engine, fallback=args.fallback)
        )
    except (RefusedError, EngineCommitError) as error:
        parser.error(str(error))
    print(path.read_text(), end="")
    if void:
        print(f"VOID: {'; '.join(void)}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
