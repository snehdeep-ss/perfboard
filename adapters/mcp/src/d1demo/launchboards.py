"""The launch board bar (L1-T8, L1-T8b; the L1 plan's exit check 2, as replaced on 2026-11-19): what a launch
user gets on each launch board, and whether the answers are honest.

    scripts/launch-boards.sh --label <name> --machine shared|alone [--boards a,b] [--jobs N]
                             [--image IMAGE [--tool podman|docker]] [--compare <label>] [--page PATH]
    scripts/launch-boards.sh --page-check <label> [--page PATH]     # exit check 2g, no engine
    scripts/launch-boards.sh --from-folder <dir> [--public]         # the table of a saved run, no engine

- The boards: the three M7b boards (multichannel, One-Air-Max, kit-dev-coldfire: each the engineer's
  board as KiCad ships it) and the open boards of tests/boards/open-boards.txt, fetched by
  scripts/get-open-boards.sh into build/open-boards/<name>/repo/.
- For each board, rows by placement, each made twice, every run in a fresh engine:
  - "as shipped": the board opened, its parts, layers, vias, routed share and a full DRC (made once);
  - "engineer's": the engineer's placement, its tracks cleared, routed by Loom, a full DRC;
  - "ours": the placement search as the MCP tool `place_parts` runs it by default (seed 1, 8 seeds, 60 s, no
    gap), a full DRC of the placed board, then the same route and DRC.
  A route is the MCP tool `route_board`'s default (Loom, 600 s), from an empty board. After the DRC: the
  route answer as the tool writes it, the connections left, by net, and what `save_board` would do for the
  KiCad of the user's file (KiCad's own downgrade report; nothing is written). Never a held-out seed: the
  only seed the bar places with is PLACE_SEED (1), and One-Air-Max's held-out seeds are 4 and 5
  (d1demo/boards.py).
- A stop per run (runstop.py, BACKLOG B605): a run that is still going after its time budget plus 60 s
  (the route's 600 s, and for "ours" the search's 60 s; the as-shipped run 60 s) has its engine stopped
  (SIGTERM, then SIGKILL, the whole process group) and is written "hung" in runs.jsonl and the table, with
  the engine's last output. The bar goes on with the next run. A hung run is never read as "failed".
- The nets left are sorted into kinds: power or ground on an inner plane, power or ground with a pour on an
  outer layer, power or ground with no zone, another net with a zone, and signal. Roles come from the engine's
  decoupling view (`rails`); zones from the board file.
- Exit check 2's lines, one verdict per row (barlines.py): a no hang, b the same result twice (the placement
  digest and the track list hash), c the answer's "left" is KiCad's count and the connections it names are
  KiCad's, d nothing wrong drawn by the router, e no silent bad placement (d and e compare findings by
  their items: findingkeys.py), f no row leaves more connections than the first run's
  (d1demo/launch_first_run.json), g the limits page's tables equal this run's, cell for cell
  (`--page-check`; the page is L1-T9's). Each reads pass, MISS (with its number), not judged yet (with the
  reason) or n/a. Completion and vias are shown, never judged. Line e sets apart, and counts, the findings
  that name an old unlocked track or via (the route clears it) or a pour waiting for a refill (the refill
  redraws it), by the engine's own item kinds and locks (BACKLOG B832); a run saved before those fields is
  read by the board file's IDs. Two columns say how a placement was refused (for copper; packed tighter:
  L1-P1, L1-P2), read from the placement answer the run saves (L1-T8c). The physics column (exit check 3)
  reads Analyze on each run's board after the route (or as given, when the placement is refused), and the
  engineer's row also on the board as shipped: no error, the same bytes from the row's two engine
  processes, and every report that lists findings has a source or a heuristic in its report-wide lists (a
  test today's engine always passes: see the table's key). A MISS there counts with the lines'.
- Exit check 2c is the check of `tests/test_route_answer_engine.py`'s `long_route` case (B663), made on every
  routed row of the bar (the kit-dev-coldfire row among them), so that test need not run beside the bar.
- Warnings a launch user would get at open (L1-T4 builds them) are only noted here, from the board file:
  6 or more copper layers, pair-like nets or pair and length rules, BGA-class parts, no outline, blind, buried
  or micro vias. Heuristics, named so.
- Engines: the build tree's (`serve`, as the MCP adapter starts it), or, with --image, the image's engine
  (`engine serve` in a container with --network none, the board folder mounted read-only, the socket in a
  folder of its own). The data folder is HOME's: scripts/launch-boards.sh gives the run a HOME of its own.
- Times are shown, never judged; the table says whether the machine was shared (--machine).

Output: build/launch-boards/<label>/ with runs.jsonl (one line per run), one JSON per board, made.json (the
engine's commits, the board pins) and two tables (L1-T8c, BACKLOG B828, B836): `table.md` is the public one
(publictable.py: plain words, no row of a board that must stay off public pages, no internal name; line g
compares the limits page with it) and `table-internal.md` is the lead's (every row, the counts for the gate,
the details by board). Exit 1 if a run failed or hung, two runs of a row differ, a line a to f misses, or the
public table holds an internal name.
"""

from __future__ import annotations

import argparse
import asyncio
import contextlib
import functools
import hashlib
import itertools
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from collections import Counter
from collections.abc import AsyncIterator, Awaitable, Callable, Iterator
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from d1demo import barlines, placegap, publicpages, publictable
from d1demo.barlines import RUNS_PER_ROW, run_kind, run_limit_s
from d1demo.bartable import copper
from d1demo.boardfile import BoardFileError, track_locks
from d1demo.boards import BAR_BOARDS, DemoBoard, is_held_out_seed
from d1demo.clireport import KicadCliError, run_kicad_cli
from d1demo.cycle import (
    board_numbers,
    drc_counts,
    job_done,
    job_result,
    not_committed,
    open_connections,
    route_record,
)
from d1demo.demo import now_utc, provenance
from d1demo.findingkeys import copper_findings, mark_old_tracks, new_findings, said
from d1demo.routebar import in_parallel, logged, with_dangling_checked
from d1demo.runstop import KILL_LIMIT_S, UNWIND_S, HungError, RunStop, StoppableProcess, run_limited
from perfboard_mcp import answers
from perfboard_mcp.engine import START_TIMEOUT_S, Engine, EngineError, default_engine_binary, repo_root

OUT_DIR = repo_root() / "build" / "launch-boards"
OPEN_LIST = repo_root() / "tests" / "boards" / "open-boards.txt"
OPEN_DIR = repo_root() / "build" / "open-boards"
# Where exit check 2g looks for the limits page (L1-T9 writes it).
LIMITS_PAGE = publicpages.page("limits.md")
MCP_DIR = repo_root() / "adapters" / "mcp"
# The `long_route` test (B663) is stopped after this long: it routes kit-dev-coldfire once (about 3 minutes).
LONG_ROUTE_LIMIT_S = 900.0
ROUTER = "loom"
# The placement search's seed: the MCP tool's (PlacementJob.seed unset is 1), named so the row says it.
PLACE_SEED = 1
PLACEMENTS = ("engineer's", "ours")
OURS_ROW = "ours"
# Every footprint on any board: a region far larger than a board (as the MCP adapter asks).
_EVERYWHERE = pb.Box2(min=pb.Vec2(x_nm=-(10**12), y_nm=-(10**12)), max=pb.Vec2(x_nm=10**12, y_nm=10**12))
_MANY = 10**6
_LABEL = re.compile(r"[A-Za-z0-9_-][A-Za-z0-9._-]*")
# An end of an unrouted connection that is not a pad (docs/design/ai-views.md, "Connection ends").
_NOT_A_PAD = re.compile(r"^(via|track|arc|zone|item)@")
# The M7b boards' licence, and where it is stated.
_DEMO_LICENCE = "CC-BY-SA-4.0 (third_party/kicad/LICENSE.README: KiCad's demos)"
# A socket name for each container this program starts.
_CONTAINERS = itertools.count(1)


class RefusedError(ValueError):
    """The request is not allowed or can't be understood; the message says why."""


@dataclass(frozen=True)
class LaunchBoard:
    """One launch board: the board file as the user gives it, and where it comes from."""

    key: str
    path: Path
    origin: str  # "KiCad demo" or "<url> at <commit>"
    licence: str
    listed_layers: int | None  # what open-boards.txt says; None for the M7b boards
    reason: str


# --- the board set ---


def m7b_boards() -> list[LaunchBoard]:
    """The three M7b boards, each the engineer's board as KiCad ships it."""
    return [
        LaunchBoard(
            key,
            board.reference,
            "KiCad demo",
            _DEMO_LICENCE,
            None,
            "an M7b board (Loom's stage 1 was measured on it)",
        )
        for key, board in BAR_BOARDS.items()
    ]


def read_open_list(path: Path = OPEN_LIST, folder: Path = OPEN_DIR) -> list[LaunchBoard]:
    """The open boards of the list, each at its fetched place (build/open-boards/<name>/repo/<board>).
    RefusedError for a line that is not in the list's form."""
    boards: list[LaunchBoard] = []
    for number, line in enumerate(path.read_text().splitlines(), 1):
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        fields = line.split(maxsplit=7)
        if len(fields) < 8 or not fields[4].isdigit():
            raise RefusedError(f"{path}:{number}: not `name url commit board layers licence file why`")
        name, url, commit, board, layers, licence, licence_file, reason = fields
        boards.append(
            LaunchBoard(
                name,
                folder / name / "repo" / board,
                f"{url} at {commit}",
                f"{licence} ({licence_file})",
                int(layers),
                reason,
            )
        )
    return boards


def board_set() -> list[LaunchBoard]:
    """The launch board set: the M7b boards, then the open list's (their files may not be fetched yet)."""
    return m7b_boards() + read_open_list()


def choose(boards: list[LaunchBoard], names: list[str] | None) -> list[LaunchBoard]:
    """The boards named, in the set's order (all when `names` is None); RefusedError for an unknown name or
    a board file that is not there."""
    known = {board.key: board for board in boards}
    if names is not None:
        unknown = [name for name in names if name not in known]
        if unknown:
            raise RefusedError(f"unknown board {', '.join(unknown)}: the boards are {', '.join(known)}")
    chosen = [board for board in boards if names is None or board.key in names]
    missing = [board.key for board in chosen if not board.path.is_file()]
    if missing:
        raise RefusedError(
            f"no board file for {', '.join(missing)}: "
            "run scripts/get-open-boards.sh first (cloud machine only)"
        )
    return chosen


def as_demo_board(board: LaunchBoard) -> DemoBoard:
    """`board` as the route bar's DemoBoard, for with_dangling_checked, which reads only `reference` and
    `start` (both the user's board here); the job fields are never used."""
    if board.key in BAR_BOARDS:
        demo = BAR_BOARDS[board.key]
        return DemoBoard(
            key=demo.key, title=demo.title, reference=demo.reference, start=demo.reference,
            start_is_routed=True, setup_requests=None, job_requests=demo.job_requests, ground=demo.ground,
            is_timed=False, target_s=None, credit=demo.credit,
        )  # fmt: skip
    return DemoBoard(
        key=board.key, title=board.key, reference=board.path, start=board.path, start_is_routed=True,
        setup_requests=None, job_requests=board.path, ground="GND", is_timed=False, target_s=None,
        credit=board.origin,
    )  # fmt: skip


