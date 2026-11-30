"""`perfboard doctor` (L1-T6): one command that says whether perfboard works on this machine.

    run.sh doctor [--board-root <folder>] [--engine-binary <file>] [--demo <board>] [--container]
    <image> doctor                                    (the container's entry point; see packaging/README.md)

Each check is one plain line: "ok", or what is wrong and what to do. The exit code is 0 only when every
check is ok. A check that cannot run because an earlier one failed says "skipped" and why. It needs no
network and needs no Claude; nothing leaves the machine.

The checks, in order: the engine starts; the demo board opens; the versions; the demo board routes; the board
files perfboard writes; the project folder is readable; `perfboard-out/` in it is writable; the engine stops.
The versions check also looks for the schematic part (`schematicpart.py`): an `[info]` line after the checks
says whether it is here; a schematic part that is there but does not start fails the versions check.

What it writes, and removes before it ends: a copy of the small demo board in a temp folder, and, to test
the project folder, `perfboard-out/` (only if it is not there yet) with one folder and one small file
inside, as a real `save_board` would make them. Nothing else. It removes only what this run made: a normal
end and Ctrl-C leave nothing behind; a kill (SIGKILL, a power cut) can leave the probe folder
`perfboard-out/.doctor-<hex>/` with its file `probe`, and the next run removes such a leftover when its
content is doctor's own. It never opens or changes a board of the user's, and it makes its files the way
`saving.py` does (a new folder, create only).
"""

from __future__ import annotations

import argparse
import asyncio
import contextlib
import errno
import os
import re
import secrets
import shutil
import sys
import tempfile
import time
from collections.abc import AsyncIterator, Awaitable, Callable, Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import Literal, Protocol

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import __version__, answers, privacy, publicname, schematicpart
from perfboard_mcp.engine import (
    Engine,
    EngineError,
    EngineProcess,
    chosen_engine_binary,
    repo_root,
)

# The small demo board (KiCad's ecc83 demo: 2 layers, 15 parts, routed by Loom in a few seconds). The image
# carries it at the same place under /opt/perfboard (packaging/make-image.sh), so one default fits both.
DEMO_BOARD = Path("third_party") / "kicad" / "demos" / "ecc83" / "ecc83-pp.kicad_pcb"
# The route's own time limit, and the wait on top of it for the engine to answer.
ROUTE_LIMIT_S = 60
ROUTE_GRACE_S = 30
# Counting the project's boards stops at this many files or this many seconds (a home folder holds thousands).
BOARD_COUNT_LIMIT = 1000
BOARD_COUNT_SECONDS = 5.0
# What doctor's probe file holds: a leftover is removed only if it holds exactly this.
_PROBE_TEXT = b"perfboard doctor\n"
_PROBE_FOLDER = re.compile(r"\.doctor-[0-9a-f]{8}")
# A fresh engine's socket may take this long to answer.
_READY_TIMEOUT_S = 30.0
# Closing the demo's session at the end waits no longer than this.
_CLOSE_TIMEOUT_S = 5.0
# How much of the engine's last words a failed start shows.
_LAST_WORDS_CHARS = 240
_REPORT = "tell the perfboard authors, and paste this output"
# What a fact the build did not have reads as (the engine's `--version` says the same).
_UNKNOWN = "unknown"
_STATUS_MARK = {"ok": "[ok]  ", "FAIL": "[FAIL]", "skipped": "[skip]"}
# Failures only a writable folder would mend (the same set saving.py uses).
_NOT_WRITABLE = (errno.EACCES, errno.EROFS, errno.EPERM)


class EngineApi(Protocol):
    """The calls doctor makes on an engine: `engine.Engine` has them; a test gives a fake."""

    async def open_session(self, board: Path) -> pb.SessionInfo: ...

    async def close_session(self, session_id: str) -> None: ...

    def route(self, job: pb.RouteJob) -> AsyncIterator[pb.JobEvent]: ...

    async def export_kicad(
        self, branch: pb.BranchRef, kicad_target: str = "", accept_loss: bool = False
    ) -> pb.ExportResponse: ...

    async def close(self) -> None: ...


