"""`perfboard doctor` (L1-T6): each check against a fake engine and temp folders, no real engine. A check that
cannot fail proves nothing, so every kind of failure the row names is made here: a missing folder, a
read-only folder, an engine that does not start, a demo route that fails. The same checks against the real
engine, in the image, are packaging/check-image.sh's `doctor` step.
"""

from __future__ import annotations

import asyncio
import dataclasses
import errno
import getpass
import os
import re
import socket
import subprocess
import sys
import tempfile
from collections.abc import AsyncIterator
from pathlib import Path

import pytest
from kicad_submodule import needs_kicad
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import __version__, answers, doctor, schematicpart
from perfboard_mcp.engine import EngineError, repo_root

BOARD_FILE = b"(kicad_pcb\n\t(version 20241229)\n\t(generator pcbnew)\n)\n"
ENGINE_WORDS = "engine abc1234, KiCad def5678"
# What an engine says of itself (B667, L1-T10): KiCad's order, newest release first.
FACTS = pb.EngineFacts(
    version=__version__,
    engine_commit="abc1234",
    kicad_version="KiCad nightly 10.99.0",
    kicad_commit="def5678",
    newest_board_file_version=20261031,
    export_releases=[
        pb.KicadRelease(name="KiCad 10.0", id="10.0", board_file_version=20260206),
        pb.KicadRelease(name="KiCad 9.0", id="9.0", board_file_version=20241229),
    ],
    source_address="not published yet",
)


class FakeEngine:
    """The calls doctor makes, answered from settings, and a record of what was asked."""

    def __init__(
        self,
        *,
        committed: bool = True,
        connections: int = 40,
        unrouted_after: int = 0,
        has_route_report: bool = True,
        route_error: EngineError | None = None,
        route_seconds: float = 0.0,
        refused_target: str = "",
        facts: pb.EngineFacts | None = FACTS,
        written_versions: dict[str, bytes] | None = None,
    ) -> None:
        self.committed = committed
        self.connections = connections
        self.unrouted_after = unrouted_after
        self.has_route_report = has_route_report
        self.route_error = route_error
        self.route_seconds = route_seconds
        self.refused_target = refused_target
        self.facts = facts
        # The version each export writes: the newest format's (""), and each release's.
        self.written_versions = written_versions or {"": b"20261031", "9.0": b"20241229", "10.0": b"20260206"}
        self.opened: list[Path] = []
        self.closed_sessions: list[str] = []
        self.targets: list[str] = []
        self.is_closed = False

    async def open_session(self, board: Path) -> pb.SessionInfo:
        assert board.is_file(), "doctor must open a copy that exists"
        self.opened.append(board)
        info = pb.SessionInfo(
            session_id="s1", main_branch_id="main", engine_version=ENGINE_WORDS, copper_layer_count=2
        )
        if self.facts is not None:
            info.engine_facts.CopyFrom(self.facts)
        return info

    async def close_session(self, session_id: str) -> None:
        self.closed_sessions.append(session_id)

    async def route(self, job: pb.RouteJob) -> AsyncIterator[pb.JobEvent]:
        assert job.clear_existing and not job.allow_rip_up
        await asyncio.sleep(self.route_seconds)
        if self.route_error is not None:
            raise self.route_error
        done = pb.JobDone(apply_result=pb.ApplyResult(committed=self.committed))
        if self.has_route_report:
            done.route_report.CopyFrom(
                pb.RouteReport(connections=self.connections, unrouted_after=self.unrouted_after, via_count=3)
            )
        yield pb.JobEvent(progress=pb.Progress(fraction=0.5))
        yield pb.JobEvent(done=done)

    async def export_kicad(
        self, branch: pb.BranchRef, kicad_target: str = "", accept_loss: bool = False
    ) -> pb.ExportResponse:
        self.targets.append(kicad_target)
        board = b"(kicad_pcb\n\t(version " + self.written_versions[kicad_target] + b")\n)\n"
        if not kicad_target:
            return pb.ExportResponse(files={"ecc83-pp.kicad_pcb": board})
        if kicad_target == self.refused_target:
            refused = pb.KicadDowngrade(
                outcome=pb.KicadDowngrade.OUTCOME_REFUSED_LOSS, reason="Via protection (3): removed"
            )
            return pb.ExportResponse(downgrade=refused)
        written = pb.KicadDowngrade(
            outcome=pb.KicadDowngrade.OUTCOME_WRITTEN, files={"ecc83-pp.kicad_pcb": board}
        )
        return pb.ExportResponse(downgrade=written)

    async def close(self) -> None:
        self.is_closed = True


class FakeRunning:
    def __init__(self, engine: FakeEngine, *, stays_running: bool = False) -> None:
        self.engine = engine
        self._stays_running = stays_running
        self.stops = 0

    def stop(self) -> None:
        self.stops += 1

    def has_stopped(self) -> bool:
        return self.stops > 0 and not self._stays_running


