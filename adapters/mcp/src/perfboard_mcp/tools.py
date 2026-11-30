"""The adapter's tools as plain async methods on one `Workbench` (D1-T16): the engine, the open board and what
was done to it. `server.py` exposes them over MCP; tests can call them directly.

One board at a time (the engine's rule): `open_board` closes the board that was open. Parts are named as the
views name them (refdes, or the unique name such as "R1@1a2b3c4d" when a refdes repeats); places are in mm,
angles in degrees, KiCad's axes (y down). A change the engine refuses raises EngineError (a tool error for the
AI), with nothing changed.
"""

from __future__ import annotations

import asyncio
import contextlib
import json
import os
import time
from collections.abc import AsyncIterator, Awaitable, Callable, Sequence
from dataclasses import dataclass, field
from pathlib import Path
from typing import Literal

from perfboard.engine.v2 import perfboard_engine_pb2 as pb
from pydantic import BaseModel, Field

from perfboard_mcp import answers, calculators, privacy, publicname, reporting, saving, schematic
from perfboard_mcp.engine import Engine, EngineError, EngineProcess, repo_root

# Reports a job's progress to the client: a value that only grows, its total, and what the job is doing.
Progress = Callable[[float, float, str], Awaitable[None]]

# Every footprint on any board: a region far larger than a board.
_EVERYWHERE = pb.Box2(min=pb.Vec2(x_nm=-(10**12), y_nm=-(10**12)), max=pb.Vec2(x_nm=10**12, y_nm=10**12))
# A view's cap far above any board's count: every item (the adapter's own reads, never an answer as it is).
_UNCAPPED = 10**6
# Progress goes to the client at most this often.
_PROGRESS_EVERY_S = 1.0
# Bytes a view keeps free for its "cut to N items" note.
_CUT_NOTE_ROOM = 160
# Closing the session at the end waits no longer than this (a stuck engine is stopped anyway).
_CLOSE_TIMEOUT_S = 5.0
# How long a fresh engine's socket may take to answer.
_READY_TIMEOUT_S = 30.0

# save_board never writes here: the KiCad submodule and other code we only read (B482).
_NEVER_WRITTEN = (repo_root() / "third_party").resolve()
# What open_board suggests next, with every tool or with the plain ones (D1-T17).
_NEXT_PLAIN = "list_parts, show_unrouted, show_decoupling, check_drc, move_parts"
_NEXT = {
    True: f"Next: {_NEXT_PLAIN}, picture, route_board, place_parts (experimental: only when the user asks).",
    False: f"Next: {_NEXT_PLAIN}.",
}

# Each part's place as the footprint view gives it: anchor (mm), rotation (degrees), on the bottom.
Placement = dict[str, tuple[tuple[float, float], float, bool]]


class Move(BaseModel):
    """One part's new place; what is left out stays as it is (taken from the view, to 1 µm)."""

    part: str = Field(description='refdes, or the unique name the views give (e.g. "R1@1a2b3c4d")')
    x_mm: float | None = Field(default=None, description="new anchor x, mm")
    y_mm: float | None = Field(default=None, description="new anchor y, mm (y grows down)")
    angle_deg: float | None = Field(default=None, description="new rotation, degrees counter-clockwise")
    turn_deg: float | None = Field(default=None, description="turn by this many degrees")
    side: Literal["top", "bottom"] | None = Field(default=None, description="flip to this side")


class NetCurrent(BaseModel):
    """One net's current for check_physics' too-thin check (M5-T19), each number with its source, as the
    calculators take them."""

    net: str = Field(description="the net's name on the board")
    current_ma: calculators.Cited = Field(
        description="mA from a datasheet or the user, never a guess; a switched or pulsed current: its RMS"
    )
    temperature_rise_c: calculators.Cited = Field(
        description="the most its tracks may rise above the board around them, °C (the user's or a rule's)"
    )


@dataclass(frozen=True)
class _Part:
    """A part as the footprint view gives it: where it is, and its ID when its refdes repeats."""

    at: tuple[float, float]
    rotation: float
    is_bottom: bool
    uuid: str  # empty when the refdes is unique

    def ref(self, name: str) -> pb.ItemRef:
        return pb.ItemRef(uuid=self.uuid) if self.uuid else pb.ItemRef(refdes=name)


@dataclass(frozen=True)
class _State:
    """What the adapter knows about the board at one revision of its history."""

    tracks_made_for: Placement  # at open, or by the last route: what `route_board`'s `auto` compares with


@dataclass
class _Open:
    """The open board, its undo history, and its state at each revision in it."""

    name: str
    session_id: str
    branch: pb.BranchRef
    # The version of the board file as the user gave it, read at open (L1-T3): save_board saves for that
    # KiCad release. None if it could not be read.
    file_version: int | None
    # What the engine read with the board at open (L1-T4): the warnings' facts, and the project and rules file
    # it loaded (B484: save_board's "whose rules" line). None from an engine older than L1-T4.
    facts: pb.OpenFacts | None = None
    # The engine's own words about its version ("engine <commit>, KiCad <commit>") and how the board's files
    # looked at open (L1-T7: bug_report says if one changed since, and packs the engine's words).
    engine_version: str = ""
    files_at_open: reporting.Signatures = field(default_factory=dict)
    history: answers.History = field(default_factory=answers.History)
    # The losses the last refusal named, and the revision they were for (B489): accept_loss accepts exactly
    # these, at that revision.
    refused_losses: tuple[int, answers.LossKey] | None = None
    states: list[_State] = field(default_factory=list)
    # The revision save_board last saved (0: the board as opened, the user's own file).
    saved_revision: int = 0

    @property
    def now(self) -> _State:
        return self.states[-1]

    @property
    def closing_words(self) -> str:
        """What the board is, for an answer that closes it."""
        revision = self.history.revisions[-1]
        return f"the board {self.name} (revision {revision})"

    @property
    def is_unsaved(self) -> bool:
        """Changes since the open or the last save_board."""
        return self.history.revisions[-1] != self.saved_revision

    def changed(self, result: pb.ApplyResult, tracks_made_for: Placement | None = None) -> None:
        """A committed change; a route passes the placement its new tracks were made for (it refills every
        zone, D1-T13, so only what the engine says is stale after it counts)."""
        self.history.changed(result.new_revision)
        # How old the pours are is the engine's (ApplyResult.pours, M5-T9), not kept here.
        self.states.append(
            _State(tracks_made_for if tracks_made_for is not None else self.now.tracks_made_for)
        )

    def undone(self, steps: int) -> None:
        """Back to the state of an earlier revision: the engine's undo puts that board back exactly, its
        fills too."""
        self.history.undone(steps)
        del self.states[-steps:]