# --- what the board file says (no engine) ---


@dataclass(frozen=True)
class FileFacts:
    """What the user's board file says: its version, the KiCad that saved it, zones by net, and what L1-T4's
    warnings would look at."""

    version: int | None
    generator_version: str
    zones: dict[str, list[str]]  # net: the copper layers its zones are on
    pair_like_nets: list[str]
    bga_class_parts: list[str]
    special_vias: list[str]
    rules_with_pairs_or_lengths: bool


_ZONE = re.compile(r"\(zone\s")
_ZONE_NET = re.compile(r'\(net_name\s+(?:"([^"]*)"|([^\s)]+))\)|\(net\s+"([^"]*)"\)')
_ZONE_LAYERS = re.compile(r"\(layers?\s+([^()]*)\)")
_NET_NAMES = re.compile(
    r'\(net\s+\d+\s+(?:"([^"]*)"|([^\s)]+))\)|\(net_name\s+(?:"([^"]*)"|([^\s)]+))\)|\(net\s+"([^"]*)"\)'
)
_FOOTPRINT = re.compile(r'\((?:footprint|module)\s+"?([^"\s)]+)"?')
_SPECIAL_VIA = re.compile(r"\(via\s+(blind|buried|micro)\b")
_GENERATOR = re.compile(r'\(generator_version\s+"([^"]*)"\)')
# Footprint names that say the part is BGA-class (balls under the body, or a chip-scale package).
_BGA_WORDS = re.compile(r"BGA|WLCSP|(?<![A-Z])CSP", re.IGNORECASE)
# Name endings of the two halves of a pair: P and N, plus and minus.
_PAIR_ENDS = (("+", "-"), ("_P", "_N"), ("DP", "DM"), ("DP", "DN"), ("_p", "_n"))


def _zone_nets(text: str) -> dict[str, list[str]]:
    """Each net's zone layers, from the zones' first lines (a keepout zone has no net and is left out)."""
    zones: dict[str, set[str]] = {}
    for found in _ZONE.finditer(text):
        head = text[found.end() : found.end() + 800]
        net = _ZONE_NET.search(head)
        layers = _ZONE_LAYERS.search(head)
        name = next((group for group in net.groups() if group), "") if net else ""
        if not name or layers is None:
            continue
        for layer in re.findall(r'"([^"]+)"|(\S+)', layers.group(1)):
            zones.setdefault(name, set()).add(layer[0] or layer[1])
    return {net: sorted(layers) for net, layers in sorted(zones.items())}


def _pair_like(names: set[str]) -> list[str]:
    """Nets whose name has a partner that differs only in its pair ending ("USB_D+" and "USB_D-"). KiCad's
    own names for unnamed nets ("Net-(U202-C1+)", a pump capacitor's pins) are left out."""
    found: set[str] = set()
    for name in names:
        if name.startswith(("Net-(", "unconnected-")):
            continue
        for plus, minus in _PAIR_ENDS:
            if name.endswith(plus) and name[: -len(plus)] + minus in names:
                found |= {name, name[: -len(plus)] + minus}
    return sorted(found)


def file_facts(board: Path) -> FileFacts:
    """The facts of the board file and its rules file (`<board>.kicad_dru`, if there)."""
    text = board.read_text(errors="replace")
    names = {next(group for group in found if group) for found in _NET_NAMES.findall(text) if any(found)}
    footprints = Counter(name for name in _FOOTPRINT.findall(text) if _BGA_WORDS.search(name))
    rules = board.with_suffix(".kicad_dru")
    rules_text = rules.read_text(errors="replace") if rules.exists() else ""
    generator = _GENERATOR.search(text[:2000])
    return FileFacts(
        version=answers.board_file_version(text[:500].encode()),
        generator_version=generator.group(1) if generator else "",
        zones=_zone_nets(text),
        pair_like_nets=_pair_like(names),
        bga_class_parts=[f"{name} x{count}" for name, count in sorted(footprints.items())],
        special_vias=sorted(
            {f"{kind} x{count}" for kind, count in Counter(_SPECIAL_VIA.findall(text)).items()}
        ),
        rules_with_pairs_or_lengths=bool(re.search(r"diff_pair|\blength\b", rules_text)),
    )


def warnings_noted(facts: FileFacts, copper_layers: int, has_outline: bool) -> list[str]:
    """The warnings a launch user would get at open (L1-T4's list), as this board would meet them."""
    found = []
    if copper_layers >= 6:
        found.append(f"{copper_layers} copper layers")
    if facts.pair_like_nets:
        shown = ", ".join(facts.pair_like_nets[:6]) + (" ..." if len(facts.pair_like_nets) > 6 else "")
        found.append(f"pair-like nets ({len(facts.pair_like_nets)}: {shown})")
    if facts.rules_with_pairs_or_lengths:
        found.append("pair or length rules in its rules file")
    if facts.bga_class_parts:
        found.append(f"BGA-class parts ({', '.join(facts.bga_class_parts)})")
    if not has_outline:
        found.append("no closed outline")
    if facts.special_vias:
        found.append(f"blind, buried or micro vias ({', '.join(facts.special_vias)})")
    return found


# --- engines ---

# An engine for one run: `starter(board_root, stop)` gives the engine and how to turn a path under
# `board_root` into the path the engine sees; it registers with `stop` how to end the engine
# (runstop.RunStop), so the run's time limit can stop it.
EngineStarter = Callable[
    [Path, RunStop], contextlib.AbstractAsyncContextManager[tuple[Engine, Callable[[Path], Path]]]
]


async def _wait_for_socket(socket: Path, process: StoppableProcess, timeout_s: float) -> None:
    """Until the engine's socket file is there; an engine that stops or takes too long is an EngineError."""
    deadline = time.monotonic() + timeout_s
    while not socket.exists():
        if not process.is_running():
            raise EngineError("ENGINE_STOPPED", f"the engine stopped while starting: {process.log_tail(5)}")
        if time.monotonic() > deadline:
            raise EngineError("ENGINE_TIMEOUT", f"the engine did not start in time: {process.log_tail(5)}")
        await asyncio.sleep(0.1)


@contextlib.asynccontextmanager
async def build_engine(
    board_root: Path, stop: RunStop
) -> AsyncIterator[tuple[Engine, Callable[[Path], Path]]]:
    """The build tree's engine (`serve`, as the MCP adapter starts it, but in a process group of its own so a
    stop ends all of it) on `board_root`; paths as they are."""
    binary = default_engine_binary()
    if not binary.is_file():
        raise EngineError("ENGINE_MISSING", f"no engine at {binary}", "build it first: scripts/build.sh")
    folder = Path(tempfile.mkdtemp(prefix="perfboard-launch-engine-"))
    address = f"unix:{folder / 'engine.sock'}"
    command = [str(binary), "serve", "--board-root", str(board_root), "--listen", address]
    if shutil.which("setpriv") is not None:
        command = ["setpriv", "--pdeathsig", "TERM", *command]
    engine: Engine | None = None
    try:
        process = StoppableProcess(command, folder / "engine.log")
        stop.register(process.stop, process.log_tail)
        try:
            await _wait_for_socket(folder / "engine.sock", process, START_TIMEOUT_S)
            engine = Engine(address)
            await engine.wait_ready(60)
            yield engine, lambda path: path
        finally:
            if engine is not None:
                await engine.close()
            await process.stop()
    finally:
        shutil.rmtree(folder, ignore_errors=True)


# How long a call of the container tool (stop, rm) may take: a tool that hangs must not hold the bar (B605).
TOOL_TIMEOUT_S = 30.0


def _run_tool(command: list[str], timeout_s: float = TOOL_TIMEOUT_S) -> None:
    """A container tool call that ends within `timeout_s`; one that fails, is missing or hangs is let go."""
    with contextlib.suppress(OSError, subprocess.TimeoutExpired):
        subprocess.run(command, capture_output=True, check=False, timeout=timeout_s)


@contextlib.asynccontextmanager
async def image_engine(
    image: str, tool: str, board_root: Path, stop: RunStop
) -> AsyncIterator[tuple[Engine, Callable[[Path], Path]]]:
    """The image's engine: `engine serve` in a container with no network, `board_root` mounted read-only at
    /boards, its socket in a folder of its own mounted at /sock; paths under `board_root` as the engine sees
    them. The container is stopped and removed at the end, and by a stop (the container's own stop first:
    SIGTERM, then SIGKILL after 10 s)."""
    folder = Path(tempfile.mkdtemp(prefix="perfboard-launch-"))
    name = f"perfboard-launch-{os.getpid()}-{next(_CONTAINERS)}"
    command = [
        tool, "run", "--rm", "--init", "--network", "none", "--name", name,
        "-v", f"{board_root}:/boards:ro", "-v", f"{folder}:/sock", image,
        "engine", "serve", "--board-root", "/boards", "--listen", "unix:/sock/engine.sock",
    ]  # fmt: skip
    process = StoppableProcess(command, folder / "container.log")

    async def end_container() -> str:
        await asyncio.to_thread(_run_tool, [tool, "stop", "-t", "10", name])
        ended = await process.stop()
        await asyncio.to_thread(_run_tool, [tool, "rm", "-f", name])
        return f"container {ended}"

    stop.register(end_container, process.log_tail)
    engine: Engine | None = None
    try:
        await _wait_for_socket(folder / "engine.sock", process, 120)
        engine = Engine(f"unix:{folder / 'engine.sock'}")
        await engine.wait_ready(60)
        yield engine, lambda path: Path("/boards") / path.relative_to(board_root)
    finally:
        if engine is not None:
            await engine.close()
        await end_container()
        shutil.rmtree(folder, ignore_errors=True)


# --- one run ---


def _header(node: Any) -> dict[str, Any]:
    """The object holding "engine_commit" somewhere in a journal's first line; empty if none."""
    if isinstance(node, dict):
        if "engine_commit" in node:
            return node
        for value in node.values():
            if found := _header(value):
                return found
    return {}


async def _footprints(engine: Engine, branch: pb.BranchRef) -> bytes:
    """The footprint view of every part: ref, value, library name, anchor, angle, side, box, pad count."""
    request = pb.QueryRequest(branch=branch, region=_EVERYWHERE, max_items=_MANY)
    return (await engine.query(request)).items_json


async def _parts(engine: Engine, branch: pb.BranchRef) -> int:
    return len(json.loads(await _footprints(engine, branch))["footprints"])


async def placement_sha256(engine: Engine, branch: pb.BranchRef) -> str:
    """A digest of where every part stands: the sha256 of the footprint view (the same bytes for the same
    board state, in any process: docs/design/ai-views.md). Exit check 2b's "same placement" (the engine does
    not print its model digest over gRPC yet: BACKLOG B429)."""
    return hashlib.sha256(await _footprints(engine, branch)).hexdigest()