class Running(Protocol):
    """An engine that was started: its calls, how to stop it, and whether it has stopped."""

    @property
    def engine(self) -> EngineApi: ...

    def stop(self) -> None: ...

    def has_stopped(self) -> bool: ...


Starter = Callable[[Path, Path], Awaitable[Running]]


class _StartedEngine:
    """The engine the adapter starts for itself (`engine.EngineProcess`) and its client."""

    def __init__(self, process: EngineProcess, engine: Engine) -> None:
        self._process = process
        self._engine = engine

    @property
    def engine(self) -> EngineApi:
        return self._engine

    def stop(self) -> None:
        self._process.stop()

    def has_stopped(self) -> bool:
        return not self._process.is_running()


async def start_engine(binary: Path, board_root: Path) -> Running:
    """`perfboard-engine serve` on a private socket, answering; an EngineError if it can't be."""
    process = EngineProcess(binary, board_root)
    engine: Engine | None = None
    try:
        await process.wait_ready()
        engine = Engine(process.address)
        await engine.wait_ready(_READY_TIMEOUT_S)
    except BaseException:
        if engine is not None:
            await engine.close()
        process.stop()
        raise
    return _StartedEngine(process, engine)


@dataclass(frozen=True)
class Config:
    """What doctor was asked to look at. The `_text` fields are what is printed for a path: as the user typed
    it, never a longer path of this machine."""

    root: Path  # the project folder
    root_text: str
    binary: Path  # the engine
    binary_text: str
    demo: Path  # the demo board
    in_container: bool  # say the fixes in the container's words


@dataclass(frozen=True)
class Check:
    """One line of the report."""

    name: str
    status: Literal["ok", "FAIL", "skipped"]
    text: str
    fix: str = ""
    seconds: float | None = None

    @property
    def is_ok(self) -> bool:
        return self.status == "ok"

    def line(self) -> str:
        """`[ok]   name: what was found (1.9 s)`; a failure ends with `Fix: what to do`."""
        took = f" ({self.seconds:.1f} s)" if self.seconds is not None and self.is_ok else ""
        fix = f" Fix: {self.fix}" if self.fix else ""
        return f"{_STATUS_MARK[self.status]} {self.name}: {self.text}{took}{fix}"


class _ProblemError(Exception):
    """A check that failed: what is wrong, and what to do about it."""

    def __init__(self, text: str, fix: str) -> None:
        super().__init__(text)
        self.text = text
        self.fix = fix


def inside_third_party(root: Path) -> bool:
    """Whether `root` is inside perfboard's own third_party/ folder (KiCad's source and demos), which
    perfboard never writes (`demo` uses it too)."""
    return root.resolve().is_relative_to((repo_root() / "third_party").resolve())


def _owner(path: Path) -> int:
    """The user id that owns `path` (its own, not a link's target)."""
    return path.lstat().st_uid