@dataclass
class _OpenSchematic:
    """The open schematic session (M8b-T9): what it is, its branch and its revision now."""

    session_id: str
    branch: pb.BranchRef
    revision: int
    is_read_only: bool
    is_opened: bool  # a project opened from the board root, not a new one
    label: str  # "the new schematic 'beacon'", "the schematic project old/" (for an answer that closes it)
    saved_revision: int = 0  # the revision save_schematic last saved (0: as opened)
    file_version: int | None = None  # an opened project's root sheet's file version (M8b3-T6)
    # M8b3-T6: the revision and losses of the last save_schematic KiCad would have cut down, kept as
    # save_board keeps a board's
    refused_losses: tuple[int, answers.LossKey] | None = None

    @property
    def closing_words(self) -> str:
        return f"{self.label} (revision {self.revision})"

    @property
    def is_unsaved(self) -> bool:
        """Changes since the open or the last save_schematic."""
        return self.revision != self.saved_revision


# A schematic's sheet list at open: far more sheets than part 1 draws.
_SHEETS_AT_OPEN = 100


def _placement(parts: dict[str, _Part]) -> Placement:
    return {name: (part.at, part.rotation, part.is_bottom) for name, part in parts.items()}


class Workbench:
    """The engine (started on first use, unless `engine_address` names a running one) and the open board.

    With `journal_out` (D1-T17, BACKLOG B165) the open board's journal is written there at open and after
    every change: exactly what `perfboard-engine replay` reads, so the board a session made can be rebuilt
    and scored after the AI has gone, even if the session was cut off.
    """

    def __init__(
        self,
        board_root: Path,
        engine_binary: Path,
        engine_address: str | None,
        journal_out: Path | None = None,
        full_tools: bool = True,
    ) -> None:
        self.board_root = board_root.resolve()
        # Whether the placement search, the router and pictures are tools too: answers name only tools the
        # AI has (D1-T17: the head-to-head's plain arm must not be pointed at tools it lacks).
        self._full_tools = full_tools
        self._engine_binary = engine_binary
        self._engine_address = engine_address
        self._journal_out = journal_out
        self._process: EngineProcess | None = None
        self._engine: Engine | None = None
        self._open: _Open | None = None
        self._schematic: _OpenSchematic | None = None

    async def shutdown(self) -> None:
        """Closes the board or schematic (waiting at most a few seconds) and stops our own engine."""
        if self._engine is not None:
            with contextlib.suppress(TimeoutError, EngineError):
                await asyncio.wait_for(self._close_sessions(self._engine), _CLOSE_TIMEOUT_S)
            await self._engine.close()
        self.stop_engine_now()

    async def _close_sessions(self, engine: Engine) -> str:
        """The open board or schematic closed: the engine holds one session at a time (M3-Q1), so a board and
        a schematic are never open together. The line an answer gives about it ("" if none was open)."""
        closed = ""
        if self._open is not None:
            closed = self._closed_line(self._open.closing_words, self._open.is_unsaved)
            await engine.close_session(self._open.session_id)
            self._open = None
        if self._schematic is not None:
            closed = self._closed_line(self._schematic.closing_words, self._schematic.is_unsaved)
            await engine.close_session(self._schematic.session_id)
            self._schematic = None
        return closed

    @staticmethod
    def _closed_line(what: str, is_unsaved: bool) -> str:
        return f"closed {what}" + (": its changes since the last save were discarded" if is_unsaved else "")

    def _may_close(self, discard: bool, boards_too: bool) -> None:
        """Refuses to close a design with changes not saved (the schematic always; the board only when
        `boards_too`: opening a schematic) unless `discard`: nothing is lost without the AI saying so. One
        board for another was never refused (L1), and stays so."""
        if discard:
            return
        if self._schematic is not None and self._schematic.is_unsaved:
            raise EngineError(
                "UNSAVED_DESIGN",
                f"nothing opened: {self._schematic.closing_words} has changes not saved, and closing it "
                "loses them: a schematic's work can't be brought back once it is closed",
                "save it first (save_schematic), or ask the user; to close it anyway, open again with "
                "discard true",
            )
        if boards_too and self._open is not None and self._open.is_unsaved:
            raise EngineError(
                "UNSAVED_DESIGN",
                f"nothing opened: {self._open.closing_words} has changes not saved, and opening a schematic "
                "closes it (the user's own file stays as it was; this session's changes go)",
                "save it first (save_board), or ask the user; to close it anyway, open again with discard "
                "true",
            )

    def stop_engine_now(self) -> None:
        """Our own engine stopped and its folder removed, at once (also from a signal handler)."""
        if self._process is not None:
            self._process.stop()
            self._process = None

    async def _connect(self) -> Engine:
        """The engine, started now if it isn't running (again, if it stopped)."""
        if self._engine_address is not None:
            if self._engine is None:
                self._engine = Engine(self._engine_address)
            return self._engine
        if self._process is not None and self._process.is_running() and self._engine is not None:
            return self._engine
        if self._engine is not None:
            await self._engine.close()
        self._engine = None
        self._open = None
        self._schematic = None
        self.stop_engine_now()
        try:
            self._process = EngineProcess(self._engine_binary, self.board_root)
            await self._process.wait_ready()
            engine = Engine(self._process.address)
            await engine.wait_ready(_READY_TIMEOUT_S)
        except BaseException:
            self.stop_engine_now()  # never left half-started: the next open_board starts afresh
            raise
        self._engine = engine
        return engine

    def _board(self) -> tuple[Engine, _Open]:
        if self._engine is None or self._open is None:
            raise EngineError("NO_BOARD", "no board is open", "open_board first (with no name it lists them)")
        return self._engine, self._open

    async def _view(self, request: pb.QueryRequest, max_items: int, narrow: str = "") -> str:
        """A view of the board, cut to fit an answer (`_fitted_view`)."""
        engine, board = self._board()
        return await _fitted_view(engine, board.branch, request, max_items, narrow)

    async def _query(self, request: pb.QueryRequest, max_items: int) -> pb.QueryResponse:
        engine, board = self._board()
        request.branch.CopyFrom(board.branch)
        request.max_items = max(1, max_items)
        return await engine.query(request)

    async def _parts(self) -> dict[str, _Part]:
        """Every part by its view name (refdes, or the unique name when a refdes repeats)."""
        engine, board = self._board()
        request = pb.QueryRequest(branch=board.branch, region=_EVERYWHERE, max_items=_UNCAPPED)
        parts: dict[str, _Part] = {}
        for p in json.loads((await engine.query(request)).items_json)["footprints"]:
            at = (float(p["at"][0]), float(p["at"][1]))
            parts[p.get("name", p["ref"])] = _Part(
                at, float(p.get("rot", 0)), bool(p.get("bot")), p.get("id", "")
            )
        return parts

    async def _refs(self, names: Sequence[str]) -> list[pb.ItemRef]:
        """Names as the views use them: a part (refdes or unique name), a pattern of them (`RV*`, `J?`), or
        "net:", "group:", "region:"."""
        parts = await self._parts() if names else {}
        refs = []
        for name in names:
            kind, _, rest = name.partition(":")
            if rest and kind == "net":
                refs.append(pb.ItemRef(net=rest))
            elif rest and kind == "group":
                refs.append(pb.ItemRef(group=rest))
            elif rest and kind == "region":
                refs.append(pb.ItemRef(region=rest))
            elif name in parts:
                refs.append(parts[name].ref(name))
            elif answers.is_pattern(name):
                refs.extend(parts[part].ref(part) for part in answers.matching_parts(name, list(parts)))
            else:
                refs.append(pb.ItemRef(refdes=name))  # an unknown name is the engine's to report
        return refs

    async def _save_journal(self) -> None:
        """The open board's journal to `journal_out`, whole or not at all (a new file, then renamed)."""
        if self._journal_out is None:
            return
        engine, board = self._board()
        journal = await engine.journal(board.session_id)
        partial = self._journal_out.with_name(self._journal_out.name + ".partial")
        try:
            partial.write_bytes(journal + b"\n")
            os.replace(partial, self._journal_out)
        except OSError as error:
            raise EngineError(
                "JOURNAL_NOT_SAVED",
                f"the change was made and stands (revision {board.history.revisions[-1]}), but the journal "
                f"could not be written to {self._journal_out}: {error}",
                "don't repeat the change; tell the user the journal file can't be written",
            ) from error

    async def _changed(self, result: pb.ApplyResult, tracks_made_for: Placement | None = None) -> None:
        """A committed change: kept in the board's history, and its journal saved."""
        _, board = self._board()
        board.changed(result, tracks_made_for)
        await self._save_journal()

    def _changeable(self) -> tuple[Engine, _Open]:
        """The open board, for a tool that would change it; refused before the engine is asked on a board with
        parts, tracks or vias whose ID is not their own (L1-F3: the engine refuses such a change too)."""
        engine, board = self._board()
        refused = answers.shared_ids_refusal(board.facts)
        if refused is not None:
            raise EngineError(*refused)
        return engine, board

    def _committed(self, result: pb.ApplyResult) -> pb.ApplyResult:
        """The result if the engine took the change; else EngineError with its reasons."""
        if not result.committed:
            code, text = answers.refusal(result)
            raise EngineError(code, text)
        return result

    # The tools.

    async def open_board(self, board: str, discard: bool = False) -> str:
        if not board:
            return answers.boards_answer(self.board_root)
        path = answers.board_path(self.board_root, board)
        version = _file_version(path)  # before the engine opens it: the file as the user gave it
        refused = answers.too_new(board, version)
        if refused is not None:  # L1-T4: refused before anything changes; the open board stays open
            raise EngineError(*refused)
        self._may_close(discard, boards_too=False)
        engine = await self._connect()
        closed = await self._close_sessions(engine)
        info = await engine.open_session(path)
        branch = pb.BranchRef(session_id=info.session_id, branch_id=info.main_branch_id)
        facts = info.open_facts if info.HasField("open_facts") else None
        self._open = _Open(
            board,
            info.session_id,
            branch,
            version,
            facts,
            info.engine_version,
            reporting.signatures(path),
        )
        try:
            at_open = _placement(await self._parts())
        except BaseException:
            await engine.close_session(info.session_id)
            self._open = None
            raise
        self._open.states.append(_State(at_open))
        drc = await self._drc_at_open(engine, branch)
        await self._save_journal()
        opened = answers.open_summary(board, len(at_open), info, drc, _NEXT[self._full_tools])
        return answers.fit(f"{opened}\n{closed}") if closed else opened

    @staticmethod
    async def _drc_at_open(engine: Engine, branch: pb.BranchRef) -> str:
        """B609 (M5-T11): one full DRC right after the open, so the first checked move can say what it made
        new or fixed (an edit's check compares with the findings of the last full DRC). Its counts, in the
        words check_drc uses; if it fails, the board stays open with no base, as with no DRC at open, and the
        answer says so."""
        try:
            report = await engine.run_drc(branch, max_findings_per_type=1)
        except EngineError as error:
            return (
                f"the full DRC at open failed ({error.code}), so the first move can't say what it made new "
                "or fixed: run check_drc with no parts once"
            )
        return f"full DRC at open: {report.errors} errors, {report.warnings} warnings (check_drc lists them)"

    async def list_parts(
        self, parts: Sequence[str], region_mm: Sequence[float] | None, max_items: int
    ) -> str:
        """The parts in full if they fit, else in the short form (the user's answer to D1-T16b Q3); but a few
        named parts, which come with their pins' nets (Q5), stay in full, fewer of them if they don't fit."""
        request = pb.QueryRequest()
        if parts:
            request.items.items.extend(await self._refs(parts))
        else:
            request.region.CopyFrom(_box(region_mm) if region_mm is not None else _EVERYWHERE)
        response = await self._query(request, max_items)
        text = f"{response.summary}\n{response.items_json.decode()}"
        if len(text.encode()) <= answers.MAX_ANSWER_BYTES:
            return text
        view = json.loads(response.items_json)
        if any("pins" in part for part in view["footprints"]):
            return await self._view(request, max_items, "name fewer parts")
        return answers.short_parts(response.summary, view)

    async def show_net(self, net: str, max_items: int) -> str:
        return await self._view(pb.QueryRequest(net=net), max_items)

    async def show_unrouted(self, max_items: int) -> str:
        return await self._view(pb.QueryRequest(unrouted=True), max_items)

    async def show_regions(self, max_items: int) -> str:
        return await self._view(pb.QueryRequest(regions=True), max_items)

    async def show_decoupling(self, max_items: int) -> str:
        return await self._view(pb.QueryRequest(decoupling=True), max_items)

    async def move_parts(self, moves: Sequence[Move], intent: str) -> str:
        engine, board = self._changeable()
        if not moves:
            raise ValueError("give at least one move")
        named = [move.part for move in moves]
        twice = sorted({name for name in named if named.count(name) > 1})
        if twice:
            raise ValueError(
                f"{', '.join(twice)} named more than once: give one move per part (all its fields)"
            )
        now = await self._parts()
        # M5-T9: the engine's quick DRC of the change comes with it (its new, fixed and changed findings).
        transaction = pb.Transaction(
            branch=board.branch, intent=intent or "move parts", checks=pb.CheckPolicy(scoped_drc=True)
        )
        for move in moves:
            if move.part not in now:
                raise ValueError(f"no part named '{move.part}'; list_parts shows the names")
            transaction.ops.extend(_ops(move, now[move.part]))
        if not transaction.ops:
            raise ValueError("each move needs x_mm, y_mm, angle_deg, turn_deg or side")
        result = self._committed(await engine.apply(transaction))
        await self._changed(result)
        return answers.change_summary(result, f"moved {answers.names(named)}", self._full_tools)

    async def undo(self, steps: int) -> str:
        engine, board = self._board()
        target = board.history.target(steps)
        request = pb.UndoRequest(
            branch=board.branch,
            to_revision=target,
            intent=f"undo {steps} change(s)",
            checks=pb.CheckPolicy(scoped_drc=True),
        )
        result = self._committed(await engine.undo(request))
        board.undone(steps)
        await self._save_journal()
        return answers.change_summary(
            result, f"undid {steps} change(s): the board of revision {target}", self._full_tools
        )

    async def refill_zones(self) -> str:
        """M5-T10: every copper pour refilled for the parts as they are now, as a revision of its own (undo
        takes it back)."""
        engine, board = self._changeable()
        transaction = pb.Transaction(
            branch=board.branch, intent="refill every copper pour", checks=pb.CheckPolicy(refill_zones=True)
        )
        result = self._committed(await engine.apply(transaction))
        await self._changed(result)
        return answers.refill_summary(result)

    async def check_drc(self, max_findings: int, parts: Sequence[str] = ()) -> str:
        """A full DRC; with `parts` (M5-T8b) a scoped DRC of those parts only, whose answer says plainly what
        it didn't check."""
        engine, board = self._board()
        limit = max(0, max_findings)
        refs = await self._refs(parts)
        # The engine's list stays short, its counts are exact: no type can fill the answer (M5-T4).
        report = await engine.run_drc(board.branch, max_findings_per_type=max(1, limit), items=refs)
        return answers.drc_summary(report, limit, self._full_tools)

    async def check_physics(
        self,
        checks: Sequence[str],
        parts: Sequence[str],
        nets: Sequence[str],
        region_mm: Sequence[float] | None,
        currents: Sequence[NetCurrent],
        list_slow: bool,
        details: bool = False,
    ) -> str:
        """M5-T19: the engine's physics estimates (Analyze) on the board as it is now; reads only. A scope of
        parts and nets (as check_drc's parts: names or patterns) or a region; never both."""
        engine, board = self._board()
        asked = answers.physics_checks(checks, bool(currents))
        if currents and "too_thin" not in asked:
            raise ValueError(
                "currents are for too_thin only, and checks leaves it out: add too_thin to checks, or give "
                "no currents"
            )
        for given in currents:
            for name, number in (
                ("current_ma", given.current_ma),
                ("temperature_rise_c", given.temperature_rise_c),
            ):
                if calculators.missing_source(number):
                    raise EngineError(
                        "SOURCE_MISSING",
                        f"nothing checked: {given.net}'s {name} has no source (kind, title and locator); a "
                        "guessed current is never checked",
                        calculators.SOURCE_HINT,
                    )
        request = pb.AnalyzeRequest(
            branch=board.branch,
            kinds=[answers.PHYSICS_CHECKS[name] for name in asked],
            list_slow_findings=list_slow,
        )
        if region_mm is not None and (parts or nets):
            raise ValueError("give parts and nets, or region_mm, not both")
        if region_mm is not None:
            request.region.CopyFrom(_box(region_mm))
        elif parts or nets:
            request.items.items.extend(await self._refs(parts))
            request.items.items.extend(pb.ItemRef(net=net) for net in nets)
        for given in currents:
            request.currents.append(
                pb.NetCurrent(
                    net=given.net,
                    current_ma=calculators.cited(given.current_ma),
                    temperature_rise_c=calculators.cited(given.temperature_rise_c),
                )
            )
        result = await engine.analyze(request)
        return answers.physics_answer(result, asked, region_mm, details=details)

    async def place_parts(
        self,
        movable: Sequence[str],
        fixed: Sequence[str],
        seeds: int,
        time_limit_s: int,
        intent: str,
        progress: Progress,
        gap_mm: float = answers.DEFAULT_GAP_MM,
    ) -> str:
        engine, board = self._changeable()
        limit_ms = answers.seconds_to_ms(time_limit_s, answers.DEFAULT_PLACE_S)
        gap_nm = answers.gap_to_nm(gap_mm)
        job = pb.PlacementJob(
            branch=board.branch,
            movable=await self._refs(movable),
            fixed=await self._refs(fixed),
            seeds=seeds,
            time_budget_ms=limit_ms,
            intent=intent or "place parts",
            gap_nm=gap_nm,
            checks=pb.CheckPolicy(scoped_drc=True),  # M5-T9: the winner's edit checked
        )
        done = await _run_job(engine.place(job), progress, limit_ms / 1000)
        if not done.apply_result.committed:
            raise EngineError(*answers.placement_refusal(done, limit_ms / 1000, gap_nm))
        await self._changed(done.apply_result)
        old_tracks = done.apply_result.metrics.routed_length_nm > 0 and (
            _placement(await self._parts()) != board.now.tracks_made_for
        )
        return answers.placement_summary(done, limit_ms / 1000, old_tracks, gap_nm)

    async def route_board(
        self,
        existing_tracks: str,
        time_limit_s: int,
        intent: str,
        progress: Progress,
        router: str = publicname.IN_HOUSE,
    ) -> str:
        router = publicname.engine_router(router)  # B687: "in-house" and "loom" are the one router
        engine, board = self._changeable()
        moved = existing_tracks == "auto" and _placement(await self._parts()) != board.now.tracks_made_for
        tracks = answers.existing_tracks(existing_tracks, moved, router)
        limit_ms = answers.seconds_to_ms(time_limit_s, answers.DEFAULT_ROUTE_S)
        job = pb.RouteJob(
            branch=board.branch,
            time_budget_ms=limit_ms,
            clear_existing=tracks.clear,
            allow_rip_up=tracks.rip_up,
            intent=intent or "route the board",
            router=router,
        )
        done = await _run_job(engine.route(job), progress, limit_ms / 1000)
        if not done.apply_result.committed:
            code, _ = answers.refusal(done.apply_result)
            raise EngineError(code, answers.route_summary(done, tracks, None))
        await self._changed(done.apply_result, tracks_made_for=_placement(await self._parts()))
        try:
            still_open: list[answers.OpenConnection] | None = await self._still_open()
        except EngineError:  # the route stands (a new revision): its answer must say so, not an error
            still_open = None
        return answers.route_summary(done, tracks, still_open)

    async def _still_open(self) -> list[answers.OpenConnection]:
        """L1-R1: every connection KiCad's ratsnest holds now, each with its net's kind: the unrouted view
        (the list show_unrouted gives) and the net roles of the decoupling view, both asked uncapped. The
        engine test of exit check 2c compares this whole list with show_unrouted's and KiCad's DRC."""
        unrouted = await self._query(pb.QueryRequest(unrouted=True), _UNCAPPED)
        roles = await self._query(pb.QueryRequest(decoupling=True), _UNCAPPED)
        return answers.open_connections(json.loads(unrouted.items_json), json.loads(roles.items_json))

    async def picture(
        self,
        layers: Sequence[str],
        highlight_nets: Sequence[str],
        marks: Sequence[str],
        region_mm: Sequence[float] | None,
        width_px: int,
    ) -> tuple[bytes, str]:
        engine, board = self._board()
        unknown = sorted(set(marks) - {"drc", "decoupling", "fixed"})
        if unknown:
            raise ValueError(f"unknown marks {unknown}; use drc, decoupling, fixed")
        request = pb.RenderRequest(
            branch=board.branch,
            layers=[answers.layer_number(name) for name in layers],
            highlight_nets=highlight_nets,
            width_px=answers.picture_width(width_px),
            format=pb.RenderRequest.FORMAT_PNG,
            annotate_findings="drc" in marks,
            mark_decoupling="decoupling" in marks,
            mark_fixed_parts="fixed" in marks,
        )
        if region_mm is not None:
            request.region.CopyFrom(_box(region_mm))
        response = await engine.render(request)
        return response.image, answers.fit(response.summary)

    async def calculate(self, request: pb.CalculateRequest, show: calculators.Show = "all") -> str:
        """A calculator run (SK-T8): it needs no board, so it starts the engine if none runs and leaves the
        open board as it is. `show`: the whole answer that fits in 4 KB, or one part of it alone."""
        engine = await self._connect()
        return calculators.answer(await engine.calculate(request), show)

    async def metrics(self) -> str:
        engine, board = self._board()
        info = await engine.session_info(board.session_id)
        return answers.fit(f"{board.name}, revision {info.revision}: {answers.metrics_line(info.metrics)}")

    def engine_and_branch(self) -> tuple[Engine, pb.BranchRef]:
        """The open board's engine and branch, for check scripts that read what no tool gives as data
        (d1demo/opencheck.py: the full DRC's counts, the newest-format export, the parts' view)."""
        engine, board = self._board()
        return engine, board.branch

    async def save_board(self, accept_loss: bool = False) -> str:
        """The board as it is now, with this session's journal, in a new folder under
        `<board root>/perfboard-out/` (L1-T2); never over a file, and never the user's own files. The board
        and its project are saved for the KiCad release of the file the user gave (L1-T3: KiCad's own
        downgrade in the engine), so it is the one board file in the folder and opens in the user's KiCad;
        where KiCad would have to cut something, or the user's file is a nightly's, they are saved in the
        newest format instead, and the answer says why. `accept_loss` (B489): the user agreed to the losses a
        previous answer named; the copy for their KiCad is then written with them, listed in the answer."""
        engine, board = self._board()
        if self.board_root.is_relative_to(_NEVER_WRITTEN):
            raise ValueError(
                "nothing saved: the folder you gave perfboard is inside perfboard's own third_party/ "
                "(KiCad's source and demo boards), which is never written; copy the project somewhere else, "
                "or start the adapter with another --board-root"
            )
        if len(board.history.revisions) == 1:
            raise ValueError(
                f"nothing to save: no change since {board.name} was opened (or every change was undone), so "
                "the user's own file is this board; save after a change"
            )
        target = answers.kicad_target_for(board.file_version)
        if accept_loss and not target:
            raise ValueError(
                "nothing saved: accept_loss is for a copy for an older KiCad, and this board goes back in "
                "the newest format (its file is a nightly's or of an unknown version); save without it"
            )
        revision = board.history.revisions[-1]
        if accept_loss and (board.refused_losses is None or board.refused_losses[0] != revision):
            raise ValueError(
                "nothing saved: accept_loss answers a save_board answer that named the losses of this "
                "revision; save without it first, tell the user what would be lost, and ask"
            )
        exported, for_kicad = await self._export_for(board, target, accept_loss)
        if accept_loss and board.refused_losses is not None:
            accept_loss = answers.keep_accepted(exported.downgrade, board.refused_losses[1])
        if exported.downgrade.outcome == pb.KicadDowngrade.OUTCOME_REFUSED_LOSS:
            board.refused_losses = (revision, answers.loss_key(exported.downgrade.changes))
        is_for_users_kicad = bool(target) and (
            exported.downgrade.outcome == pb.KicadDowngrade.OUTCOME_WRITTEN
        )
        files = dict(exported.downgrade.files if is_for_users_kicad else exported.files)
        journal = await engine.journal(board.session_id)
        try:
            saved = saving.save(
                self.board_root,
                board.name,
                files,
                journal,
                facts=board.facts,
            )
        except saving.SaveError as error:
            raise EngineError("SAVE_FAILED", f"nothing saved: {error}", error.hint) from error
        board.saved_revision = revision
        return answers.save_summary(
            revision,
            board.name,
            saved.folder,
            saved.files,
            for_kicad or answers.for_users_kicad(board.file_version, target, exported.downgrade, accept_loss),
        )

    async def bug_report(self, include_board: bool, run: reporting.RunFacts) -> str:
        """A zip on the user's disk with what the authors need to see a problem again (L1-T7): the session's
        journal, the board as it was opened with its project and rules file (unless `include_board` is false),
        and the versions, in a new `perfboard-out/report-<n>.zip`; never over a file, never sent anywhere. The
        answer lists every file with its size and says plainly that the zip holds the user's board. A session
        with no change yet is fine: a problem at open needs the board and the versions."""
        if self._engine is None or self._open is None:
            raise EngineError(
                "NO_BOARD",
                "no board is open, so there is no session to report",
                "if the engine would not start, tell the user to paste the output of `doctor` into the "
                "issue; to report a session, open the board again and repeat the steps",
            )
        engine, board = self._engine, self._open
        if self.board_root.is_relative_to(_NEVER_WRITTEN):
            raise ValueError(
                "no report made: the folder you gave perfboard is inside perfboard's own third_party/ "
                "(KiCad's source and demo boards), which is never written; copy the project somewhere else, "
                "or start the adapter with another --board-root"
            )
        try:
            journal = await engine.journal(board.session_id)
        except EngineError as error:
            raise EngineError(
                "REPORT_FAILED",
                "no report made: the engine did not give the session's journal "
                f"({privacy.scrub(error.code)}: {privacy.scrub(error.message)})",
                "the session may have ended: tell the user, and ask them to paste the output of `doctor` "
                "and describe the steps in the issue",
            ) from error
        inputs = reporting.Inputs(
            root=self.board_root,
            board=board.name,
            journal=journal,
            include_board=include_board,
            engine_version=board.engine_version,
            file_version=board.file_version,
            facts=board.facts,
            run=run,
            opened=board.files_at_open,
        )
        try:  # the file work (a big board packs for seconds) is off the event loop
            report = await asyncio.to_thread(reporting.make, inputs)
        except reporting.ReportError as error:
            raise EngineError("REPORT_FAILED", f"no report made: {error}", error.hint) from error
        return privacy.scrub(
            answers.report_summary(
                report.zip,
                report.zip_bytes,
                report.files,
                include_board,
                report.notes,
                reporting.ISSUES_PLACE,
            )
        )

    # The schematic tools (M8b-T9): one schematic session, on the same engine as the board (one at a time).

    def _sheet_session(self) -> tuple[Engine, _OpenSchematic]:
        if self._engine is None or self._schematic is None:
            raise EngineError(
                "NO_SCHEMATIC",
                "no schematic is open",
                "open_schematic first: name= starts a new one; with no argument it lists the projects",
            )
        return self._engine, self._schematic

    async def open_schematic(self, name: str, project: str, discard: bool = False) -> str:
        """A new, empty schematic whose saved files get `name`, or the KiCad project `project` (inside the
        board root) opened read only; with neither, the projects there. Closes the open board or schematic."""
        if name and project:
            raise ValueError("give name (a new schematic) or project (open one read only), not both")
        if not name and not project:
            return schematic.projects_answer(self.board_root)
        path = schematic.project_path(self.board_root, project) if project else None
        if name:
            schematic.check_name(name, "a schematic's name")
        self._may_close(discard, boards_too=True)
        engine = await self._connect()
        closed = await self._close_sessions(engine)
        info = await engine.open_schematic(name, path)
        branch = pb.BranchRef(session_id=info.session_id, branch_id=info.main_branch_id)
        label = f"the schematic project {project}" if path is not None else f"the new schematic '{name}'"
        self._schematic = _OpenSchematic(
            info.session_id,
            branch,
            info.revision,
            info.is_read_only,
            is_opened=path is not None,
            label=label,
            saved_revision=info.revision,
            file_version=schematic.project_file_version(path),
        )
        request = pb.QueryRequest(branch=branch, sheet="/", max_items=_SHEETS_AT_OPEN)
        sheets = json.loads((await engine.query(request)).items_json).get("sheets", [])
        what = (
            f"opened {project}"
            if path is not None
            else f"new schematic '{name}' (an empty project; saved as {name}.kicad_sch and {name}.kicad_pro)"
        )
        return schematic.open_answer(info, what, sheets, closed)

    async def apply_schematic(self, ops: Sequence[schematic.SchOp], intent: str) -> str:
        """One transaction of ops by meaning, all or nothing; a refusal (the planner's, the drawing's or the
        proof's) is an EngineError with every refused op, and nothing changed."""
        engine, sheet = self._sheet_session()
        transaction = schematic.transaction(sheet.branch, ops, intent)
        result = await engine.apply_schematic(transaction)
        if not result.committed:
            raise EngineError(*schematic.refusal(result))
        sheet.revision = result.new_revision
        return schematic.apply_answer(result, transaction.intent)

    async def layout_schematic(self, sheets: Sequence[str]) -> str:
        """The named sheets ("/" the root page; none: every page) laid out again at once by the tidy rules
        (M8b2-T8): every part on them may move; one revision, which an undo takes back. A refusal is an
        EngineError, and nothing changed."""
        engine, sheet = self._sheet_session()
        result = await engine.layout_schematic(sheet.branch, sheets)
        if not result.committed:
            raise EngineError(*schematic.refusal(result))
        sheet.revision = result.new_revision
        return schematic.layout_answer(result)

    async def run_erc(self, max_findings: int) -> str:
        engine, sheet = self._sheet_session()
        return schematic.erc_answer(await engine.run_erc(sheet.branch), max_findings)

    async def schematic_sheet(self, sheet_name: str, max_items: int) -> str:
        engine, sheet = self._sheet_session()
        request = pb.QueryRequest(sheet=sheet_name or "/")
        return await _fitted_view(engine, sheet.branch, request, max_items, "ask for fewer items")

    async def render_sheet(self, sheet_name: str, image_format: str, width_px: int) -> tuple[bytes, str]:
        """A picture of one whole sheet by KiCad's plotter: PNG or SVG, and its one line."""
        engine, sheet = self._sheet_session()
        if image_format not in ("png", "svg"):
            raise ValueError("format is png or svg")
        is_svg = image_format == "svg"
        request = pb.RenderRequest(
            branch=sheet.branch,
            view=pb.RenderRequest.VIEW_SCHEMATIC,
            sheet=sheet_name or "/",
            format=pb.RenderRequest.FORMAT_SVG if is_svg else pb.RenderRequest.FORMAT_PNG,
            width_px=0 if is_svg else answers.picture_width(width_px),
        )
        response = await engine.render(request)
        return response.image, answers.fit(f"{response.summary}; {answers.size_text(len(response.image))}")

    async def undo_schematic(self, to_revision: int) -> str:
        """Back to the design of an earlier revision: a new revision (the engine replays its record)."""
        engine, sheet = self._sheet_session()
        if sheet.is_read_only:
            raise ValueError(f"nothing to undo: {schematic.READ_ONLY_WORDS}")
        if to_revision < 0 or to_revision >= sheet.revision:
            raise ValueError(
                f"to_revision must be 0 to {sheet.revision - 1} (an earlier revision; now {sheet.revision})"
                if sheet.revision
                else "nothing to undo yet: no change since the schematic was opened"
            )
        result = await engine.undo(pb.UndoRequest(branch=sheet.branch, to_revision=to_revision))
        if not result.committed:
            raise EngineError(*schematic.refusal(result))
        sheet.revision = result.new_revision
        return schematic.undo_answer(result, to_revision)

    async def save_schematic(self, folder: str, accept_loss: bool = False) -> str:
        """The schematic as it is now, as KiCad's save writes it, into a new folder the user names under
        `<board root>/perfboard-out/`: never over a file, never the user's own files. M8b3-T6: saved for the
        user's KiCad by KiCad's own downgrade, as save_board does (an opened project's release, a new
        schematic's the newest release); where KiCad would have to cut something, or the user's files are a
        nightly's, in the newest format instead, and the answer says why. `accept_loss`: the user agreed to
        the losses a previous answer named."""
        engine, sheet = self._sheet_session()
        schematic.check_name(folder, "a folder's name")
        if self.board_root.is_relative_to(_NEVER_WRITTEN):
            raise ValueError(
                "nothing saved: this folder is inside perfboard's own third_party/ (KiCad's source and demo "
                "boards), which is never written; start the adapter with another --board-root"
            )
        target = schematic.kicad_target_for(sheet.file_version, not sheet.is_opened)
        if accept_loss and not target:
            raise ValueError(
                "nothing saved: accept_loss is for a copy for an older KiCad, and this schematic goes back "
                "in the newest format (its files are a nightly's or of an unknown version); save without it"
            )
        if accept_loss and (sheet.refused_losses is None or sheet.refused_losses[0] != sheet.revision):
            raise ValueError(
                "nothing saved: accept_loss answers a save_schematic answer that named the losses of this "
                "revision; save without it first, tell the user what would be lost, and ask"
            )
        exported = await engine.export_kicad(sheet.branch, target, accept_loss)
        downgrade = exported.downgrade
        if accept_loss and sheet.refused_losses is not None:
            accept_loss = answers.keep_accepted(downgrade, sheet.refused_losses[1])
        if downgrade.outcome == pb.KicadDowngrade.OUTCOME_REFUSED_LOSS:
            sheet.refused_losses = (sheet.revision, answers.loss_key(downgrade.changes))
        is_for_target = bool(target) and downgrade.outcome == pb.KicadDowngrade.OUTCOME_WRITTEN
        files = dict(downgrade.files if is_for_target else exported.files)
        try:
            saved, written = saving.save_named(self.board_root, folder, files)
        except saving.SaveError as error:
            raise EngineError("SAVE_FAILED", f"nothing saved: {error}", error.hint) from error
        sheet.saved_revision = sheet.revision
        projects = [name for name in sorted(files) if name.endswith(".kicad_pro") and "/" not in name]
        named = projects[0].removesuffix(".kicad_pro") + ".kicad_sch" if projects else ""
        sheets = [name for name in sorted(files) if name.endswith(".kicad_sch") and "/" not in name]
        root = named if named in files else (sheets[0] if sheets else "")
        return schematic.save_answer(
            f"{self.board_root.name}/{saved}",
            written,
            exported.warnings,
            sheet.is_opened,
            schematic.for_users_kicad(
                sheet.file_version, not sheet.is_opened, target, downgrade, accept_loss
            ),
            schematic.kicad_that_opens(schematic.sheet_file_version(files[root]) if root else None),
        )

    @property
    def read_alike_nets(self) -> frozenset[str]:
        """B848: the open board's nets whose name reads like another net's once unescaped, in KiCad's form
        (OpenFacts.read_alike_nets): answers keep them so, the one form that tells them apart. None with no
        board open, or from an engine older than B848."""
        board = self._open
        if board is None or board.facts is None:
            return frozenset()
        return frozenset(board.facts.read_alike_nets)

    @property
    def uses_named_engine(self) -> bool:
        """The adapter was given a running engine (`--engine`), not its own."""
        return self._engine_address is not None

    async def _export_for(
        self, board: _Open, target: str, accept_loss: bool
    ) -> tuple[pb.ExportResponse, str]:
        """The engine's export for `target`, and the line about the user's KiCad when it isn't the usual one:
        a board too big to send in both formats at once goes in the newest format alone (B488); a board too
        big even for that is a plain refusal."""
        engine, _ = self._board()
        too_big = (
            "nothing saved: the board's files are too big for one answer from the engine",
            "the board in this session is unchanged; tell the user boards this big can't be saved yet",
        )
        try:
            return await engine.export_kicad(board.branch, target, accept_loss), ""
        except EngineError as error:
            if error.code != "EXPORT_TOO_BIG":
                raise
            if not target:
                raise EngineError("SAVE_FAILED", f"{too_big[0]} ({error.message})", too_big[1]) from error
            first = error
        try:
            newest = await engine.export_kicad(board.branch)
        except EngineError as error:
            if error.code != "EXPORT_TOO_BIG":
                raise
            raise EngineError("SAVE_FAILED", f"{too_big[0]} ({error.message})", too_big[1]) from error
        return newest, answers.too_big_for_both(target, first.message)