async def _rails(engine: Engine, branch: pb.BranchRef) -> dict[str, str]:
    """Each power, ground or unknown net's role, from the decoupling view."""
    view = await engine.query(pb.QueryRequest(branch=branch, decoupling=True, max_items=_MANY))
    return {rail["net"]: rail["role"] for rail in json.loads(view.items_json).get("rails", [])}


class _Steps:
    """Each step's time in ms, by name."""

    def __init__(self) -> None:
        self.ms: dict[str, float] = {}

    @contextlib.contextmanager
    def timed(self, name: str) -> Iterator[None]:
        start = time.perf_counter()
        yield
        self.ms[name] = round((time.perf_counter() - start) * 1000.0, 1)


def placement_job(branch: pb.BranchRef) -> pb.PlacementJob:
    """The placement job the MCP tool place_parts sends with its defaults, the seed named."""
    return pb.PlacementJob(
        branch=branch,
        seed=PLACE_SEED,
        seeds=0,
        time_budget_ms=answers.DEFAULT_PLACE_S * 1000,
        intent="place parts",
        gap_nm=answers.gap_to_nm(answers.DEFAULT_GAP_MM),
    )


def route_job(branch: pb.BranchRef) -> pb.RouteJob:
    """The route job the MCP tool route_board sends on moved parts (or with existing_tracks "clear")."""
    return pb.RouteJob(
        branch=branch,
        time_budget_ms=answers.DEFAULT_ROUTE_S * 1000,
        clear_existing=True,
        intent="route the board",
        router=ROUTER,
    )


def _save_outcome(target: str, exported: pb.ExportResponse) -> dict[str, Any]:
    """What save_board would write for the user's KiCad, from the engine's downgrade report."""
    if not target:
        return {
            "target": "",
            "outcome": "newest format (the user's file is a nightly's or of no known version)",
        }
    downgrade = exported.downgrade
    return {
        "target": target,
        "outcome": pb.KicadDowngrade.Outcome.Name(downgrade.outcome),
        "file_version": downgrade.file_version,
        "changes": [
            {
                "kind": pb.DowngradeChange.Kind.Name(change.kind),
                "feature": change.feature,
                "count": change.count,
                "detail": change.detail,
            }
            for change in downgrade.changes
        ],
        "reason": downgrade.reason,
        "notes": list(downgrade.notes),
    }


async def shipped_row(engine: Engine, board: Path) -> dict[str, Any]:
    """The board as shipped: its parts, layers, outline, metrics, the nets' roles, a full DRC and the physics
    checks (Analyze, as `_physics` keeps them); and the engine's commits (its journal header)."""
    steps = _Steps()
    with steps.timed("open"):
        info = await engine.open_session(board)
    branch = pb.BranchRef(session_id=info.session_id, branch_id=info.main_branch_id)
    try:
        header = _header(json.loads((await engine.journal(info.session_id)).splitlines()[0]))
        parts = await _parts(engine, branch)
        rails = await _rails(engine, branch)
        with steps.timed("drc"):
            report = await engine.run_drc(branch)
        drc = drc_counts(report)
        physics = await _physics(engine, branch, steps)  # the board as its engineer left it (B834)
    finally:
        await engine.close_session(info.session_id)
    return {
        **physics,
        "parts": parts,
        "copper_layers": info.copper_layer_count,
        "has_outline": info.HasField("outline_area_mm2"),
        **board_numbers(info.metrics),
        "rails": rails,
        "drc": drc,
        "copper_findings": copper_findings(report),
        "steps_ms": steps.ms,
        "engine_commit": str(header.get("engine_commit", "")),
        "kicad_commit": str(header.get("kicad_commit", "")),
    }


def read_track_locks(board: Path) -> dict[str, bool] | None:
    """The board file's old tracks and vias with their locks (`boardfile.track_locks`); None if the file can
    not be read (2e then reads "not judged yet")."""
    try:
        return track_locks(board.read_text())
    except (OSError, BoardFileError):
        return None


def with_old_tracks(row: dict[str, Any], locks: dict[str, bool] | None) -> dict[str, Any]:
    """The row with each finding after the placement marked by what the board as given says of its items:
    an old unlocked track or via (the route clears it), a locked one, or none (exit check 2e, B780). The
    row is returned as it is when it has no such findings (the engineer's, a refused one) or when the board
    file could not be read (`locks` None): 2e then reads "not judged"."""
    if "placed_copper_findings" not in row or locks is None:
        return row
    return {
        **row,
        "placed_copper_findings": mark_old_tracks(row["placed_copper_findings"], locks),
        "old_tracks_known": True,
    }


def drc_joints(report: pb.CheckReport) -> list[list[str]]:
    """KiCad's `unconnected_items` findings as [net, part, part], the parts in order ("copper" for an end that
    is not a part's pad: the report names a pad's part, not the pad, BACKLOG B662); "?" for a net it does
    not give."""
    joints = []
    for finding in report.findings:
        if finding.type != "unconnected_items":
            continue
        ends = sorted(item.refdes or "copper" for item in finding.items)
        nets = sorted(set(finding.nets))
        joints.append([nets[0] if len(nets) == 1 else "?", *ends])
    return sorted(joints)


def drc_unconnected(report: pb.CheckReport) -> int:
    """The `unconnected_items` count of a DRC report (the report's exact per-type counts)."""
    return sum(count.errors + count.warnings for count in report.counts if count.type == "unconnected_items")


def _placement_facts(report: pb.PlacementReport) -> dict[str, Any]:
    return {
        "seed": PLACE_SEED,
        "legal": report.legal,
        "repeatable": report.repeatable,
        "parts": report.parts,
        "movable": report.movable,
        "fixed": len(report.fixed),
        "seeds_legal": sum(seed.legal for seed in report.seeds),
        "seeds": len(report.seeds),
        "hpwl_before_mm": round(report.before.hpwl_nm / 1e6, 1),
        "hpwl_after_mm": round(report.after.hpwl_nm / 1e6, 1),
        "copper_check": _copper_check_facts(report.copper_check),
    }


def _copper_check_facts(check: pb.CopperCheck) -> dict[str, Any]:
    """The placement answer's copper check (L1-P1) as far as line 2f's note needs: how it ended, and how many
    findings the search's winner had (why a seed was passed over)."""
    return {
        "outcome": pb.CopperCheck.Outcome.Name(check.outcome),
        "seeds_checked": check.seeds_checked,
        "winner_findings": check.findings_total,
    }


def _rule_break(rule_break: pb.PartRuleBreak) -> dict[str, Any]:
    """One rule one part breaks in a refused placement's best try, as the engine reports it (L1-P2)."""
    return {
        "part": rule_break.part,
        "rule": pb.PartRuleBreak.Rule.Name(rule_break.rule),
        "others": list(rule_break.others),
        "others_total": rule_break.others_total,
        "as_given": rule_break.as_given,
        "fixed": rule_break.fixed,
    }


def refusal_record(done: pb.JobDone, job: pb.PlacementJob) -> dict[str, Any]:
    """A refused placement as the run keeps it (`placement_refused`): the engine's code and message (line 2b
    and the refusal columns read them) and, for exit check 15b (B859), each rule a part breaks in the best try
    with the other parts or areas, whether it broke the same rule before the job and whether it is a fixed
    part (the engine's PlacementReport), and the answer place_parts gives for it, word for word."""
    error = done.apply_result.transaction_error
    return {
        "code": error.code,
        "message": error.message,
        "rule_breaks": [_rule_break(rule_break) for rule_break in done.placement_report.rule_breaks],
        "answer": placegap.refusal_answer(done, job),
    }


async def _placement_or_refusal(engine: Engine, job: pb.PlacementJob) -> pb.JobDone | dict[str, Any]:
    """The placement job's JobDone when it committed; when the engine refused it as not legal, the refusal's
    record (`refusal_record`; a refusal sent as an error event has no report, so only its code and message).
    Any other error is raised."""
    try:
        done = await job_done(engine.place(job))
    except EngineError as error:
        if error.code != barlines.REFUSED_CODE:
            raise
        return {"code": error.code, "message": error.message}
    if done.apply_result.committed:
        return done
    if done.apply_result.transaction_error.code != barlines.REFUSED_CODE:
        raise not_committed(done)
    return refusal_record(done, job)


async def _place_ours(
    engine: Engine, branch: pb.BranchRef, steps: _Steps
) -> tuple[dict[str, Any], dict[str, Any] | None]:
    """Our placement: its facts and the findings the placed board has (exit check 2e), each with its items'
    kinds and locks when the engine gives them. A placement the engine
    refuses is no failure: the second answer is the refusal's record (`refusal_record`, and the board's
    placement hash: 2e checks that nothing moved), and nothing is routed."""
    with steps.timed("place"):
        placed = await _placement_or_refusal(engine, placement_job(branch))
    if isinstance(placed, dict):
        refused = {
            "placement_refused": placed,
            "placement_sha256": await placement_sha256(engine, branch),
            "steps_ms": steps.ms,
        }
        return {}, refused
    with steps.timed("drc_placed"):
        findings = copper_findings(await engine.run_drc(branch))
    return {
        "placement_facts": _placement_facts(placed.placement_report),
        "placed_copper_findings": findings,
        # Every finding has the engine's own item kinds and locks (B723): line 2e reads them (B832).
        "item_kinds_known": all("drc_items" in record for record in findings),
    }, None


async def _route_and_check(
    engine: Engine, branch: pb.BranchRef, steps: _Steps, target: str, kicad_cli: Path | None
) -> dict[str, Any]:
    """The route, a full DRC, the connections left, the route answer as the MCP tool writes it (from the same
    two views: tools.Workbench._still_open), the export save_board asks for (`target`: the user's KiCad) and,
    with a `kicad_cli`, its report on the saved board."""
    with steps.timed("route"):
        routed = await job_result(engine.route(route_job(branch)))
    route = route_record(routed)
    with steps.timed("drc"):
        full = await engine.run_drc(branch)
    left = await open_connections(engine, branch)
    rails = await _rails(engine, branch)
    still_open = answers.open_connections(left, {"rails": [{"net": n, "role": r} for n, r in rails.items()]})
    answer = answers.route_summary(routed, answers.existing_tracks("clear", False, ROUTER), still_open)
    with steps.timed("save"):
        exported = await engine.export_kicad(branch, target)
    cli = await _cli_facts(kicad_cli, exported, steps)
    return {
        **board_numbers(routed.apply_result.metrics),
        "connections": int(route.get("connections", 0)),
        "routed": round(float(route.get("completion", 0.0)), 4),
        "router": route.get("router", ""),
        "tracks_sha256": route.get("tracks_sha256", ""),
        "stacked_vias": route.get("stacked_vias"),
        "may_have_hit_time_limit": bool(route.get("may_have_hit_time_limit", False)),
        "rip_up_cut_short": bool(route.get("rip_up_cut_short", False)),
        "nets_not_tried": route.get("nets_not_tried", []),
        "loom": route.get("loom"),
        "route_step_ms": route["step_ms"],
        "drc": drc_counts(full),
        "copper_findings": copper_findings(full),
        "answer": answer,
        "open_list": [[c["net"], c["a"], c["b"]] for c in left.get("unrouted", [])],
        "drc_unconnected": drc_unconnected(full),
        "drc_joints": drc_joints(full),
        **cli,
        "left": left.get("unrouted", []),
        "left_more": left.get("more", 0),
        "save": _save_outcome(target, exported),
    }