class Doctor:
    """The checks, in order, on one engine and one temp folder; one whose earlier check failed is skipped."""

    def __init__(self, config: Config, start: Starter = start_engine) -> None:
        self._config = config
        self._start = start
        self._work = Path()
        self._running: Running | None = None
        self._session: pb.SessionInfo | None = None
        self._branch: pb.BranchRef | None = None
        self._schematic: schematicpart.SchematicPart | None = None

    @property
    def schematic_part(self) -> schematicpart.SchematicPart | None:
        """What the versions check found of the schematic part; None if that check did not get so far."""
        return self._schematic

    async def run(self) -> list[Check]:
        self._work = Path(tempfile.mkdtemp(prefix="perfboard-doctor-"))
        try:
            return await self._checks()
        finally:
            if self._running is not None:  # an interrupt: the engine must not outlive us
                self._running.stop()
            shutil.rmtree(self._work, ignore_errors=True)

    async def _checks(self) -> list[Check]:
        starts = await self._step("engine starts", None, self._engine_starts)
        opens = await self._step("demo board opens", starts, self._demo_opens)
        versions = await self._step("versions", opens, self._versions)
        routes = await self._step("demo board routes", opens, self._route)
        writes = await self._step("board files it writes", routes, self._files_written)
        readable = await self._step("project folder", None, self._folder_readable)
        writable = await self._step("perfboard-out/", readable, self._out_writable)
        stops = await self._step("engine stops", starts, self._engine_stops)
        return [starts, opens, versions, routes, writes, readable, writable, stops]

    async def _step(self, name: str, needs: Check | None, action: Callable[[], Awaitable[str]]) -> Check:
        """Run `action` (it returns what it found, or raises _ProblemError) unless its check failed."""
        if needs is not None and not needs.is_ok:
            what = "was skipped" if needs.status == "skipped" else "failed"
            reason = f"the check '{needs.name}' {what}"
            return Check(name, "skipped", f"skipped, because {reason}.")
        began = time.monotonic()
        try:
            found = await action()
        except _ProblemError as problem:
            return Check(name, "FAIL", problem.text, problem.fix, time.monotonic() - began)
        return Check(name, "ok", found, seconds=time.monotonic() - began)

    def _engine(self) -> EngineApi:
        assert self._running is not None  # only a check that needs 'engine starts' calls this
        return self._running.engine

    def _plain(self, text: str) -> str:
        """`text` without this machine's temp folder, home folders, host name and user name, cut short: a line
        to paste anywhere (an engine's log can name the build machine's folders and user: B495)."""
        text = privacy.scrub(publicname.public_words(text).replace(str(self._work), "<temp>"))
        return text if len(text) <= _LAST_WORDS_CHARS else text[:_LAST_WORDS_CHARS] + "..."

    # 1. The engine starts.

    async def _engine_starts(self) -> str:
        config = self._config
        try:
            self._running = await self._start(config.binary, self._work)
        except EngineError as error:
            raise self._start_problem(error) from error
        except OSError as error:
            raise _ProblemError(
                f"the engine program could not be run ({error.strerror or error}).",
                _REPORT,
            ) from error
        return "perfboard-engine started and answered on its private socket"

    def _start_problem(self, error: EngineError) -> _ProblemError:
        config = self._config
        if error.code == "ENGINE_MISSING":
            fix = (
                "the image is damaged: pull it again."
                if config.in_container
                else "build it with scripts/build.sh in the repo, or name one with --engine-binary."
            )
            return _ProblemError(f"there is no engine program ({config.binary_text}).", fix)
        words = f" Its last words: {self._plain(error.hint)}" if error.hint else ""
        return _ProblemError(f"the engine did not start ({error.message}).{words}", _REPORT + ".")

    # 2. The demo board opens.

    async def _demo_opens(self) -> str:
        demo = self._config.demo
        if not demo.is_file():
            raise _ProblemError(
                f"the demo board {demo.name} is missing from this install.",
                "pull the image again."
                if self._config.in_container
                else "fetch KiCad's demos: scripts/bootstrap.sh.",
            )
        copy = self._work / demo.name
        try:
            shutil.copyfile(demo, copy)
            project = demo.with_suffix(".kicad_pro")
            if project.is_file():
                shutil.copyfile(project, copy.with_suffix(".kicad_pro"))
        except OSError as error:
            raise _ProblemError(
                f"the demo board could not be copied to the temp folder ({error.strerror or error}).",
                "make room in the temp folder (/tmp), and make sure it can be written.",
            ) from error
        try:
            info = await self._engine().open_session(copy)
        except EngineError as error:
            raise _ProblemError(
                f"the engine could not open the demo board ({error.code}: {self._plain(error.message)}).",
                _REPORT + ".",
            ) from error
        self._session = info
        self._branch = pb.BranchRef(session_id=info.session_id, branch_id=info.main_branch_id)
        return f"{demo.name}, {info.copper_layer_count} copper layers"

    # 3. The versions.

    def _facts(self) -> pb.EngineFacts:
        """The engine's own facts (B667, L1-T10: its version, its KiCad, the board files it reads and writes);
        an engine older than the adapter has none."""
        assert self._session is not None
        if not self._session.HasField("engine_facts"):
            raise _ProblemError(
                "the engine did not say which version it is and which board files it reads and writes "
                "(it is older than this adapter).",
                "pull the image again."
                if self._config.in_container
                else "build the engine again: scripts/build.sh in the repo.",
            )
        return self._session.engine_facts

    async def _versions(self) -> str:
        """The engine's facts, which must agree with the adapter's own table: the open's refusal of a newer
        file and save_board's choice of KiCad read that table before any session exists (B824)."""
        facts = self._facts()
        engine_releases = sorted(
            (release.board_file_version, release.id) for release in facts.export_releases
        )
        if facts.newest_board_file_version != answers.NEWEST_FILE_VERSION or engine_releases != list(
            answers.KICAD_RELEASES
        ):
            raise _ProblemError(
                f"the engine and this adapter disagree on board files: the engine reads up to version "
                f"{facts.newest_board_file_version} and writes for {_releases_text(engine_releases)}; the "
                f"adapter expects up to version {answers.NEWEST_FILE_VERSION} and "
                f"{_releases_text(list(answers.KICAD_RELEASES))}, so opening and saving would judge files by "
                "the wrong versions.",
                "pull the image again."
                if self._config.in_container
                else "build the engine and set up the adapter from the same commit: scripts/build.sh and "
                "scripts/mcp-setup.sh in the repo.",
            )
        found = (
            f"perfboard {facts.version or _UNKNOWN} (engine {facts.engine_commit or _UNKNOWN}), built on "
            f"{facts.kicad_version} (commit {facts.kicad_commit or _UNKNOWN}); it reads board files up to "
            f"version {facts.newest_board_file_version} (newer ones are refused with both versions)"
        )
        if facts.version != __version__:
            found += f"; note: the engine is version {facts.version or _UNKNOWN}, this adapter {__version__}"
        self._find_schematic_part()
        return found

    def _find_schematic_part(self) -> None:
        """Whether the schematic part is here. Not there is fine (it is optional); there but broken is a
        failure: the schematic tools would fail when turned on."""
        config = self._config
        part = schematicpart.find(config.binary)
        if part.state == "broken":
            raise _ProblemError(
                schematicpart.words(part, config.in_container) + ".", schematicpart.fix(config.in_container)
            )
        self._schematic = part

    # 4. The demo board routes.

    async def _route(self) -> str:
        assert self._branch is not None
        job = pb.RouteJob(
            branch=self._branch,
            time_budget_ms=ROUTE_LIMIT_S * 1000,
            clear_existing=True,
            allow_rip_up=False,
            intent="doctor: route the demo board",
            router="loom",
        )
        try:
            async with asyncio.timeout(ROUTE_LIMIT_S + ROUTE_GRACE_S):
                done = await _done(self._engine().route(job))
        except EngineError as error:
            raise _ProblemError(
                f"the router stopped with an error ({error.code}: {self._plain(error.message)}).",
                _REPORT + ".",
            ) from error
        except TimeoutError as error:
            raise _ProblemError(
                f"the route did not end in {ROUTE_LIMIT_S + ROUTE_GRACE_S} s.",
                "the machine may be too busy or too slow; run doctor again when it is quiet.",
            ) from error
        if not done.apply_result.committed:
            code, _ = answers.refusal(done.apply_result)
            raise _ProblemError(f"the route was refused ({code}).", _REPORT + ".")
        if not done.HasField("route_report") or done.route_report.connections <= 0:
            raise _ProblemError("the router gave no count of the demo's connections.", _REPORT + ".")
        report = done.route_report
        if report.unrouted_after > 0:  # the demo is known to join completely
            raise _ProblemError(
                f"the router left {report.unrouted_after} of {report.connections} connections of the demo.",
                _REPORT + ".",
            )
        return (
            f"{publicname.PUBLIC_NAME} joined all {report.connections} connections of the demo, "
            f"with {report.via_count} vias"
        )

    # 5. The board files it writes.

    async def _files_written(self) -> str:
        """The export the way save_board asks for it: the newest format, and a copy for each older KiCad
        release the engine says it writes for (its facts, B667), oldest first. Each file must hold the version
        the engine said. The engine makes them in a scratch folder of its own and removes it; nothing is saved
        in the user's folder."""
        assert self._branch is not None
        facts = self._facts()
        engine = self._engine()
        try:
            newest = answers.board_file_version(_board_file(await engine.export_kicad(self._branch)))
        except EngineError as error:
            raise self._export_problem("the newest format", error) from error
        if newest is None:
            raise _ProblemError(
                "the engine's export of the board has no readable file version.", _REPORT + "."
            )
        if newest != facts.newest_board_file_version:
            raise _ProblemError(
                f"the engine wrote board file version {newest}, not the {facts.newest_board_file_version} "
                "it said.",
                _REPORT + ".",
            )
        parts = [f"{newest} (the newest, {facts.kicad_version})"]
        problems: list[str] = []
        for release in sorted(facts.export_releases, key=lambda release: release.board_file_version):
            try:
                exported = await engine.export_kicad(self._branch, release.id)
            except EngineError as error:
                problems.append(f"{release.name}: {error.code}")
                continue
            written = exported.downgrade
            if written.outcome != pb.KicadDowngrade.OUTCOME_WRITTEN:
                problems.append(f"{release.name}: {self._plain(written.reason) or 'not written'}")
                continue
            version = answers.board_file_version(_downgraded_board(written))
            if version is None or version > release.board_file_version:
                newest_read = release.board_file_version
                problems.append(f"{release.name}: the file's version is {version}, newer than {newest_read}")
                continue
            parts.append(f"{version} (for {release.name})")
        if problems:
            raise _ProblemError(
                "save_board could not make a copy for every KiCad it should: " + "; ".join(problems) + ".",
                _REPORT + ".",
            )
        return "it writes board files of version " + ", ".join(parts) + "; nothing saved in your folder"

    def _export_problem(self, what: str, error: EngineError) -> _ProblemError:
        return _ProblemError(
            f"the engine could not export the board in {what} ({error.code}: {self._plain(error.message)}).",
            _REPORT + ".",
        )

    # 6 and 7. The project folder.

    async def _folder_readable(self) -> str:
        config = self._config
        root = config.root
        fix = (
            'mount your project folder: -v "$PWD":/boards (see packaging/README.md).'
            if config.in_container
            else "give --board-root a folder that holds your .kicad_pcb file."
        )
        if not root.is_dir():
            kind = "is not a folder" if root.exists() else "is not there"
            raise _ProblemError(f"no project folder: {config.root_text} {kind}.", fix)
        try:
            with os.scandir(root):
                pass
        except OSError as error:
            raise _ProblemError(
                f"the project folder {config.root_text} can't be read ({error.strerror or error}).",
                "let this user read the folder (and its sub-folders).",
            ) from error
        boards = count_boards(root)
        stopped = (
            f" (it stopped counting at {BOARD_COUNT_LIMIT:,} files or {BOARD_COUNT_SECONDS:g} s)"
            if not boards.is_complete
            else ""
        )
        if boards.found == 0:
            raise _ProblemError(
                f"the project folder {config.root_text} holds no .kicad_pcb file{stopped}.",
                "mount the folder that holds your board." if config.in_container else fix,
            )
        more = "at least " if not boards.is_complete else ""
        count = f"{more}{boards.found:,} board file{'s' if boards.found != 1 else ''}"
        unread = "; some sub-folders could not be read" if boards.has_unreadable else ""
        return f"{config.root_text} is readable and holds {count}{stopped}{unread}"

    async def _out_writable(self) -> str:
        """The test of a real save's first steps: `perfboard-out/` (made if it is not there), a new folder in
        it, one file in that, and then all of it removed again that this run made, and nothing else."""
        config = self._config
        root = config.root
        if inside_third_party(root):
            raise _ProblemError(
                f"{config.root_text} is inside perfboard's own third_party/ folder, which it never writes.",
                "copy your project somewhere else and give that folder.",
            )
        out = root / answers.SAVED_FOLDER
        self._check_out_kind(out, root)
        notes: list[str] = []
        if _remove_old_probes(out):
            notes.append("it removed a leftover probe folder of an earlier doctor run that was cut off")
        probe = out / f".doctor-{secrets.token_hex(4)}"
        made = _Made()
        problem: _ProblemError | None = None
        try:
            problem = self._make_probe(out, probe, made, notes)
        finally:  # Ctrl-C too: what this run made goes, and nothing it did not make
            left = _remove_made(out, probe, made, notes)
        if left:
            names = ", ".join(left)
            text = f"it could not remove {names} again."
            if problem is not None:
                text = f"{problem.text} Also {text}"
            raise _ProblemError(text, f"remove {'it' if len(left) == 1 else 'them'} by hand.")
        if problem is not None:
            raise problem
        folder = f"{answers.SAVED_FOLDER}/ in {config.root_text}"
        return f"{folder} can be written; what doctor wrote there is removed" + "".join(
            f"; {n}" for n in notes
        )

    @staticmethod
    def _check_out_kind(out: Path, root: Path) -> None:
        """`perfboard-out` must be a real folder, or a link to one inside the project folder (what `saving.py`
        accepts); a broken link, a link out of the folder or a plain file is refused, with its fix."""
        name = answers.SAVED_FOLDER
        if out.is_symlink():
            if not out.exists():
                raise _ProblemError(
                    f"{name} in the project folder is a link to nothing (a broken link).",
                    f"remove that link, or make {name}/ a real folder.",
                )
            if not out.resolve().is_relative_to(root.resolve()):
                raise _ProblemError(
                    f"{name}/ in the project folder leads outside it (a link): nothing is written there.",
                    f"remove that link, or make {name}/ a real folder.",
                )
        elif out.exists() and not out.is_dir():
            raise _ProblemError(
                f"{name} in the project folder is a file, not a folder.",
                f"rename that file, so that {name}/ can be a folder.",
            )

    def _make_probe(self, out: Path, probe: Path, made: _Made, notes: list[str]) -> _ProblemError | None:
        """`perfboard-out/` (if it is not there), the probe folder and its file; `made` records what this run
        made. A problem comes back, not raised, so that the cleanup that follows always runs."""
        config = self._config
        try:
            try:
                out.mkdir()  # no exist_ok: only a mkdir that worked means this run made it
                made.out = True
            except FileExistsError:
                pass  # already there (maybe a save made it a moment ago): not doctor's
            probe.mkdir()
            made.probe = True
            marker = probe / "probe"
            with marker.open("xb") as stream:
                made.marker = True
                stream.write(_PROBE_TEXT)
            file_owner, folder_owner = _owner(marker), _owner(config.root)
        except OSError as error:
            return self._write_problem(error)
        if file_owner == folder_owner:
            return None
        if (
            file_owner == 0 or config.in_container
        ):  # B485: files a save makes would be root's (or not the user's)
            return _ProblemError(
                "a file made here would belong to another user than the folder's, so saved boards could "
                "not be removed without more rights.",
                'start the container as the folder\'s owner: --user "$(id -u):$(id -g)".'
                if config.in_container
                else "run perfboard as the user who owns the folder, not as root.",
            )
        notes.append(
            "a file made here belongs to another user than the folder's owner (the folder is shared), "
            "so a save's files will too"
        )
        return None

    def _write_problem(self, error: OSError) -> _ProblemError:
        config = self._config
        why = error.strerror or str(error)
        if error.errno in _NOT_WRITABLE:
            fix = (
                "mount the folder without :ro, as a folder your user may write."
                if config.in_container
                else "make the folder writable for this user, or give --board-root another folder."
            )
            return _ProblemError(
                f"{answers.SAVED_FOLDER}/ in {config.root_text} can't be written ({why}): "
                "the folder is read-only or not yours, so save_board would fail.",
                fix,
            )
        if error.errno in (errno.ENOSPC, errno.EDQUOT):
            return _ProblemError(
                f"{answers.SAVED_FOLDER}/ in {config.root_text} can't be written ({why}).",
                "free some disk space, then run doctor again.",
            )
        return _ProblemError(
            f"{answers.SAVED_FOLDER}/ in {config.root_text} can't be written ({why}).", _REPORT + "."
        )

    # 8. The engine stops.

    async def _engine_stops(self) -> str:
        assert self._running is not None
        engine = self._running.engine
        if self._session is not None:
            with contextlib.suppress(TimeoutError, EngineError):
                await asyncio.wait_for(engine.close_session(self._session.session_id), _CLOSE_TIMEOUT_S)
        await engine.close()
        self._running.stop()
        if not self._running.has_stopped():
            raise _ProblemError(
                "the engine is still running after it was told to stop.", "stop perfboard-engine by hand."
            )
        self._running = None
        return "the engine stopped, and its private folder is removed"