async def _fitted_view(
    engine: Engine, branch: pb.BranchRef, request: pb.QueryRequest, max_items: int, narrow: str = ""
) -> str:
    """A view, asked for fewer items until it fits in an answer, saying so (and how to narrow the question, if
    `narrow` says) when it was cut."""
    request.branch.CopyFrom(branch)
    asked = request.max_items = max(1, max_items)
    while True:
        response = await engine.query(request)
        text = f"{response.summary}\n{response.items_json.decode()}"
        if len(text.encode()) <= answers.MAX_ANSWER_BYTES - _CUT_NOTE_ROOM or request.max_items == 1:
            if request.max_items < asked:  # it didn't fit with more: items were left out
                text += f"\nnote: cut to {request.max_items} items to stay under 4 KB" + (
                    f": {narrow}" if narrow else ""
                )
            return answers.fit(text)
        request.max_items = max(1, request.max_items // 2)


def _file_version(board: Path) -> int | None:
    """The `(version N)` of a board file on disk, from its first bytes; None if it can't be read."""
    try:
        with board.open("rb") as stream:
            return answers.board_file_version(stream.read(500))
    except OSError:
        return None


def _ops(move: Move, part: _Part) -> list[pb.Op]:
    """A move as engine ops: one PlaceAt with the whole pose (what the move leaves out, as the part is now),
    then a turn if asked."""
    ops = []
    item = part.ref(move.part)
    if any(v is not None for v in (move.x_mm, move.y_mm, move.angle_deg, move.side)):
        x = part.at[0] if move.x_mm is None else move.x_mm
        y = part.at[1] if move.y_mm is None else move.y_mm
        angle = part.rotation if move.angle_deg is None else move.angle_deg
        bottom = part.is_bottom if move.side is None else move.side == "bottom"
        place = pb.PlaceAt(
            item=item,
            position=pb.Vec2(x_nm=answers.to_nm(x), y_nm=answers.to_nm(y)),
            rotation_ddeg=round(angle * 10),
            side=pb.SIDE_BOTTOM if bottom else pb.SIDE_TOP,
        )
        ops.append(pb.Op(op_id=move.part, place_at=place))
    if move.turn_deg is not None:
        turn = pb.Rotate(item=item, rotation_ddeg=round(move.turn_deg * 10))
        ops.append(pb.Op(op_id=f"{move.part} turn", rotate=turn))
    return ops


def _box(region_mm: Sequence[float]) -> pb.Box2:
    if len(region_mm) != 4:
        raise ValueError("region_mm is [x1, y1, x2, y2] in mm")
    x1, y1, x2, y2 = region_mm
    return pb.Box2(
        min=pb.Vec2(x_nm=answers.to_nm(min(x1, x2)), y_nm=answers.to_nm(min(y1, y2))),
        max=pb.Vec2(x_nm=answers.to_nm(max(x1, x2)), y_nm=answers.to_nm(max(y1, y2))),
    )


async def _run_job(events: AsyncIterator[pb.JobEvent], progress: Progress, limit_s: float) -> pb.JobDone:
    """A job's events until its `done`; an error event raises. Progress goes on at most once a second and only
    when it grows (MCP's rule): the job's share done when it gives one, else the seconds out of its limit."""
    start = last_sent_at = time.monotonic()
    last_value = -1.0
    async for event in events:
        if event.HasField("done"):
            return event.done
        if event.HasField("error"):
            raise EngineError(event.error.code, event.error.message, event.error.hint)
        if not event.HasField("progress") or time.monotonic() - last_sent_at < _PROGRESS_EVERY_S:
            continue
        fraction = event.progress.fraction
        value, total = (fraction * 100, 100.0) if fraction > 0 else (time.monotonic() - start, limit_s)
        if value > last_value:
            last_value, last_sent_at = value, time.monotonic()
            await progress(value, total, event.progress.stage)
    raise EngineError("JOB_ENDED", "the job ended without a result", "try again")