async def _cli_facts(kicad_cli: Path | None, exported: pb.ExportResponse, steps: _Steps) -> dict[str, Any]:
    """kicad-cli's report on the saved board, as the run keeps it (clireport.py); nothing without a
    `kicad_cli`; `cli_failed` says why when it gave no report."""
    if kicad_cli is None:
        return {}
    try:
        with steps.timed("kicad_cli"):
            report = await asyncio.to_thread(run_kicad_cli, kicad_cli, dict(exported.files))
    except KicadCliError as error:
        return {"cli_failed": str(error)}
    return {
        "cli_unconnected": report.count,
        "cli_joints": [list(joint) for joint in report.joints],
        "cli_not_understood": report.not_understood,
    }


def _physics_findings(report: pb.AnalysisReport) -> tuple[int, int]:
    """How many findings one physics report lists, and how many the engine counted in all: loops (hot and
    decoupling), return-path gaps and layer changes (only the likely fast ones are listed unless
    `list_slow_findings`; the rest are counted: `gap_count`, `layer_change_count`), or track-width checks."""
    detail = report.WhichOneof("detail")
    if detail == "power_loops":
        listed = len(report.power_loops.hot_loops) + len(report.power_loops.decoupling_loops)
        return listed, listed
    if detail == "return_path":
        path = report.return_path
        return len(path.gaps) + len(path.layer_changes), path.gap_count + path.layer_change_count
    if detail == "too_thin":
        return len(report.too_thin.checks), len(report.too_thin.checks)
    return 0, 0


def physics_facts(result: pb.AnalyzeResult, asked: list[str]) -> dict[str, Any]:
    """What exit check 3 reads of one Analyze answer: a digest of its bytes and of the answer check_physics
    would write from it (the same in two processes, or not), and per report its findings and whether it names
    a source or a heuristic in its report-wide lists (`sources`, `heuristics`: the words a finding carries
    itself, such as a hot loop's `why`, are not read), and whether it read stale pour fills."""
    return {
        "result_sha256": hashlib.sha256(result.SerializeToString(deterministic=True)).hexdigest(),
        "answer_sha256": hashlib.sha256(answers.physics_answer(result, asked).encode()).hexdigest(),
        "reports": [
            {
                "kind": pb.AnalysisKind.Name(report.kind),
                "findings": _physics_findings(report)[0],
                "counted": _physics_findings(report)[1],
                "sources": len(report.sources),
                "heuristics": len(report.heuristics),
                "fills_stale": report.fills_stale,
            }
            for report in result.reports
        ],
    }


async def _physics(engine: Engine, branch: pb.BranchRef, steps: _Steps) -> dict[str, Any]:
    """Exit check 3: Analyze on the board as it stands (every kind, the whole board, no currents given), as
    the run keeps it (`physics_facts`), or the engine's error."""
    asked = list(answers.PHYSICS_CHECKS)
    request = pb.AnalyzeRequest(
        branch=branch, kinds=[answers.PHYSICS_CHECKS[name] for name in asked], full=True
    )
    try:
        with steps.timed("analyze"):
            result = await engine.analyze(request)
    except EngineError as error:
        return {"physics": {"error": f"{error.code}: {error.message}"}}
    return {"physics": physics_facts(result, asked)}


async def routed_row(
    engine: Engine, board: Path, placement: str, target: str, kicad_cli: Path | None = None
) -> dict[str, Any]:
    """One placement routed: ours placed first ("ours"), or the engineer's as it is; then the route, its
    checks and the export save_board would ask for (see `_route_and_check`), and the physics (`_physics`).
    A refused placement is a row (`placement_refused`), not a failure; the physics then reads the board as
    given."""
    steps = _Steps()
    with steps.timed("open"):
        info = await engine.open_session(board)
    branch = pb.BranchRef(session_id=info.session_id, branch_id=info.main_branch_id)
    try:
        row: dict[str, Any] = {}
        if placement == "ours":
            row, refused = await _place_ours(engine, branch, steps)
            if refused is not None:
                return {**refused, **await _physics(engine, branch, steps)}
        row["placement_sha256"] = await placement_sha256(engine, branch)
        row.update(await _route_and_check(engine, branch, steps, target, kicad_cli))
        row.update(await _physics(engine, branch, steps))
        return {**row, "steps_ms": steps.ms}
    finally:
        await engine.close_session(info.session_id)


async def one_run(
    starter: EngineStarter,
    board: LaunchBoard,
    opened: Path,
    placement: str,
    repeat: int,
    target: str,
    limit_s: float | None = None,
    kicad_cli: Path | None = None,
    kill_limit_s: float = KILL_LIMIT_S,
    unwind_s: float = UNWIND_S,
    locks: dict[str, bool] | None = None,
) -> dict[str, Any]:
    """One run in a fresh engine on the board's folder: its record, or how the engine failed it. A run still
    going after its time limit (`limit_s`: barlines.run_limit_s) has its engine stopped (for at most
    `kill_limit_s`) and is written `hung` (the limit, when it was stopped, how the engine ended, its last
    output): never as failed (B605). `locks`: the board's old tracks (read_track_locks, once per board)."""
    stop = RunStop()

    async def work() -> dict[str, Any]:
        async with starter(opened.parent, stop) as (engine, inside):
            if placement == "as shipped":
                return await shipped_row(engine, inside(opened))
            return with_old_tracks(
                await routed_row(engine, inside(opened), placement, target, kicad_cli), locks
            )

    async def limited() -> dict[str, Any]:
        limit = run_limit_s(placement) if limit_s is None else limit_s
        try:
            return await run_limited(limit, work, stop, unwind_s, kill_limit_s)
        except HungError as error:
            return {"hung": error.hung.as_record()}

    return await logged({"board": board.key, "placement": placement, "repeat": repeat}, limited)


# --- reading the runs ---


def _is_inner(layer: str) -> bool:
    """Whether a zone's layer is an inner copper layer: "In1.Cu", or a KiCad 5 board's own name for one
    ("GND", "PWR"); the outer ones are F.Cu and B.Cu (and "F&B.Cu", "*.Cu" for both)."""
    return layer not in ("F&B.Cu", "*.Cu") and not layer.startswith(("F.", "B."))


def net_kind(net: str, roles: dict[str, str], zones: dict[str, list[str]]) -> str:
    """Which kind of net a left connection is on."""
    layers = zones.get(net, [])
    if roles.get(net) in ("power", "ground"):
        if any(_is_inner(layer) for layer in layers):
            return "power/ground, plane"
        return "power/ground, pour" if layers else "power/ground, no zone"
    return "other net with a zone" if layers else "signal"


KINDS = (
    "power/ground, plane",
    "power/ground, pour",
    "power/ground, no zone",
    "other net with a zone",
    "signal",
)


def left_by_net(run: dict[str, Any], roles: dict[str, str], zones: dict[str, list[str]]) -> dict[str, Any]:
    """The connections left, by net, with each net's kind and its pads left open; and the counts by kind."""
    nets: dict[str, dict[str, Any]] = {}
    for connection in run["left"]:
        net = nets.setdefault(
            connection["net"],
            {"kind": net_kind(connection["net"], roles, zones), "connections": 0, "pads": set()},
        )
        net["connections"] += 1
        net["pads"] |= {end for end in (connection["a"], connection["b"]) if not _NOT_A_PAD.match(end)}
    by_kind = Counter[str]()
    for net in nets.values():
        by_kind[net["kind"]] += net["connections"]
        net["pads"] = sorted(net["pads"])
    return {
        "nets": dict(sorted(nets.items())),
        "by_kind": {kind: by_kind[kind] for kind in KINDS if by_kind[kind]},
    }