@dataclass
class _Made:
    """What this run made in the project folder, so that only that is removed."""

    out: bool = False  # perfboard-out/
    probe: bool = False  # the probe folder in it
    marker: bool = False  # the probe file in that


def _remove_made(out: Path, probe: Path, made: _Made, notes: list[str]) -> list[str]:
    """What `made` says this run made, removed, the file first; the names that could not be. A
    `perfboard-out/` that holds files now (a save made them meanwhile) is left; a note says so."""
    left = []
    name = answers.SAVED_FOLDER
    steps = ((made.marker, probe / "probe", Path.unlink), (made.probe, probe, Path.rmdir))
    for was_made, path, remove in steps:
        if was_made:
            try:
                remove(path)
            except FileNotFoundError:
                pass
            except OSError:
                left.append(f"{name}/{probe.name}" + ("/probe" if path != probe else ""))
    if made.out:
        try:
            out.rmdir()
        except FileNotFoundError:
            pass
        except OSError as error:
            if error.errno in (errno.ENOTEMPTY, errno.EEXIST):
                notes.append(
                    f"doctor made {name}/ but it now holds other files (a save?), so it was left as it is"
                )
            else:
                notes.append(
                    f"doctor made {name}/ and it is empty, but it could not be removed ({error.strerror})"
                )
    return left