def starter(running: FakeRunning | Exception) -> doctor.Starter:
    async def start(binary: Path, board_root: Path) -> doctor.Running:
        assert board_root.is_dir(), "the engine's board folder must exist"
        if isinstance(running, Exception):
            raise running
        return running

    return start


@pytest.fixture(autouse=True)
def own_temp_folder(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Path:
    """doctor's temp folder goes here, so a test can see that nothing is left."""
    temp = tmp_path / "temp"
    temp.mkdir()
    monkeypatch.setattr(tempfile, "tempdir", str(temp))
    return temp


@pytest.fixture
def project(tmp_path: Path) -> Path:
    """The user's project folder: one board and its project file."""
    folder = tmp_path / "project"
    folder.mkdir()
    (folder / "board.kicad_pcb").write_bytes(BOARD_FILE)
    (folder / "board.kicad_pro").write_text("{}")
    return folder


@pytest.fixture
def demo(tmp_path: Path) -> Path:
    folder = tmp_path / "demo"
    folder.mkdir()
    (folder / "ecc83-pp.kicad_pcb").write_bytes(BOARD_FILE)
    (folder / "ecc83-pp.kicad_pro").write_text("{}")
    return folder / "ecc83-pp.kicad_pcb"


def config(root: Path, demo_board: Path, *, container: bool = False) -> doctor.Config:
    return doctor.Config(
        root=root,
        root_text="/boards" if container else "myproject",
        binary=Path("/not/printed/perfboard-engine"),
        binary_text="the engine named on the command line",
        demo=demo_board,
        in_container=container,
    )


def run_doctor(
    settings: doctor.Config, running: FakeRunning | Exception | None = None
) -> tuple[list[doctor.Check], FakeRunning | None]:
    handle = running if running is not None else FakeRunning(FakeEngine())
    checks = asyncio.run(doctor.Doctor(settings, starter(handle)).run())
    return checks, handle if isinstance(handle, FakeRunning) else None


def by_name(checks: list[doctor.Check]) -> dict[str, doctor.Check]:
    return {check.name: check for check in checks}


def tree(root: Path) -> list[str]:
    return sorted(path.relative_to(root).as_posix() for path in root.rglob("*"))


def test_all_ok_and_nothing_left_behind(project: Path, demo: Path, own_temp_folder: Path) -> None:
    before = tree(project)
    checks, running = run_doctor(config(project, demo))
    assert running is not None
    assert [check.status for check in checks] == ["ok"] * 8, [check.line() for check in checks]
    assert tree(project) == before  # no perfboard-out/, no probe: what doctor wrote is removed
    assert list(own_temp_folder.iterdir()) == []  # the demo copy and its folder are gone
    assert running.engine.opened and running.engine.opened[0].parent != demo.parent  # a copy, not the install
    assert running.engine.closed_sessions == ["s1"]
    assert running.engine.is_closed and running.stops >= 1
    assert running.engine.targets == [
        "",
        "9.0",
        "10.0",
    ]  # the newest format, then each KiCad save_board writes for


def test_all_ok_with_no_note_in_the_image_words_too(project: Path, demo: Path) -> None:
    """An ordinary run adds no note to the folder line, from source or in the container's words."""
    for container in (False, True):
        checks, _ = run_doctor(config(project, demo, container=container))
        assert all(check.is_ok for check in checks)
        line = by_name(checks)["perfboard-out/"].text
        assert (
            line == f"perfboard-out/ in {'/boards' if container else 'myproject'} can be written; "
            "what doctor wrote there is removed"
        )


def test_the_lines_say_the_facts(project: Path, demo: Path) -> None:
    checks, _ = run_doctor(config(project, demo))
    lines = by_name(checks)
    assert lines["versions"].text == (
        f"perfboard {__version__} (engine abc1234), built on KiCad nightly 10.99.0 (commit def5678); it "
        "reads board files up to version 20261031 (newer ones are refused with both versions)"
    )
    assert "joined all 40 connections" in lines["demo board routes"].text
    written = lines["board files it writes"].text
    assert "20261031 (the newest, KiCad nightly 10.99.0)" in written
    assert "20241229 (for KiCad 9.0)" in written
    assert "20260206 (for KiCad 10.0)" in written
    assert "nothing saved in your folder" in written
    assert "1 board file" in lines["project folder"].text


def test_a_save_that_is_already_there_stays(project: Path, demo: Path) -> None:
    saved = project / "perfboard-out" / "board-1"
    saved.mkdir(parents=True)
    (saved / "board-1.kicad_pcb").write_bytes(b"mine")
    before = tree(project)
    checks, _ = run_doctor(config(project, demo))
    assert all(check.is_ok for check in checks)
    assert tree(project) == before
    assert (saved / "board-1.kicad_pcb").read_bytes() == b"mine"


def test_a_missing_folder_is_a_clear_line_with_the_fix(tmp_path: Path, demo: Path) -> None:
    checks, _ = run_doctor(config(tmp_path / "no-such-folder", demo, container=True))
    lines = by_name(checks)
    assert lines["project folder"].status == "FAIL"
    assert (
        lines["project folder"]
        .line()
        .startswith("[FAIL] project folder: no project folder: /boards is not there.")
    )
    assert 'Fix: mount your project folder: -v "$PWD":/boards' in lines["project folder"].line()
    assert lines["perfboard-out/"].status == "skipped"
    assert "the check 'project folder' failed" in lines["perfboard-out/"].text
    assert lines["demo board routes"].is_ok  # the engine checks do not depend on the folder
    assert not (tmp_path / "no-such-folder").exists()  # doctor makes no folder the user did not give


def test_a_file_in_place_of_the_folder(tmp_path: Path, demo: Path) -> None:
    afile = tmp_path / "afile"
    afile.write_text("x")
    checks, _ = run_doctor(config(afile, demo))
    assert "is not a folder" in by_name(checks)["project folder"].text


def test_a_folder_with_no_board_is_not_the_project_folder(tmp_path: Path, demo: Path) -> None:
    empty = tmp_path / "empty"
    empty.mkdir()
    checks, _ = run_doctor(config(empty, demo))
    line = by_name(checks)["project folder"]
    assert line.status == "FAIL" and "holds no .kicad_pcb file" in line.text


@pytest.mark.skipif(os.geteuid() == 0, reason="root can write a folder with no write permission")
def test_a_read_only_folder_is_a_clear_line_and_nothing_is_made(project: Path, demo: Path) -> None:
    project.chmod(0o555)
    try:
        checks, _ = run_doctor(config(project, demo, container=True))
        line = by_name(checks)["perfboard-out/"]
        assert line.status == "FAIL"
        assert "can't be written" in line.text and "read-only" in line.text
        assert "mount the folder without :ro" in line.fix
        assert by_name(checks)["project folder"].is_ok  # it can be read, which is why the write check exists
        assert not (project / "perfboard-out").exists()
    finally:
        project.chmod(0o755)


@pytest.mark.skipif(os.geteuid() == 0, reason="root can write a folder with no write permission")
def test_a_read_only_perfboard_out_stays_as_it_was(project: Path, demo: Path) -> None:
    out = project / "perfboard-out"
    out.mkdir()
    out.chmod(0o555)
    try:
        checks, _ = run_doctor(config(project, demo))
        assert by_name(checks)["perfboard-out/"].status == "FAIL"
        assert out.is_dir() and list(out.iterdir()) == []  # not removed: it was the user's
    finally:
        out.chmod(0o755)


def test_a_read_only_mount_as_the_system_says_it(
    project: Path, demo: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """A `:ro` mount answers EROFS, even to root; the line must be the same clear one."""
    real_mkdir = Path.mkdir

    def mkdir(self: Path, *args: object, **kwargs: object) -> None:
        if self.name == "perfboard-out":
            raise OSError(errno.EROFS, "Read-only file system")
        real_mkdir(self, *args, **kwargs)  # type: ignore[arg-type]

    monkeypatch.setattr(Path, "mkdir", mkdir)
    checks, _ = run_doctor(config(project, demo, container=True))
    line = by_name(checks)["perfboard-out/"]
    assert line.status == "FAIL"
    assert "Read-only file system" in line.text and "mount the folder without :ro" in line.fix


@pytest.mark.parametrize("code", [errno.ENOSPC, errno.EDQUOT])
def test_a_full_disk_says_to_free_space_not_to_tell_the_authors(
    project: Path, demo: Path, monkeypatch: pytest.MonkeyPatch, code: int
) -> None:
    real_mkdir = Path.mkdir

    def mkdir(self: Path, *args: object, **kwargs: object) -> None:
        if self.name == "perfboard-out":
            raise OSError(code, os.strerror(code))
        real_mkdir(self, *args, **kwargs)  # type: ignore[arg-type]

    monkeypatch.setattr(Path, "mkdir", mkdir)
    line = by_name(run_doctor(config(project, demo))[0])["perfboard-out/"]
    assert line.status == "FAIL"
    assert line.fix == "free some disk space, then run doctor again."


def test_a_file_owned_by_another_user_is_said(
    project: Path, demo: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """B485: files a save makes here would belong to someone else than the folder's owner."""
    monkeypatch.setattr(doctor, "_owner", lambda path: 0 if path.name == "probe" else 1000)
    before = tree(project)
    checks, _ = run_doctor(config(project, demo, container=True))
    line = by_name(checks)["perfboard-out/"]
    assert line.status == "FAIL" and "another user than the folder's" in line.text
    assert "--user" in line.fix
    assert tree(project) == before


def test_perfboard_out_that_is_a_link_outside_is_refused(project: Path, demo: Path, tmp_path: Path) -> None:
    elsewhere = tmp_path / "elsewhere"
    elsewhere.mkdir()
    (project / "perfboard-out").symlink_to(elsewhere)
    checks, _ = run_doctor(config(project, demo))
    assert "leads outside it (a link)" in by_name(checks)["perfboard-out/"].text
    assert list(elsewhere.iterdir()) == []


def test_an_engine_that_does_not_start_skips_what_needs_it(
    project: Path, demo: Path, own_temp_folder: Path
) -> None:
    last_words = f"KiCad failed in {own_temp_folder}/x and {Path.home()}/y"
    error = EngineError("ENGINE_STOPPED", "the engine stopped while starting", last_words)
    checks, _ = run_doctor(config(project, demo), error)
    lines = by_name(checks)
    assert lines["engine starts"].status == "FAIL"
    assert "Its last words" in lines["engine starts"].text
    assert str(Path.home()) not in lines["engine starts"].text  # nothing of this machine's folders
    assert "~/y" in lines["engine starts"].text
    for name in (
        "demo board opens",
        "versions",
        "demo board routes",
        "board files it writes",
        "engine stops",
    ):
        assert lines[name].status == "skipped", name
    assert "the check 'engine starts' failed" in lines["demo board opens"].text
    assert "was skipped" in lines["versions"].text  # a skip that follows a skip says so
    assert lines["project folder"].is_ok and lines["perfboard-out/"].is_ok  # the folder checks still run


def test_a_missing_engine_program_says_which_and_what_to_do(project: Path, demo: Path) -> None:
    error = EngineError(
        "ENGINE_MISSING", "no engine at /home/someone/build/perfboard-engine", "build it first"
    )
    line = by_name(run_doctor(config(project, demo), error)[0])["engine starts"]
    assert "the engine named on the command line" in line.text and "/home/someone" not in line.line()
    assert "scripts/build.sh" in line.fix
    image = by_name(run_doctor(config(project, demo, container=True), error)[0])["engine starts"]
    assert "pull it again" in image.fix


def test_an_engine_program_that_cannot_run(project: Path, demo: Path) -> None:
    checks, _ = run_doctor(config(project, demo), PermissionError(errno.EACCES, "Permission denied"))
    assert "could not be run (Permission denied)" in by_name(checks)["engine starts"].text


def test_a_demo_route_that_fails_skips_the_files_check(project: Path, demo: Path) -> None:
    running = FakeRunning(FakeEngine(committed=False))
    checks, _ = run_doctor(config(project, demo), running)
    lines = by_name(checks)
    assert lines["demo board routes"].status == "FAIL" and "was refused" in lines["demo board routes"].text
    assert lines["board files it writes"].status == "skipped"
    assert lines["versions"].is_ok and lines["engine stops"].is_ok  # the engine is still stopped cleanly
    assert running.stops >= 1


def test_a_demo_route_that_errors(project: Path, demo: Path) -> None:
    engine = FakeEngine(route_error=EngineError("ROUTE_FAILED", "the router crashed", ""))
    line = by_name(run_doctor(config(project, demo), FakeRunning(engine))[0])["demo board routes"]
    assert line.status == "FAIL" and "ROUTE_FAILED" in line.text and "the router crashed" in line.text


def test_a_demo_route_that_does_not_end(project: Path, demo: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(doctor, "ROUTE_LIMIT_S", 0)
    monkeypatch.setattr(doctor, "ROUTE_GRACE_S", 0.05)
    line = by_name(run_doctor(config(project, demo), FakeRunning(FakeEngine(route_seconds=5)))[0])[
        "demo board routes"
    ]
    assert line.status == "FAIL" and "did not end" in line.text


def test_a_copy_for_a_kicad_that_is_refused_is_named(project: Path, demo: Path) -> None:
    running = FakeRunning(FakeEngine(refused_target="9.0"))
    line = by_name(run_doctor(config(project, demo), running)[0])["board files it writes"]
    assert line.status == "FAIL"
    assert "KiCad 9.0: Via protection (3): removed" in line.text and "KiCad 10.0" not in line.text


def test_a_missing_demo_board(project: Path, tmp_path: Path) -> None:
    checks, _ = run_doctor(config(project, tmp_path / "nowhere" / "ecc83-pp.kicad_pcb", container=True))
    lines = by_name(checks)
    assert (
        lines["demo board opens"].status == "FAIL"
        and "missing from this install" in lines["demo board opens"].text
    )
    assert lines["demo board routes"].status == "skipped"
    assert lines["engine stops"].is_ok


def test_an_engine_that_will_not_stop(project: Path, demo: Path) -> None:
    line = by_name(run_doctor(config(project, demo), FakeRunning(FakeEngine(), stays_running=True))[0])[
        "engine stops"
    ]
    assert line.status == "FAIL" and "still running" in line.text


def test_an_engine_with_no_facts(project: Path, demo: Path) -> None:
    """An engine older than the adapter (no engine_facts): both version checks fail, with the fix in the words
    of the place doctor runs in."""
    for container, fix in ((False, "scripts/build.sh"), (True, "pull the image again")):
        lines = by_name(
            run_doctor(config(project, demo, container=container), FakeRunning(FakeEngine(facts=None)))[0]
        )
        for name in ("versions", "board files it writes"):
            assert lines[name].status == "FAIL", name
            assert "did not say which version it is" in lines[name].text
            assert fix in lines[name].fix


def test_an_engine_that_disagrees_with_the_adapters_table_fails(project: Path, demo: Path) -> None:
    """The open's refusal and save_board's target read the adapter's own table (B824): an engine with other
    file versions must be a failed check with the fix, never a silent ok."""
    newer = pb.EngineFacts()
    newer.CopyFrom(FACTS)
    newer.newest_board_file_version = 20261101
    fewer = pb.EngineFacts()
    fewer.CopyFrom(FACTS)
    del fewer.export_releases[0]
    for facts in (newer, fewer):
        for container, fix in (
            (False, "scripts/build.sh and scripts/mcp-setup.sh"),
            (True, "pull the image"),
        ):
            settings = config(project, demo, container=container)
            line = by_name(run_doctor(settings, FakeRunning(FakeEngine(facts=facts)))[0])["versions"]
            assert line.status == "FAIL", line.line()
            assert "the engine and this adapter disagree on board files" in line.text
            assert fix in line.fix


def test_another_version_label_is_a_note(project: Path, demo: Path) -> None:
    facts = pb.EngineFacts()
    facts.CopyFrom(FACTS)
    facts.version = "9.9.9"
    line = by_name(run_doctor(config(project, demo), FakeRunning(FakeEngine(facts=facts)))[0])["versions"]
    assert line.is_ok
    assert line.text.endswith(f"; note: the engine is version 9.9.9, this adapter {__version__}")
    assert "note" not in by_name(run_doctor(config(project, demo))[0])["versions"].text


def test_the_versions_line_says_whether_the_schematic_part_is_here(
    tmp_path: Path, project: Path, demo: Path
) -> None:
    """0.2.0: the worker beside the engine. Not there is fine (the part is optional); there and starting says
    how to turn its tools on (an [info] line after the checks); there but not starting fails the versions
    check, with the fix."""
    folder = tmp_path / "bin"
    folder.mkdir()
    worker = folder / "perfboard-schematic"
    for container, switch, fix in (
        (False, "start the adapter with --schematic", "--target perfboard-schematic"),
        (True, "start the image as `mcp --schematic`", "pull the image again"),
    ):
        settings = dataclasses.replace(
            config(project, demo, container=container), binary=folder / "perfboard-engine"
        )
        worker.write_text("#!/bin/sh\necho 'usage:' >&2\nexit 2\n")
        worker.chmod(0o755)
        found = doctor.Doctor(settings, starter(FakeRunning(FakeEngine())))
        checks = asyncio.run(found.run())
        assert all(check.is_ok for check in checks)
        lines = doctor.report(checks, settings, 1.0, found.schematic_part).splitlines()
        assert lines[-2] == (
            f"[info] the schematic part is here (perfboard-schematic); its tools are off unless you {switch}"
        )
        assert lines[-1] == "RESULT: all 8 checks ok (1.0 s)"
        worker.write_text("#!/bin/sh\nexit 1\n")
        checks, _ = run_doctor(settings)
        line = by_name(checks)["versions"]
        assert line.status == "FAIL"
        assert line.text == (
            "the schematic part is broken: perfboard-schematic is beside the engine, but it did not start "
            "(exit 1)."
        )
        assert fix in line.fix
        assert str(tmp_path) not in line.line()
        assert by_name(checks)["demo board routes"].is_ok  # the board part's checks go on


def test_a_build_with_no_git_says_unknown(project: Path, demo: Path) -> None:
    facts = pb.EngineFacts()
    facts.CopyFrom(FACTS)
    facts.engine_commit = ""
    facts.kicad_commit = ""
    line = by_name(run_doctor(config(project, demo), FakeRunning(FakeEngine(facts=facts)))[0])["versions"]
    assert line.is_ok
    assert "(engine unknown)" in line.text and "(commit unknown)" in line.text
    assert "()" not in line.text and "engine )" not in line.text


def test_the_releases_come_from_the_engine(project: Path, demo: Path) -> None:
    """B667: doctor asks for the releases the engine names, not a table of its own."""
    facts = pb.EngineFacts()
    facts.CopyFrom(FACTS)
    del facts.export_releases[0]  # an engine that writes for KiCad 9.0 only
    checks, running = run_doctor(config(project, demo), FakeRunning(FakeEngine(facts=facts)))
    assert running is not None and running.engine.targets == ["", "9.0"]
    written = by_name(checks)["board files it writes"]
    assert written.is_ok and "10.0" not in written.text


def test_a_file_version_other_than_the_engine_said_fails(project: Path, demo: Path) -> None:
    newer = FakeEngine(written_versions={"": b"20261101", "9.0": b"20241229", "10.0": b"20260206"})
    line = by_name(run_doctor(config(project, demo), FakeRunning(newer))[0])["board files it writes"]
    assert line.status == "FAIL" and "20261101, not the 20261031 it said" in line.text
    too_new = FakeEngine(written_versions={"": b"20261031", "9.0": b"20250101", "10.0": b"20260206"})
    line = by_name(run_doctor(config(project, demo), FakeRunning(too_new))[0])["board files it writes"]
    assert (
        line.status == "FAIL"
        and "KiCad 9.0: the file's version is 20250101, newer than 20241229" in line.text
    )


def test_the_report_is_short_and_holds_nothing_of_this_machine(
    project: Path, demo: Path, tmp_path: Path
) -> None:
    checks, _ = run_doctor(config(project, demo))
    text = doctor.report(checks, config(project, demo), 1.2)
    lines = text.splitlines()
    assert len(lines) == 11, text  # a heading, what it writes, 8 checks, the result
    assert lines[-1] == "RESULT: all 8 checks ok (1.2 s)"
    missing = doctor.report(checks, config(project, demo), 1.2, schematicpart.SchematicPart("missing"))
    assert missing.splitlines()[-2] == (
        "[info] the schematic part is not in this install (no perfboard-schematic beside the engine)"
    )
    assert max(len(line) for line in lines) < 230
    assert "no network" in lines[0] and "removed before it ends" in lines[1]
    for private in (str(tmp_path), str(Path.home()), os.uname().nodename):
        assert private not in text, private


def test_the_result_counts_failures_and_skips(project: Path, demo: Path) -> None:
    checks, _ = run_doctor(config(project, demo), EngineError("ENGINE_TIMEOUT", "no answer", ""))
    assert doctor.report(checks, config(project, demo), 2.0).splitlines()[-1] == (
        "RESULT: 1 failed, 5 skipped, 2 ok (2.0 s)"
    )


def test_main_exits_0_only_when_every_check_is_ok(
    project: Path, demo: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    argv = ["--board-root", str(project), "--demo", str(demo), "--engine-binary", "x"]
    assert doctor.main(argv, starter(FakeRunning(FakeEngine()))) == 0
    assert capsys.readouterr().out.splitlines()[-1].startswith("RESULT: all 8 checks ok")
    assert doctor.main(argv, starter(FakeRunning(FakeEngine(committed=False)))) == 1
    assert capsys.readouterr().out.splitlines()[-1].startswith("RESULT: 1 failed, 1 skipped")


def test_the_sub_command_runs_from_the_adapters_own_entry(tmp_path: Path) -> None:
    """`python -m perfboard_mcp doctor`: no engine and no folder, so two failures, six skipped, and exit 1."""
    here = Path(__file__).resolve().parents[1]
    env = {**os.environ, "PYTHONPATH": os.pathsep.join([str(here / "build" / "gen"), str(here / "src")])}
    env.pop("PERFBOARD_ENGINE", None)
    done = subprocess.run(
        [sys.executable, "-m", "perfboard_mcp", "doctor", "--engine-binary", str(tmp_path / "no-engine"),
         "--board-root", str(tmp_path / "no-folder")],
        capture_output=True, text=True, env=env, cwd=tmp_path, check=False,
    )  # fmt: skip
    assert done.returncode == 1, done.stdout + done.stderr
    lines = done.stdout.splitlines()
    assert lines[2].startswith("[FAIL] engine starts: there is no engine program (")
    assert any(line.startswith("[FAIL] project folder: no project folder: ") for line in lines)
    assert lines[-1].startswith("RESULT: 2 failed, 6 skipped, 0 ok (")


# --- the review round of L1-T6


def test_a_partial_route_of_the_demo_fails(project: Path, demo: Path) -> None:
    running = FakeRunning(FakeEngine(connections=20, unrouted_after=7))
    checks, _ = run_doctor(config(project, demo), running)
    lines = by_name(checks)
    assert lines["demo board routes"].status == "FAIL"
    assert lines["demo board routes"].text == "the router left 7 of 20 connections of the demo."
    assert lines["demo board routes"].fix.startswith("tell the perfboard authors")
    assert lines["board files it writes"].status == "skipped"


@pytest.mark.parametrize("settings", [{"has_route_report": False}, {"connections": 0}])
def test_a_route_with_no_count_of_connections_fails(
    project: Path, demo: Path, settings: dict[str, object]
) -> None:
    checks, _ = run_doctor(config(project, demo), FakeRunning(FakeEngine(**settings)))  # type: ignore[arg-type]
    line = by_name(checks)["demo board routes"]
    assert line.status == "FAIL" and "no count of the demo's connections" in line.text


def test_a_perfboard_out_made_by_a_save_meanwhile_is_not_doctors_to_remove(
    project: Path, demo: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The folder appears between doctor's look and its mkdir (a save_board made it): not doctor's."""
    real_mkdir = Path.mkdir

    def mkdir(self: Path, *args: object, **kwargs: object) -> None:
        if self.name == answers.SAVED_FOLDER:
            real_mkdir(self)
            real_mkdir(self / "board-1")  # the save's own folder
            (self / "board-1" / "board-1.kicad_pcb").write_bytes(b"fresh save")
            raise FileExistsError(errno.EEXIST, "File exists")
        real_mkdir(self, *args, **kwargs)  # type: ignore[arg-type]

    monkeypatch.setattr(Path, "mkdir", mkdir)
    checks, _ = run_doctor(config(project, demo))
    assert by_name(checks)["perfboard-out/"].is_ok, [c.line() for c in checks]
    assert (project / "perfboard-out" / "board-1" / "board-1.kicad_pcb").read_bytes() == b"fresh save"
    assert [p.name for p in (project / "perfboard-out").iterdir()] == ["board-1"]  # nothing of doctor's left


def test_a_save_that_lands_in_perfboard_out_while_doctor_runs_is_left_and_said(
    project: Path, demo: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """doctor made perfboard-out/, then a save put its folder in it: doctor removes only its own."""
    real_unlink = Path.unlink

    def unlink(self: Path, *args: object, **kwargs: object) -> None:
        real_unlink(self, *args, **kwargs)  # type: ignore[arg-type]
        if self.name == "probe":
            (self.parent.parent / "board-1").mkdir()

    monkeypatch.setattr(Path, "unlink", unlink)
    line = by_name(run_doctor(config(project, demo))[0])["perfboard-out/"]
    assert line.is_ok
    assert "now holds other files (a save?), so it was left as it is" in line.text
    assert "remove" not in line.fix  # never advice to remove perfboard-out/
    assert [p.name for p in (project / "perfboard-out").iterdir()] == ["board-1"]


def test_only_what_this_run_made_is_removed(
    project: Path, demo: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The probe folder is made, its file can't be: the folder and perfboard-out/ (both made here) go."""
    real_open = Path.open

    def open_(self: Path, *args: object, **kwargs: object) -> object:
        if self.name == "probe":
            raise PermissionError(errno.EACCES, "Permission denied")
        return real_open(self, *args, **kwargs)  # type: ignore[call-overload]

    monkeypatch.setattr(Path, "open", open_)
    before = tree(project)
    line = by_name(run_doctor(config(project, demo))[0])["perfboard-out/"]
    assert line.status == "FAIL" and "can't be written" in line.text
    assert tree(project) == before


def test_a_leftover_of_a_killed_run_is_removed_and_a_stranger_is_not(project: Path, demo: Path) -> None:
    out = project / "perfboard-out"
    leftover = out / ".doctor-0badc0de"
    leftover.mkdir(parents=True)
    (leftover / "probe").write_bytes(b"perfboard doctor\n")
    other = out / ".doctor-cafef00d"  # the same name's form, but someone's files in it
    other.mkdir()
    (other / "mine.txt").write_text("keep")
    foreign = out / ".doctor-feedface"  # a file named probe, but not doctor's content
    foreign.mkdir()
    (foreign / "probe").write_bytes(b"somebody else's")
    line = by_name(run_doctor(config(project, demo))[0])["perfboard-out/"]
    assert line.is_ok and "removed a leftover probe folder of an earlier doctor run" in line.text
    assert not leftover.exists()
    assert (other / "mine.txt").read_text() == "keep"
    assert (foreign / "probe").read_bytes() == b"somebody else's"


def test_a_broken_link_named_perfboard_out_has_its_own_fix(project: Path, demo: Path) -> None:
    (project / "perfboard-out").symlink_to(project / "no-such-place")
    line = by_name(run_doctor(config(project, demo))[0])["perfboard-out/"]
    assert line.status == "FAIL" and "a broken link" in line.text
    assert line.fix == "remove that link, or make perfboard-out/ a real folder."
    assert (project / "perfboard-out").is_symlink()  # not touched


def test_a_file_named_perfboard_out_is_not_a_write_failure(project: Path, demo: Path) -> None:
    (project / "perfboard-out").write_text("a file")
    line = by_name(run_doctor(config(project, demo))[0])["perfboard-out/"]
    assert line.status == "FAIL" and "is a file, not a folder" in line.text
    assert "tell the perfboard authors" not in line.line()
    assert (project / "perfboard-out").read_text() == "a file"


def test_a_probe_owned_by_root_in_a_folder_that_is_not_is_refused_from_source_too(
    project: Path, demo: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(doctor, "_owner", lambda path: 0 if path.name == "probe" else 1000)
    line = by_name(run_doctor(config(project, demo))[0])["perfboard-out/"]
    assert line.status == "FAIL" and "not as root" in line.fix


def test_a_shared_folder_is_ok_from_source_with_the_difference_said(
    project: Path, demo: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """A group-writable folder: save_board works there, so doctor must not fail it (not B485's case)."""
    monkeypatch.setattr(doctor, "_owner", lambda path: 1001 if path.name == "probe" else 1000)
    line = by_name(run_doctor(config(project, demo))[0])["perfboard-out/"]
    assert line.is_ok and "the folder is shared" in line.text
    in_container = by_name(run_doctor(config(project, demo, container=True))[0])["perfboard-out/"]
    assert in_container.status == "FAIL" and "--user" in in_container.fix  # in the image it is B485's case


def test_the_board_count_stops_at_its_limit_and_says_so(
    project: Path, demo: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    for number in range(5):
        (project / f"extra-{number}.kicad_pcb").write_bytes(BOARD_FILE)
    monkeypatch.setattr(doctor, "BOARD_COUNT_LIMIT", 3)
    line = by_name(run_doctor(config(project, demo))[0])["project folder"]
    assert line.is_ok
    assert (
        "holds at least 6 board files (it stopped counting at 3 files or 5 s)" in line.text
    )  # all of its folder


def test_the_board_count_stops_at_its_time(
    project: Path, demo: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    (project / "board.kicad_pcb").unlink()
    (project / "deep").mkdir()
    (project / "deep" / "x.kicad_pcb").write_bytes(BOARD_FILE)
    monkeypatch.setattr(doctor, "BOARD_COUNT_SECONDS", -1.0)  # out of time before the first sub-folder
    line = by_name(run_doctor(config(project, demo))[0])["project folder"]
    assert line.status == "FAIL" and "holds no .kicad_pcb file (it stopped counting" in line.text


@pytest.mark.skipif(os.geteuid() == 0, reason="root can read a folder with no permission")
def test_a_sub_folder_that_can_not_be_read_is_a_note_not_a_failure(project: Path, demo: Path) -> None:
    hidden = project / "locked"
    hidden.mkdir()
    hidden.chmod(0o000)
    try:
        line = by_name(run_doctor(config(project, demo))[0])["project folder"]
    finally:
        hidden.chmod(0o755)
    assert line.is_ok and line.text.endswith("; some sub-folders could not be read")


def test_the_count_lists_the_boards_list_boards_lists(tmp_path: Path) -> None:
    folder = tmp_path / "tree"
    for name in (
        "a.kicad_pcb",
        "x-backups/b.kicad_pcb",
        ".hid/c.kicad_pcb",
        "_autosave-d.kicad_pcb",
        "s/e.kicad_pcb",
    ):
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_bytes(BOARD_FILE)
    assert answers.list_boards(folder) == ["a.kicad_pcb", "s/e.kicad_pcb"]
    assert doctor.count_boards(folder) == doctor.BoardCount(2, True, False)


def test_the_last_words_of_a_source_install_hold_no_home_host_or_user(project: Path, demo: Path) -> None:
    """The engine's log may name the builder's home, the host and the user: none may reach the output."""
    host, user = socket.gethostname(), getpass.getuser()
    words = f"assert at /home/builder/perfboard/x.cpp:3 on {host} as {user}; mine {Path.home()}/y; /root/z"
    error = EngineError("ENGINE_STOPPED", "the engine stopped while starting", words)
    settings = config(project, demo)
    checks, _ = run_doctor(settings, error)
    text = doctor.report(checks, settings, 1.0)
    assert "Its last words" in text
    for private in (host, user, str(Path.home()), "/home/builder", "/root"):
        assert re.search(rf"(?<![\w.-]){re.escape(private)}(?![\w.-])", text) is None, private
    assert "<home>" in text and "<host>" in text and "<user>" in text


def test_a_home_folder_of_slash_does_not_rewrite_every_slash(
    project: Path, demo: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(Path, "home", classmethod(lambda cls: Path("/")))
    error = EngineError("ENGINE_STOPPED", "stopped", "see /var/log/x and /tmp/y")
    line = by_name(run_doctor(config(project, demo), error)[0])["engine starts"]
    assert "/var/log/x and /tmp/y" in line.text
    monkeypatch.setattr(Path, "home", classmethod(lambda cls: (_ for _ in ()).throw(RuntimeError("no home"))))
    assert (
        "/var/log/x and /tmp/y" in by_name(run_doctor(config(project, demo), error)[0])["engine starts"].text
    )


@needs_kicad
def test_the_kicad_releases_are_the_pins_downgrade_targets() -> None:
    """answers.KICAD_RELEASES (the files save_board writes for) must be the pin's own list: a KiCad move that
    adds or changes a target fails here until the table follows."""
    header = repo_root() / "third_party/kicad/include/downgrade_target.h"
    targets = re.findall(
        r'\{\s*wxT\(\s*"KiCad (\d+\.\d+)"\s*\),\s*wxT\(\s*"(\d+\.\d+)"\s*\),\s*(\d{8})\s*,',
        header.read_text(),
    )
    assert targets, "the header's form changed: read it again"
    assert all(name == target_id for name, target_id, _ in targets)
    # The header lists newest first; the adapter's table oldest first.
    assert [(int(version), name) for name, _, version in reversed(targets)] == list(answers.KICAD_RELEASES)


def test_an_empty_perfboard_out_that_was_there_stays(project: Path, demo: Path) -> None:
    (project / "perfboard-out").mkdir()
    checks, _ = run_doctor(config(project, demo))
    assert by_name(checks)["perfboard-out/"].is_ok
    assert (project / "perfboard-out").is_dir() and list((project / "perfboard-out").iterdir()) == []