def _good(runs: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """The runs that routed (not failed, not hung, not a refused placement), and each as-shipped run that
    opened."""
    return [run for run in runs if run_kind(run) == "ok"]


def board_summary(
    board: LaunchBoard,
    facts: FileFacts,
    rows: list[dict[str, Any]],
    baseline: dict[str, int | None] | None = None,
) -> dict[str, Any]:
    """Everything known of one board: its file's facts, the shipped row, each placement's runs, the nets left
    and exit check 2's lines (barlines.py; `baseline`: the first run's connections left, or None)."""
    by_placement: dict[str, list[dict[str, Any]]] = {}
    for row in sorted(rows, key=lambda r: r["repeat"]):
        by_placement.setdefault(row["placement"], []).append(row)
    shipped_runs = _good(by_placement.get("as shipped", []))
    summary: dict[str, Any] = {
        "board": board.key,
        "file": str(board.path.relative_to(repo_root()))
        if board.path.is_relative_to(repo_root())
        else str(board.path),
        "origin": board.origin,
        "licence": board.licence,
        "reason": board.reason,
        "file_version": facts.version,
        "generator_version": facts.generator_version,
        "zones": facts.zones,
        "runs": by_placement,
    }
    shipped = shipped_runs[0] if shipped_runs else None
    if shipped is not None:
        summary["shipped"] = shipped
        summary["warnings_noted"] = warnings_noted(facts, shipped["copper_layers"], shipped["has_outline"])
    engineer_good = _good(by_placement.get("engineer's", []))
    engineer_hash = engineer_good[0].get("placement_sha256") if engineer_good else None
    placements: dict[str, Any] = {}
    for placement in PLACEMENTS:
        runs = by_placement.get(placement, [])
        good = _good(runs)
        entry = barlines.row_lines(
            placement, f"{board.key}/{placement}", shipped, runs, baseline, engineer_hash=engineer_hash
        )
        if good:
            entry["left"] = left_by_net(good[0], shipped["rails"] if shipped else {}, facts.zones)
            same = {
                run.get("placement_sha256") or json.dumps(run.get("placement_facts"), sort_keys=True)
                for run in good
            }
            entry["same_placement"] = len(same) == 1
        placements[placement] = entry
    summary["placements"] = placements
    return summary


# --- the table ---


def _seconds(ms: float | None) -> str:
    return "—" if ms is None else f"{ms / 1000:,.1f}"


def _times(runs: list[dict[str, Any]]) -> str:
    """Open / place / route / DRC / save in s, each run's, "/"-joined within a step."""
    good = _good(runs)
    steps = ("open", "place", "drc_placed", "route", "drc", "save", "kicad_cli")
    return "; ".join(
        f"{step} " + " / ".join(_seconds(run["steps_ms"].get(step)) for run in good)
        for step in steps
        if any(step in run["steps_ms"] for run in good)
    )


def _save_cell(run: dict[str, Any]) -> str:
    save = run["save"]
    if not save["target"]:
        return str(save["outcome"])
    # Nothing is written in the run: the cell says what save_board would do for this KiCad.
    words = {
        "OUTCOME_WRITTEN": "would write",
        "OUTCOME_REFUSED_LOSS": "would REFUSE (loss)",
        "OUTCOME_REFUSED_BLOCKED": "would REFUSE (blocked)",
        "OUTCOME_REFUSED_NO_RULE": "would REFUSE (no rule)",
    }
    text = f"KiCad {save['target']}: {words.get(save['outcome'], save['outcome'])}"
    if save["changes"]:
        text += " (" + ", ".join(f"{c['feature']} x{c['count']}" for c in save["changes"]) + ")"
    return text


def _left_cell(entry: dict[str, Any], run: dict[str, Any]) -> str:
    kinds = entry["left"]["by_kind"]
    if not kinds:
        return "0"
    return f"{run['unrouted']}: " + ", ".join(f"{kind} {count}" for kind, count in kinds.items())


def _hash_cell(runs: list[dict[str, Any]]) -> str:
    good = _good(runs)
    hashes = [run.get("tracks_sha256", "") for run in good]
    if not hashes or "" in hashes:
        return "none"
    same = len(set(hashes)) == 1 and len(hashes) == RUNS_PER_ROW
    return f"`{hashes[0][:8]}`" + (" (x2, equal)" if same else " DIFFER: " + ", ".join(h[:8] for h in hashes))


MEASURED_HEAD = (
    "| Board | Layers | Parts | Conn. | As shipped: routed, vias | Placement | Routed | Left, by kind "
    "| Vias | Copper findings (new by items vs shipped) | Track list | Save for the user's KiCad |"
)


def _no_route_cell(runs: list[dict[str, Any]], placement: str) -> str:
    """What the Routed column says of a row where no run routed: hung, refused or failed."""
    kinds = [run_kind(run) for run in runs]
    if "hung" in kinds:
        stopped_at = next(run["hung"]["limit_s"] for run in runs if run_kind(run) == "hung")
        return f"HUNG (stopped at {stopped_at:g} s)"  # the limit the run was stopped at, as recorded
    if not runs:
        return "not run"
    if set(kinds) == {"refused"}:
        return f"refused: {barlines.code_words(barlines.refusal(runs[0]).get('code', ''))}"
    failed = next(run for run in runs if run_kind(run) == "failed")
    return f"failed: {barlines.code_words(failed['failed']['code'])}"


def _routed_cell(run: dict[str, Any], runs: list[dict[str, Any]]) -> str:
    """The routed share, with a word for runs of the row that did not route."""
    text = f"{run['routed'] * 100:.1f} %"
    others = Counter(run_kind(other) for other in runs if run_kind(other) != "ok")
    return text + "".join(f" ({count} {kind})" for kind, count in others.items())


def _findings_cell(shipped: dict[str, Any] | None, run: dict[str, Any]) -> str:
    """The copper findings by type, and which are new by items against the board as shipped (B617)."""
    before, after = (shipped or {}).get("copper_findings"), run.get("copper_findings")
    if before is None or after is None:
        return f"{copper(run)} (new by items: not saved in the run's file)"
    return f"{copper(run)} (new by items: {said(new_findings(before, after))})"


def _unopened(summary: dict[str, Any]) -> str:
    runs = summary["runs"].get("as shipped", [])
    kinds = {run_kind(run) for run in runs}
    return "not opened (hung)" if "hung" in kinds else "not opened (failed)" if kinds else "not run"


def _shipped_cell(shipped: dict[str, Any] | None, run: dict[str, Any], summary: dict[str, Any]) -> str:
    """The "as shipped" cell of a routed row: the board's routed share and vias, or why it is not known."""
    if shipped is None:
        return _unopened(summary)
    if shipped["track_mm"] <= 0:
        return "not routed"
    share = 1 - shipped["unrouted"] / max(1, run["connections"])
    return f"{share * 100:.1f} %, {shipped['vias']}"


def table_lines(summaries: list[dict[str, Any]]) -> list[str]:
    """Exit check 2's table: what each row gave. Completion and vias are shown, never judged. A board whose
    as-shipped run did not open still has its rows (its layers and parts are not known)."""
    lines = [MEASURED_HEAD, "|---" * 12 + "|"]
    for summary in summaries:
        shipped = summary.get("shipped")
        layers, parts = (shipped["copper_layers"], shipped["parts"]) if shipped else ("—", "—")
        head = f"| {summary['board']} | {layers} | {parts} |"
        for placement in PLACEMENTS:
            runs = summary["runs"].get(placement, [])
            entry = summary["placements"][placement]
            good = _good(runs)
            if not good:
                lines.append(f"{head} — | — | {placement} | {_no_route_cell(runs, placement)} |" + " |" * 5)
                continue
            run = good[0]
            cells = [
                str(run["connections"]),
                _shipped_cell(shipped, run, summary),
                placement + (" (seed 1)" if placement == "ours" else ""),
                _routed_cell(run, runs),
                _left_cell(entry, run),
                str(run["vias"]),
                _findings_cell(shipped, run),
                _hash_cell(runs),
                _save_cell(run),
            ]
            lines.append(f"{head} " + " | ".join(cells) + " |")
    return lines


def _line_label(key: str) -> str:
    """A line's name for the counts: "2c" for kicad-cli's, "2c (engine's DRC)" for the second column, "3"
    for the physics (exit check 3)."""
    if key == "physics":
        return "3"
    return "2" + key[0] + (" (engine's DRC)" if key.endswith("_engine") else "")


def _judged(entry: dict[str, Any]) -> dict[str, dict[str, str]]:
    """A row's judged verdicts by key: lines a to f, and the physics when the row has it."""
    physics = {"physics": entry["physics"]} if "physics" in entry else {}
    return {**entry.get("lines", {}), **physics}


def gate_lines(summaries: list[dict[str, Any]]) -> list[str]:
    """Counts for gate LG: boards with power or ground pins left open, the lines that miss, the lines not
    judged, hung runs; and what is shown and never judged (completion, vias)."""
    pg_open: list[str] = []
    missing: list[str] = []
    unjudged: Counter[str] = Counter()
    hung = 0
    unfinished = 0
    more_vias: list[str] = []
    for summary in summaries:
        hung += sum(run_kind(run) == "hung" for runs in summary["runs"].values() for run in runs)
        for placement, entry in summary.get("placements", {}).items():
            nets = entry.get("left", {}).get("nets", {})
            pads = sum(len(net["pads"]) for net in nets.values() if net["kind"].startswith("power/ground"))
            if pads:
                pg_open.append(f"{summary['board']} {placement} ({pads} pads)")
            letters = [key for key, v in _judged(entry).items() if v["status"] == barlines.MISS]
            if letters:
                missing.append(f"{summary['board']} {placement} ({', '.join(map(_line_label, letters))})")
            unjudged.update(
                _line_label(key) for key, v in _judged(entry).items() if v["status"] == barlines.NOT_YET
            )
            good = _good(summary["runs"].get(placement, []))
            if good and good[0]["unrouted"]:
                unfinished += 1
            shipped = summary.get("shipped")
            if good and shipped and shipped["track_mm"] > 0 and good[0]["vias"] > shipped["vias"]:
                more_vias.append(f"{summary['board']} {placement}")
    boards_pg = sorted({row.split(" ")[0] for row in pg_open})
    not_yet = ", ".join(f"{label} {count}" for label, count in sorted(unjudged.items())) or "none"
    return [
        f"- Power or ground pins left open: on {len(boards_pg)} of {len(summaries)} boards "
        f"({', '.join(pg_open) or 'none'}).",
        f"- Rows that miss a line of 2a to 2f, or exit check 3: {len(missing)} "
        f"({', '.join(missing) or 'none'}).",
        f"- Rows not judged yet, by line: {not_yet}.",
        f"- Hung runs: {hung}.",
        f"- Shown, never judged: rows that leave connections {unfinished}; rows with more vias than the "
        f"board as shipped {len(more_vias)} ({', '.join(more_vias) or 'none'}).",
    ]


def _run_notes(placement: str, run: dict[str, Any]) -> str | None:
    """One line for a run that did not route: hung (with the engine's last output), refused or failed."""
    kind = run_kind(run)
    if kind == "hung":
        hung = run["hung"]
        return (
            f"- {placement} run {run['repeat']}: HUNG, the stop was over after {hung['after_s']} s "
            f"(limit {hung['limit_s']:g} s, fired at {hung['stopped_s']} s; the stop took the rest); "
            f"the engine: {hung['engine_ended']}; its last output: "
            f"{str(hung['engine_log_tail'])[:300] or 'none'}"
        )
    if kind == "refused":
        refused = barlines.refusal(run)
        return (
            f"- {placement} run {run['repeat']}: the placement was refused: {refused.get('code', '')}: "
            f"{str(refused.get('message', ''))[:300]}"
        )
    if kind == "failed":
        failed = run["failed"]
        return f"- {placement} run {run['repeat']} failed: {failed['code']}: {failed['message'][:300]}"
    return None


def _new_findings_note(shipped: dict[str, Any] | None, placement: str, run: dict[str, Any]) -> str | None:
    """The new copper findings by items, with the items of the first few: after the placement (ours), then
    after the route against the board as it was before it."""
    parts = []
    before = (shipped or {}).get("copper_findings")
    if placement == "ours" and before is not None and "placed_copper_findings" in run:
        fresh = new_findings(before, run["placed_copper_findings"])
        parts.append(f"after the placement {said(fresh)}")
    base = before if placement == "engineer's" else run.get("placed_copper_findings")
    if base is not None and "copper_findings" in run:
        fresh = new_findings(base, run["copper_findings"])
        shown = "; ".join(f"{r['type']} {' / '.join(r['items'])}" for r in fresh[:4])
        parts.append(f"after the route {said(fresh)}" + (f" (first: {shown})" if shown else ""))
    return f"- {placement}: new copper findings by items: " + "; ".join(parts) + "." if parts else None


def _board_header(summary: dict[str, Any]) -> list[str]:
    """A board's first lines: its file, where it comes from, what the as-shipped run found, the warnings noted
    and its zones (when the as-shipped run did not open: only the file's facts and the runs' notes)."""
    lines = [
        f"- File `{summary['file']}`, version {summary['file_version']}"
        f"{', saved by KiCad ' + summary['generator_version'] if summary['generator_version'] else ''}; "
        f"from {summary['origin']}; licence {summary['licence']}. {summary['reason']}"
    ]
    shipped = summary.get("shipped")
    if shipped is None:
        runs = summary["runs"].get("as shipped", [])
        return lines + [note for run in runs if (note := _run_notes("as shipped", run))]
    zones = "; ".join(f"{net} on {', '.join(layers)}" for net, layers in summary["zones"].items())
    return [
        *lines,
        f"- As shipped: DRC copper findings {copper(shipped)}; {shipped['drc']['errors']} errors in all.",
        f"- Warnings noted (L1-T4's list, heuristic): {'; '.join(summary['warnings_noted']) or 'none'}.",
        f"- Zones: {zones or 'none'}.",
    ]


def _placement_details(summary: dict[str, Any], placement: str) -> list[str]:
    """One placement's lines under its board: the runs that did not route, the nets left, the new findings,
    the placement's facts (ours), the times."""
    runs = summary["runs"].get(placement, [])
    entry = summary["placements"][placement]
    good = _good(runs)
    lines = [note for run in runs if (note := _run_notes(placement, run))]
    named = barlines.refusal_names_parts(runs, placement)
    if named.status != barlines.NA:
        lines.append(f"- {placement}, the refusal's parts (exit check 15b): {named.cell()}.")
        lines += [f"  {line}" for line in barlines.refusal_part_lines(runs)]
    if not good:
        return lines
    run = good[0]
    left = "; ".join(
        f"{net} ({info['kind']}, {info['connections']}: {', '.join(info['pads'][:12])}"
        f"{' ...' if len(info['pads']) > 12 else ''})"
        for net, info in entry["left"]["nets"].items()
    )
    lines.append(f"- {placement}: left {left or 'none'}.")
    if note := _new_findings_note(summary.get("shipped"), placement, run):
        lines.append(note)
    if placement == "ours":
        facts = run["placement_facts"]
        lines.append(
            f"- ours, the placement: {facts['movable']} of {facts['parts']} parts moved "
            f"({facts['fixed']} fixed), legal {facts['legal']}, repeatable {facts['repeatable']}, "
            f"seeds legal {facts['seeds_legal']} of {facts['seeds']}, "
            f"HPWL {facts['hpwl_before_mm']:,.1f} to {facts['hpwl_after_mm']:,.1f} mm; "
            f"the two runs' placements {'equal' if entry['same_placement'] else 'DIFFER'}."
        )
    flags = [name for name in ("may_have_hit_time_limit", "rip_up_cut_short") if any(r[name] for r in good)]
    notes = "; ".join(run["save"].get("notes", [])) or "none"
    flagged = "; " + ", ".join(flags) if flags else ""
    return [
        *lines,
        f"- {placement}: times (s) {_times(runs)}; {run['router']}{flagged}; save notes: {notes}.",
    ]


def details(summaries: list[dict[str, Any]]) -> list[str]:
    """Under the table, per board: where it comes from, the warnings noted, the nets left, the times."""
    lines: list[str] = []
    for summary in summaries:
        lines += [f"### {summary['board']}", "", *_board_header(summary)]
        for placement in PLACEMENTS:
            lines += _placement_details(summary, placement)
        lines.append("")
    return lines


def compare_lines(
    summaries: list[dict[str, Any]], other_label: str, other: list[dict[str, Any]]
) -> list[str]:
    """The track list hashes of this run beside another label's (the image against the build tree)."""
    theirs = {
        (row["board"], row["placement"]): row.get("tracks_sha256", "")
        for row in other
        if run_kind(row) == "ok"
    }
    lines = [f"## Track lists against `{other_label}`", ""]
    for summary in summaries:
        for placement in PLACEMENTS:
            mine = {run.get("tracks_sha256", "") for run in _good(summary["runs"].get(placement, []))}
            if not mine or (summary["board"], placement) not in theirs:
                continue
            other_hash = theirs[(summary["board"], placement)]
            same = mine == {other_hash}
            lines.append(
                f"- {summary['board']} {placement}: {'EQUAL' if same else 'DIFFER'} "
                f"(this `{'`, `'.join(sorted(h[:12] for h in mine))}`, {other_label} `{other_hash[:12]}`)"
            )
    return [*lines, ""]


_TABLE_KEY = (
    "**Placement**: engineer's (the board's own, its tracks cleared) or ours (`place_parts`' "
    "defaults: seed 1, 8 seeds, 60 s, no gap). **Route**: `route_board`'s default, Loom from an empty "
    "board, 600 s. **Routed**, **Vias** and **Left, by kind** are shown, never judged: KiCad's count "
    "after the refill, by the net's kind (roles from the decoupling view, zones from the file). "
    "**Copper findings**: bartable.py's types (M7b's check 4 list; errors, and dangling and "
    "co-located at any severity), and which of them are new against the board as shipped, compared by "
    "their items (type, the items named, the layer: findingkeys.py). **Save**: what save_board would "
    "write for the KiCad of the user's file (nothing written). **HUNG**: the run passed its time "
    "limit (the route's 600 s; for ours also the search's 60 s; the as-shipped run 60 s; plus 60 s in "
    "each case) and its engine was stopped (runstop.py); the cell reads the limit the run was stopped "
    "at, and `after_s` in `runs.jsonl` is when the stop was over, so it includes the engine's wait "
    "after SIGTERM (up to 10 s) and the kill."
)

_LINES_KEY = (
    "Each line can fail. **2a** no run is hung or ends after its time budget plus 60 s (see HUNG "
    "above). **2b** both runs give the same placement digest and the same track list hash; the digest "
    "is a hash of the footprint view after the placement, which rounds to 1 µm and 0.1 degree (the "
    "engine's model digest is not on the API, B429), and the track list hash covers the rest. **2c** "
    "(kicad-cli, on the saved board): the route answer, as `route_board` writes it, has `left` equal "
    "to the `unconnected_items` count of kicad-cli's own JSON DRC report of the saved board; the "
    "connections it names, and the whole list it is built from, are in that report by net and both "
    "ends, the pads' numbers included; the answer shows no other number that reads as left: the forms "
    "checked are N left, left N, N unrouted, unrouted N, N open, open N, N not joined, not joined N, "
    "N not routed, not routed N, N remaining, remain N (also with `more` or `connections` between), "
    "and only two wordings are allowed, each in its exact form: the revision line's `unrouted N` with "
    "N the answer's left, and the in-house router's `its plan did not draw N (KiCad's count above is "
    "what is left)`. "
    "Not judged yet when the bar was not given a kicad-cli (`--kicad-cli`). **2c** (engine's own "
    "DRC): the same against the engine's full DRC of the routed board, not the saved board; it names "
    "a pad's part, not the pad (B662), so two open connections of one net between the same two parts "
    "can not be told apart there. **2d** no new copper finding of check 4's types that names a track, "
    "a via or a pour (the report does not say which: a pour-only finding such as starved_thermal "
    "counts), against the board as given (engineer's row) or as placed (ours). **2e** (ours) no new "
    "shorting_items, clearance or hole_clearance finding after the placement, against the board as "
    "given, except two kinds that are set apart and counted (L1-P1's rule, read from the engine's own "
    "item kinds and locks, `Finding.drc_items`, BACKLOG B723 and B832): a finding that names an old "
    "unlocked track, arc track or via (the route clears it) and a finding that names a pour whose fill is "
    "pending (`fill_pending`: the refill redraws it). One locked track or via among the items makes the "
    "finding count (`kicad/PlacedCopperCheck.cpp`, `FindTracks`). The cell shows both counts "
    '("set apart: N with old tracks the route clears, M with pours the refill redraws"), so a pass is '
    "not silent about them. A run saved before the kinds existed is read by the board file's IDs (old "
    "tracks only, BACKLOG B780: a KiCad 5.1 board's tracks with no ID in the file are not seen); where a "
    "run has both, a difference is said in the cell; a run with neither is not judged. A refused "
    "placement passes only if the board's placement hash is the engineer's row's (nothing moved). "
    "**2f** no row leaves more "
    "connections than its row of the first run "
    "(`d1demo/launch_first_run.json`); a row whose placement is refused now says so. If a board's "
    "as-shipped run did not open, 2d and 2e read not judged yet and the other lines are judged as "
    "usual. A finding's key is its type, its items and its layer, as `kernel::FindingSet` keys one; a "
    "track Loom drew has an ID the board as given has not, so what names it is new; two findings "
    "between the same two parts at different pads have one key (counted per key, so one more is "
    "seen). **not judged yet**: the run's file has no such facts. "
    "**n/a**: nothing was routed or placed, so there is nothing to judge. **Refused for copper** and "
    "**Refused: packed tighter** (L1-P1, L1-P2) are read from the refusal's words in the run's file "
    "(`placement_refused`) and, for a placement that was made, from the copper check's outcome "
    "(`placement_facts`); they judge nothing. **Physics checks (exit check 3)**: "
    "Analyze (power loops, return path, too thin; the whole board; no currents given) on each run's board "
    "after the route, or on the board as given when the placement is refused, and on the board as shipped "
    "once (the engineer's row shows it, B834): pass when no run gets an error or fails, the two runs "
    "(two engine processes) give the same bytes, and every report that lists findings has a source or a "
    "heuristic in "
    "its report-wide lists. That last test can not fail on today's engine: every report of a kind carries "
    "the same fixed lists, so it shows only that the lists are attached; whether each finding has its "
    "source is shown by the engine's own tests, not here (the words a finding carries itself, such as a "
    "hot loop's `why`, are not read). The cell gives what Analyze listed: return path lists only the "
    "likely fast findings, and the cell adds how many more it counted when the run kept that number."
)


def long_route_command() -> list[str]:
    """The `long_route` test of the MCP adapter (B663): `route_board` on kit-dev-coldfire, its answer against
    `show_unrouted` and KiCad's full DRC, through the tools' own code (`tools.Workbench`)."""
    return [
        "env", "PERFBOARD_LONG_ROUTE=1", sys.executable, "-m", "pytest", "-m", "long_route", "-q", "-s",
        "-p", "no:cacheprovider", str(MCP_DIR / "tests" / "test_route_answer_engine.py"),
    ]  # fmt: skip


async def run_long_route(
    folder: Path, command: list[str] | None = None, limit_s: float = LONG_ROUTE_LIMIT_S
) -> dict[str, Any]:
    """Runs the `long_route` test (B663) beside the bar, its output in `folder`/long_route.log. It ends within
    `limit_s` or its process group is stopped, as a run of the bar is. Says whether it passed, how long it
    took and whether it was stopped."""
    started = time.monotonic()
    process = StoppableProcess(command or long_route_command(), folder / "long_route.log", cwd=MCP_DIR)
    while process.is_running() and time.monotonic() - started < limit_s:
        await asyncio.sleep(0.5)
    hung = process.is_running()
    code = process.returncode()
    if hung:
        await process.stop()
    return {
        "passed": not hung and code == 0,
        "hung": hung,
        "exit_code": code,
        "after_s": round(time.monotonic() - started, 1),
        "log": "long_route.log",
    }


def _long_route_line(made: dict[str, Any]) -> str:
    step = made.get("long_route")
    if step is None:
        return (
            "- The `long_route` test (B663, `route_board`'s own code on kit-dev-coldfire): not run in this "
            "run (`--image`, or `--no-long-route`). Line 2c above is made on every routed row without it."
        )
    state = (
        "HUNG, stopped"
        if step["hung"]
        else "passed"
        if step["passed"]
        else f"FAILED (exit {step['exit_code']})"
    )
    return (
        f"- The `long_route` test (B663, `route_board`'s own code on kit-dev-coldfire): {state} after "
        f"{step['after_s']:g} s; its output is `{step['log']}`."
    )


def public_table_text(summaries: list[dict[str, Any]]) -> str:
    """table.md, the public table (publictable.py): the two tables of every board, and a key in plain
    words."""
    placed = [run for summary in summaries for run in _good(summary["runs"].get(OURS_ROW, []))]
    kinds_read = all(run.get("item_kinds_known") for run in placed)
    return publictable.public_text(
        table_lines(summaries), barlines.lines_table(summaries, PLACEMENTS), kinds_read
    )


def table_text(
    label: str,
    made: dict[str, Any],
    summaries: list[dict[str, Any]],
    compare: tuple[str, list[dict[str, Any]]] | None,
    page: Path = LIMITS_PAGE,
) -> str:
    """table-internal.md, the lead's table: the header, exit check 2's table, its lines by row (and line g,
    the limits page, judged against the public table), the counts for gate LG and the details by board. Its
    two tables hold the same rows as `public_table_text`'s, the table for the public page."""
    engine = made["image"] if made.get("image") else "the build tree's (`serve`)"
    measured = table_lines(summaries)
    by_row = barlines.lines_table(summaries, PLACEMENTS)
    page_line = barlines.check_page(public_table_text(summaries), page)
    lines = [
        f"# Launch board bar: {label}",
        "",
        f"Made {made['started_utc']} to {made.get('ended_utc', '(running)')}, {made['machine']}. "
        f"Engine: {engine}, commit `{made.get('engine_commit', '')}` (its journal header; KiCad "
        f"`{made.get('kicad_commit', '')}`); checkout `{made['checkout_head']}`. Times measured on a "
        f"**{made['machine_use']}** machine: shown, not judged. Each row made {RUNS_PER_ROW} times, each "
        f"run in a fresh engine, {made['jobs']} at a time.",
        *(
            [f"Judged again from the saved run: {left_out_line(made[LEFT_OUT])}."]
            if made.get(LEFT_OUT)
            else []
        ),
        "",
        "## Exit check 2's table",
        "",
        *measured,
        "",
        _TABLE_KEY,
        "",
        "## Exit check 2's lines, by row",
        "",
        *by_row,
        "",
        _LINES_KEY,
        "",
        f"- **2g** (the limits page's tables equal these two tables, cell for cell): {page_line.cell()}. "
        f"Judged after the run: `scripts/launch-boards.sh --page-check {label}`.",
        _long_route_line(made),
        "",
        "## Counts for gate LG",
        "",
        *gate_lines(summaries),
        "",
        "## By board",
        "",
        *details(summaries),
    ]
    if compare is not None:
        lines += compare_lines(summaries, *compare)
    return "\n".join(lines) + "\n"


def write_table(
    folder: Path,
    label: str,
    made: dict[str, Any],
    summaries: list[dict[str, Any]],
    compare: tuple[str, list[dict[str, Any]]] | None,
    page: Path = LIMITS_PAGE,
) -> Path:
    """Writes `table-internal.md` (the lead's) and `table.md` (the public one); returns the first."""
    (folder / "table.md").write_text(public_table_text(summaries))
    path = folder / "table-internal.md"
    path.write_text(table_text(label, made, summaries, compare, page))
    return path


# The key summaries_from_folder adds to a saved run's made.json: the boards it left out.
LEFT_OUT = "left_out"


def left_out_line(names: list[str]) -> str:
    """The line that names the boards a saved run holds but today's set does not."""
    return f"left out (not in today's set): {', '.join(names)}"


def summaries_from_folder(
    folder: Path, baseline: dict[str, int | None] | None
) -> tuple[dict[str, Any], list[dict[str, Any]]]:
    """A saved run's made.json and its summaries, made again from runs.jsonl and the board JSONs the run
    saved: the table of a run, no engine (the lines are judged by today's code). A board of the saved run
    that today's set no longer holds (`board_set`; one was dropped in 2026-11, BACKLOG B947) is left out,
    and named in the returned made.json's LEFT_OUT key (the lead's table says so; the public one does not)."""
    made = json.loads((folder / "made.json").read_text())
    rows = _read_runs(folder / "runs.jsonl")
    known = {board.key for board in board_set()}
    left_out = [entry["board"] for entry in made["boards"] if entry["board"] not in known]
    if left_out:
        made = {**made, LEFT_OUT: left_out}
    summaries = []
    for entry in made["boards"]:
        if entry["board"] not in known:
            continue
        saved = json.loads((folder / f"{entry['board']}.json").read_text())
        board = LaunchBoard(
            entry["board"], Path(saved["file"]), saved["origin"], saved["licence"], None, saved["reason"]
        )
        facts = FileFacts(
            saved["file_version"], saved["generator_version"], saved["zones"], [], [], [], False
        )
        summary = board_summary(board, facts, [row for row in rows if row["board"] == board.key], baseline)
        if "warnings_noted" in summary:
            summary["warnings_noted"] = saved.get("warnings_noted", [])
        summaries.append(summary)
    return made, summaries


# --- the run ---


def _git_head() -> str:
    """The checkout's commit as the engine names it: 8 characters, and "-dirty" after them when tracked files
    have changes (scripts/build-commit.sh, B825). Empty if git can't say."""
    root = repo_root()
    done = subprocess.run(
        [str(root / "scripts" / "build-commit.sh"), str(root)], capture_output=True, text=True, check=False
    )
    return done.stdout.strip() if done.returncode == 0 else ""


def _read_runs(path: Path) -> list[dict[str, Any]]:
    return (
        [json.loads(line) for line in path.read_text().splitlines() if line.strip()] if path.exists() else []
    )


def work_plan(boards: list[LaunchBoard]) -> list[tuple[str, str, int]]:
    """Every run of the bar as (board, placement, repeat): each board's as-shipped run, then RUNS_PER_ROW
    runs of each placement. The only placement of ours is the search with seed PLACE_SEED: no run takes a
    seed from the held-out list (HELD_OUT_SEEDS: One-Air-Max's 4 and 5)."""
    plan = [(board.key, "as shipped", 1) for board in boards]
    plan += [
        (board.key, placement, repeat)
        for board in boards
        for placement in PLACEMENTS
        for repeat in range(1, RUNS_PER_ROW + 1)
    ]
    return plan


def problems_of(rows: list[dict[str, Any]], summaries: list[dict[str, Any]]) -> list[str]:
    """What makes the bar's exit code 1: a run that failed or hung, two runs of a row with different track
    lists, a line a to f that misses, an internal name in the public table (L1-T8c)."""
    problems = [
        f"{row['board']} {row['placement']} run {row['repeat']} {run_kind(row)}"
        for row in rows
        if run_kind(row) in ("failed", "hung")
    ]
    for summary in summaries:
        for placement in PLACEMENTS:
            hashes = {r.get("tracks_sha256", "") for r in _good(summary["runs"].get(placement, []))}
            if len(hashes) > 1:
                problems.append(f"{summary['board']} {placement}: the runs gave different track lists")
            lines = _judged(summary.get("placements", {}).get(placement, {}))
            problems += [
                f"{summary['board']} {placement}: line {_line_label(key)} misses ({key})"
                for key, verdict in lines.items()
                if verdict["status"] == barlines.MISS
            ]
    leaks = publictable.internal_names(public_table_text(summaries))
    if leaks:
        problems.append(f"the public table holds internal names: {'; '.join(leaks[:5])}")
    return problems


def missing_baseline_rows(baseline: dict[str, int | None] | None, boards: list[LaunchBoard]) -> list[str]:
    """The rows of `boards` the first run's file (line f) has no entry for; every row if there is no file."""
    wanted = [f"{board.key}/{placement}" for board in boards for placement in PLACEMENTS]
    return wanted if baseline is None else [row for row in wanted if row not in baseline]


def _said(record: dict[str, Any]) -> str:
    """What one run's line on the console says."""
    kind = run_kind(record)
    if kind == "hung":
        return f"HUNG, the stop was over after {record['hung']['after_s']} s"
    if kind == "refused":
        return f"placement refused ({barlines.refusal(record).get('code', '')})"
    if kind == "failed":
        return f"failed ({record['failed']['code']})"
    track_list = str(record.get("tracks_sha256", ""))[:8]
    return f"left {record.get('unrouted')}, vias {record.get('vias')}, hash {track_list}"


def _prepare_boards(
    boards: list[LaunchBoard], scratch: Path, made: dict[str, Any]
) -> tuple[dict[str, Path], dict[str, FileFacts], dict[str, str], dict[str, dict[str, bool] | None]]:
    """Each board's copy to open (with the DRC's dangling checks on), its file's facts, the KiCad its save
    is for and its old tracks' locks (once per board, for line 2e); the boards' pins go into `made`."""
    opened: dict[str, Path] = {}
    facts: dict[str, FileFacts] = {}
    targets: dict[str, str] = {}
    locks: dict[str, dict[str, bool] | None] = {}
    turned_on: dict[str, list[str]] = {}
    for board in boards:
        copy, turned_on[board.key] = with_dangling_checked(as_demo_board(board), scratch / board.key)
        opened[board.key] = copy.reference
        facts[board.key] = file_facts(board.path)
        locks[board.key] = read_track_locks(board.path)
        targets[board.key] = answers.kicad_target_for(facts[board.key].version)
    made["boards_with_dangling_turned_on"] = {key: kinds for key, kinds in turned_on.items() if kinds}
    made["boards"] = [
        {"board": b.key, "file": str(b.path), "origin": b.origin, "licence": b.licence,
         "file_version": facts[b.key].version, "save_target": targets[b.key]} for b in boards
    ]  # fmt: skip
    return opened, facts, targets, locks


async def run_bar(
    label: str, boards: list[LaunchBoard], jobs: int, starter: EngineStarter, made: dict[str, Any],
    compare: tuple[str, list[dict[str, Any]]] | None, baseline: dict[str, int | None],
    long_route: bool = False, kicad_cli: Path | None = None,
) -> list[str]:  # fmt: skip
    """Every row of every board, `jobs` runs at a time; the files written as runs end; then, if asked, the
    `long_route` test (B663). `baseline`: the first run's connections left (line f). `kicad_cli`: the
    kicad-cli whose report judges line 2c on the saved board. What makes the run fail: `problems_of`."""
    folder = OUT_DIR / label
    folder.mkdir(parents=True)
    runs_path = folder / "runs.jsonl"
    runs_path.write_text("")
    rows: list[dict[str, Any]] = []
    with tempfile.TemporaryDirectory(prefix="perfboard-launch-boards-") as scratch:
        opened, facts, targets, locks = _prepare_boards(boards, Path(scratch), made)
        made["kicad_cli"] = str(kicad_cli) if kicad_cli else ""

        def summaries() -> list[dict[str, Any]]:
            return [
                board_summary(board, facts[board.key], [r for r in rows if r["board"] == board.key], baseline)
                for board in boards
            ]

        def write() -> None:
            made_now = summaries()
            for summary in made_now:
                (folder / f"{summary['board']}.json").write_text(
                    json.dumps(summary, indent=1, default=list) + "\n"
                )
            (folder / "made.json").write_text(json.dumps(made, indent=1) + "\n")
            write_table(folder, label, made, made_now, compare)

        def done(record: dict[str, Any]) -> None:
            rows.append(record)
            with runs_path.open("a") as out:
                out.write(json.dumps(record) + "\n")
            if "engine_commit" in record and not made.get("engine_commit"):
                made["engine_commit"], made["kicad_commit"] = record["engine_commit"], record["kicad_commit"]
            print(
                f"{record['board']} {record['placement']} run {record['repeat']}: {_said(record)}", flush=True
            )
            write()

        by_key = {board.key: board for board in boards}
        work: list[Callable[[], Awaitable[dict[str, Any]]]] = [
            functools.partial(
                one_run, starter, by_key[key], opened[key], placement, repeat,
                "" if placement == "as shipped" else targets[key], kicad_cli=kicad_cli, locks=locks[key],
            )
            for key, placement, repeat in work_plan(boards)
        ]  # fmt: skip
        write()
        await in_parallel(work, jobs, done)
        if long_route:
            made["long_route"] = await run_long_route(folder)
            print(f"long_route test: {made['long_route']}", flush=True)
        made["ended_utc"] = now_utc()
        write()
        final = summaries()
    problems = problems_of(rows, final)
    if long_route and not made["long_route"]["passed"]:
        problems.append("the long_route test did not pass")
    return problems


async def run_place_only(
    label: str,
    boards: list[LaunchBoard],
    jobs: int,
    starter: EngineStarter,
    gap_nm: int,
    made: dict[str, Any],
) -> None:
    """L1-P1 (Q75): our placement alone on each board at `gap_nm`, one run in a fresh engine, `jobs` at a
    time: runs.jsonl, made.json and place.md (placegap.py). No route, no DRC, no line of exit check 2."""
    folder = OUT_DIR / label
    folder.mkdir(parents=True)
    runs_path = folder / "runs.jsonl"
    runs_path.write_text("")
    rows: list[dict[str, Any]] = []
    with tempfile.TemporaryDirectory(prefix="perfboard-launch-boards-") as scratch:
        opened, _, _, _ = _prepare_boards(boards, Path(scratch), made)

        def done(record: dict[str, Any]) -> None:
            rows.append(record)
            with runs_path.open("a") as out:
                out.write(json.dumps(record) + "\n")
            outcome = record.get("copper", {}).get("outcome") or record.get("failed") or record.get("hung")
            print(f"{record['board']}: {outcome}", flush=True)

        async def one(board: LaunchBoard) -> dict[str, Any]:
            stop = RunStop()

            async def work() -> dict[str, Any]:
                async with starter(opened[board.key].parent, stop) as (engine, inside):
                    job = placement_job(pb.BranchRef())
                    job.gap_nm = gap_nm
                    return await placegap.place_only_row(engine, inside(opened[board.key]), job)

            async def limited() -> dict[str, Any]:
                limit = float(answers.DEFAULT_PLACE_S) + barlines.GRACE_S
                try:
                    return await run_limited(limit, work, stop, UNWIND_S, KILL_LIMIT_S)
                except HungError as error:
                    return {"hung": error.hung.as_record()}

            return await logged({"board": board.key, "placement": "ours, placed only", "repeat": 1}, limited)

        await in_parallel([functools.partial(one, board) for board in boards], jobs, done)
    made["ended_utc"] = now_utc()
    # No engine journal is read when only placing: the checkout's commit (with "-dirty" if changed) stands in.
    made["engine_commit"] = made.get("checkout_head", "")
    (folder / "made.json").write_text(json.dumps(made, indent=1) + "\n")
    (folder / "place.md").write_text(placegap.place_table(label, made, rows))


def page_check(label: str, page: Path) -> int:
    """Exit check 2g for a finished run: its table.md against the limits page. 0: equal; 1: the page differs;
    2: no page yet."""
    if not _LABEL.fullmatch(label):
        print(f"2g: {label!r} is not a label (letters, digits, - _ and . , not first)", file=sys.stderr)
        return 1
    table = OUT_DIR / label / "table.md"
    if not table.is_file():
        print(f"2g: no table at {table}", file=sys.stderr)
        return 1
    verdict = barlines.check_page(table.read_text(), page)
    print(f"2g: {verdict.cell()}")
    return {barlines.PASS: 0, barlines.MISS: 1}.get(verdict.status, 2)


def _parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="launch-boards", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--label", help="the folder: build/launch-boards/<label>/")
    parser.add_argument(
        "--machine",
        choices=("shared", "alone"),
        help="whether another job may run on the machine meanwhile (the table says so)",
    )
    parser.add_argument("--boards", default=None, help="comma-separated board names (default: every board)")
    parser.add_argument("--jobs", type=int, default=4, help="runs at the same time (default 4)")
    parser.add_argument(
        "--image", default=None, help="run the image's engine (a container) instead of the build's"
    )
    parser.add_argument("--tool", default="podman", choices=("podman", "docker"), help="the container tool")
    parser.add_argument(
        "--compare", default=None, metavar="LABEL", help="another run's track lists to show beside"
    )
    parser.add_argument(
        "--kicad-cli",
        default=None,
        metavar="PATH",
        help="our pinned KiCad's kicad-cli: its JSON DRC of each saved board judges line 2c "
        "(as scripts/drc-crosscheck.sh runs it; build/Release/kicad/kicad-cli)",
    )
    parser.add_argument(
        "--no-long-route",
        action="store_true",
        help="do not run the long_route test (B663) after the rows (about 3 minutes; never with --image)",
    )
    parser.add_argument(
        "--page",
        default=str(LIMITS_PAGE),
        help=f"the limits page exit check 2g compares with (default {LIMITS_PAGE.relative_to(repo_root())})",
    )
    parser.add_argument(
        "--page-check", metavar="LABEL", help="exit check 2g for a finished run: no engine, no new run"
    )
    parser.add_argument(
        "--place-only",
        action="store_true",
        help="L1-P1 (Q75): our placement alone on each board, once (no route, no DRC): place.md",
    )
    parser.add_argument(
        "--gap-mm",
        type=float,
        default=None,
        help="with --place-only: the gap between parts in mm (default: place_parts' own)",
    )
    parser.add_argument(
        "--from-folder",
        metavar="DIR",
        help="print the lead's table of a saved run, judged by today's code: no engine",
    )
    parser.add_argument(
        "--public", action="store_true", help="with --from-folder: print the public table (table.md) instead"
    )
    return parser


def _plan(
    parser: argparse.ArgumentParser, args: argparse.Namespace
) -> tuple[list[LaunchBoard], tuple[str, list[dict[str, Any]]] | None, dict[str, int | None], Path | None]:
    """What a run needs, checked before anything starts (a mistake is a plain line, never half a run): the
    boards, the run to compare with, the first run's numbers (line f: the bar refuses to start without them),
    and the kicad-cli."""
    if not args.label or not args.machine:
        parser.error("--label and --machine are required")
    if not _LABEL.fullmatch(args.label):
        parser.error("--label is letters, digits, - _ and . (not first)")
    if args.jobs < 1:
        parser.error("--jobs is at least 1")
    if (OUT_DIR / args.label).exists():
        parser.error(f"--label {args.label}: build/launch-boards/{args.label}/ exists; pick another")
    try:
        names = [name.strip() for name in args.boards.split(",")] if args.boards else None
        boards = choose(board_set(), names)
    except RefusedError as error:
        parser.error(str(error))
    # Our placement is seed 1 of place_parts' own job, not a held-out row (M7c's Q32 a); said here so a change
    # of PLACE_SEED can't route one unseen.
    if any(is_held_out_seed(board.key, PLACE_SEED) for board in boards):
        parser.error(f"seed {PLACE_SEED} is a held-out row on one of these boards")
    baseline = barlines.load_baseline()
    if missing := missing_baseline_rows(baseline, boards):
        parser.error(
            f"the first run's file {barlines.BASELINE_PATH.name} is missing or lacks rows "
            f"({', '.join(missing[:3])}{' ...' if len(missing) > 3 else ''}): line 2f would read "
            "'not judged yet'; restore the file"
        )
    compare = None
    if args.compare:
        other = OUT_DIR / args.compare / "runs.jsonl"
        if not other.exists():
            parser.error(f"--compare {args.compare}: no runs at {other}")
        compare = (args.compare, _read_runs(other))
    kicad_cli = Path(args.kicad_cli) if args.kicad_cli else None
    if kicad_cli is not None and not os.access(kicad_cli, os.X_OK):
        parser.error(
            f"--kicad-cli {kicad_cli}: not an executable (build it: scripts/drc-crosscheck.sh builds it)"
        )
    return boards, compare, dict(baseline or {}), kicad_cli


def _made(args: argparse.Namespace) -> dict[str, Any]:
    """The run's provenance (made.json's start)."""
    checkout = provenance()
    fetched = OPEN_DIR / "fetched.tsv"
    return {
        "label": args.label,
        "started_utc": now_utc(),
        "machine": checkout["machine"],
        "machine_use": args.machine,
        "checkout_head": _git_head(),
        "checkout_dirty": checkout["engine_dirty"] or checkout["demo_dirty"],
        "image": args.image or "",
        "jobs": args.jobs,
        "open_boards_list": OPEN_LIST.read_text(),
        "open_boards_fetched": fetched.read_text() if fetched.exists() else "",
    }


def main(argv: list[str] | None = None) -> int:
    parser = _parser()
    args = parser.parse_args(argv)
    if args.page_check:
        return page_check(args.page_check, Path(args.page))
    if args.public and not args.from_folder:
        parser.error("--public goes with --from-folder")
    if args.from_folder:
        saved_made, saved = summaries_from_folder(Path(args.from_folder), barlines.load_baseline())
        if saved_made.get(LEFT_OUT):
            print(left_out_line(saved_made[LEFT_OUT]), file=sys.stderr)
        if args.public:
            print(public_table_text(saved), end="")
        else:
            print(table_text(str(saved_made["label"]), saved_made, saved, None, Path(args.page)), end="")
        return 0
    if args.gap_mm is not None and not args.place_only:
        parser.error("--gap-mm goes with --place-only (the bar places at place_parts' default gap)")
    boards, compare, baseline, kicad_cli = _plan(parser, args)
    starter: EngineStarter = (
        functools.partial(image_engine, args.image, args.tool) if args.image else build_engine
    )
    made = _made(args)
    if args.place_only:
        gap_mm = answers.DEFAULT_GAP_MM if args.gap_mm is None else args.gap_mm
        made["gap_mm"] = gap_mm
        asyncio.run(run_place_only(args.label, boards, args.jobs, starter, answers.gap_to_nm(gap_mm), made))
        print((OUT_DIR / args.label / "place.md").read_text(), end="")
        return 0
    long_route = not args.image and not args.no_long_route
    run = run_bar(args.label, boards, args.jobs, starter, made, compare, baseline, long_route, kicad_cli)
    problems = asyncio.run(run)
    print((OUT_DIR / args.label / "table-internal.md").read_text(), end="")
    if problems:
        print(f"FAILED: {'; '.join(problems)}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