def _remove_old_probes(out: Path) -> bool:
    """A probe folder an earlier run left (it was killed): removed only if it holds nothing but doctor's own
    probe file with doctor's own content. True if one was removed. Errors are not this run's business."""
    removed = False
    try:
        entries = [entry for entry in out.iterdir() if _PROBE_FOLDER.fullmatch(entry.name) and entry.is_dir()]
    except OSError:
        return False
    for folder in entries:
        try:
            names = [entry.name for entry in folder.iterdir()]
            if names == ["probe"] and (folder / "probe").read_bytes() == _PROBE_TEXT:
                (folder / "probe").unlink()
                folder.rmdir()
                removed = True
            elif not names:
                folder.rmdir()
                removed = True
        except OSError:
            continue
    return removed


@dataclass(frozen=True)
class BoardCount:
    """The `.kicad_pcb` files under a folder: how many were counted, whether the count is whole, and whether
    some sub-folders could not be read."""

    found: int
    is_complete: bool
    has_unreadable: bool


def count_boards(root: Path) -> BoardCount:
    """The same files `answers.list_boards` lists (none in hidden, backup or autosave names), counted, and
    stopped at BOARD_COUNT_LIMIT files or BOARD_COUNT_SECONDS: a home folder holds many."""
    began = time.monotonic()
    found = 0
    has_unreadable = False

    def note_unreadable(_error: OSError) -> None:
        nonlocal has_unreadable
        has_unreadable = True

    for _folder, names, files in os.walk(root, onerror=note_unreadable):
        names[:] = sorted(name for name in names if answers.is_listed(name))
        found += sum(1 for file in files if file.endswith(".kicad_pcb") and answers.is_listed(file))
        if found >= BOARD_COUNT_LIMIT or time.monotonic() - began > BOARD_COUNT_SECONDS:
            return BoardCount(found, False, has_unreadable)
    return BoardCount(found, True, has_unreadable)


async def _done(events: AsyncIterator[pb.JobEvent]) -> pb.JobDone:
    """A job's events until its `done`; an error event raises."""
    async for event in events:
        if event.HasField("done"):
            return event.done
        if event.HasField("error"):
            raise EngineError(event.error.code, event.error.message, event.error.hint)
    raise EngineError("JOB_ENDED", "the job ended without a result", "try again")


def _releases_text(releases: Sequence[tuple[int, str]]) -> str:
    """`[(20241229, "9.0"), ...]` as "KiCad 9.0 (20241229), ..."; "no older KiCad" for none."""
    if not releases:
        return "no older KiCad"
    return ", ".join(f"KiCad {name} ({version})" for version, name in releases)


def _board_file(exported: pb.ExportResponse) -> bytes:
    """The `.kicad_pcb` of an export's `files`, or b"" if it has none."""
    return next((data for name, data in exported.files.items() if name.endswith(".kicad_pcb")), b"")


def _downgraded_board(downgrade: pb.KicadDowngrade) -> bytes:
    """The `.kicad_pcb` of a downgrade's `files`, or b"" if it has none."""
    return next((data for name, data in downgrade.files.items() if name.endswith(".kicad_pcb")), b"")


def report(
    checks: Sequence[Check],
    config: Config,
    seconds: float,
    schematic: schematicpart.SchematicPart | None = None,
) -> str:
    """The whole output: what doctor does, one line per check, whether the schematic part is here (when the
    versions check found out), the result; short enough for a bug report."""
    folder = f"{answers.SAVED_FOLDER}/ in {config.root_text}"
    lines = [
        "perfboard doctor: does perfboard work here? It needs no network and sends nothing.",
        f"It writes a copy of a small demo board in the temp folder, and tests {folder} with one small file; "
        "both are removed before it ends.",
        *(check.line() for check in checks),
    ]
    if schematic is not None:
        lines.append(f"[info] {schematicpart.words(schematic, config.in_container)}")
    failed = sum(check.status == "FAIL" for check in checks)
    skipped = sum(check.status == "skipped" for check in checks)
    if failed == 0 and skipped == 0:
        lines.append(f"RESULT: all {len(checks)} checks ok ({seconds:.1f} s)")
    else:
        lines.append(
            f"RESULT: {failed} failed, {skipped} skipped, {len(checks) - failed - skipped} ok "
            f"({seconds:.1f} s)"
        )
    return "\n".join(lines)


def parse_args(argv: Sequence[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(prog="perfboard doctor", description=__doc__.split("\n\n")[0])
    parser.add_argument(
        "--board-root", default=None, help="the project folder to check (default: the current folder)"
    )
    parser.add_argument("--engine-binary", default=None, help="perfboard-engine (default: the repo's build)")
    parser.add_argument("--demo", type=Path, default=None, help="the demo board to open and route")
    parser.add_argument(
        "--container",
        action="store_true",
        help="say the fixes in the container's words (the image's entry point)",
    )
    return parser.parse_args(argv)


def config_from(args: argparse.Namespace) -> Config:
    """The paths as given; what is printed for them is as the user typed them (or a plain phrase)."""
    root_text = args.board_root if args.board_root is not None else "the current folder"
    binary, binary_text = chosen_engine_binary(args.engine_binary)
    return Config(
        root=Path(args.board_root if args.board_root is not None else "."),
        root_text=root_text,
        binary=binary,
        binary_text=binary_text,
        demo=args.demo if args.demo is not None else repo_root() / DEMO_BOARD,
        in_container=args.container,
    )


def main(argv: Sequence[str] | None = None, start: Starter = start_engine) -> int:
    """Run the checks and print the report; 0 when every check is ok, else 1."""
    config = config_from(parse_args(sys.argv[1:] if argv is None else argv))
    began = time.monotonic()
    doctor = Doctor(config, start)
    checks = asyncio.run(doctor.run())
    print(report(checks, config, time.monotonic() - began, doctor.schematic_part))
    return 0 if all(check.is_ok for check in checks) else 1


if __name__ == "__main__":
    raise SystemExit(main())
