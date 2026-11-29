"""bug_report (L1-T7) with a fake engine and real temp folders: the zip holds exactly the files it says and
nothing from outside the board folder, no name of this machine or user is in the files perfboard writes, a
board that names them is copied as it is and the user is told, the report with no board has none of it, a
report never overwrites a file, the refusals are the ones save_board has, and the zip is deterministic and
stays under its size limit. The same against the real engine is `test_report_session.py`."""

from __future__ import annotations

import errno
import io
import json
import os
import shutil
import stat
import sys
import zipfile
from collections.abc import AsyncIterator
from pathlib import Path
from typing import Any

import pytest
from mcp.server.mcpserver.exceptions import ToolError
from perfboard.engine.v2 import perfboard_engine_pb2 as pb
from test_saving import BOARD, BOARD_FILE, JOURNAL, PROJECT, FakeEngine, _no_progress, project

from perfboard_mcp import answers, privacy, reporting, saving, tools
from perfboard_mcp.engine import EngineError, repo_root
from perfboard_mcp.server import ToolSet, build_server
from perfboard_mcp.tools import Move, Workbench

pytestmark = pytest.mark.anyio

ENGINE_WORDS = "engine abc1234, KiCad def5678"
TOP = "report-1"
# The files of a report with the board, in the order they are packed.
WITH_BOARD = [
    "README.txt",
    "versions.txt",
    "journal.jsonl",
    "board/board.kicad_pcb",
    "board/board.kicad_pro",
    "board/board.kicad_dru",
]
NO_BOARD = ["README.txt", "versions.txt", "journal.jsonl"]
RULES = b"(version 1)\n"


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


def journal_with(entries: int) -> bytes:
    """The engine's journal line (as save_board's tests have it) with `entries` entries."""
    line = json.loads(JOURNAL)
    line["journal"]["entries"] = [{"intent": f"entry {n}"} for n in range(entries)]
    return json.dumps(line, separators=(",", ":"), ensure_ascii=False).encode()


class ReportingEngine(FakeEngine):
    """save_board's fake engine, with the words the real one gives at open, and a journal that counts what
    was done: a change, a route and an undo are one entry each, as in the real engine's."""

    def __init__(self, address: str) -> None:
        super().__init__(address)
        self.entries = 0

    async def apply(self, transaction: pb.Transaction) -> pb.ApplyResult:
        self.entries += 1
        return await super().apply(transaction)

    async def undo(self, request: pb.UndoRequest) -> pb.ApplyResult:
        self.entries += 1
        return pb.ApplyResult(committed=True, new_revision=self.revision)

    async def route(self, job: pb.RouteJob) -> AsyncIterator[pb.JobEvent]:
        self.entries += 1
        async for event in super().route(job):
            yield event

    async def journal(self, session_id: str) -> bytes:
        return journal_with(self.entries)

    async def open_session(self, board: Path) -> pb.SessionInfo:
        facts = pb.OpenFacts(
            project_file="mixer.kicad_pro", rules_file="mixer.kicad_dru", is_rules_file_read=True
        )
        return pb.SessionInfo(
            session_id="s", main_branch_id="main", engine_version=ENGINE_WORDS, open_facts=facts
        )


def make_project(root: Path) -> Path:
    """The user's folder: the board, its project and rules file, a library table and library, view
    settings, and another board."""
    folder = project(root)
    (folder / "mixer.kicad_dru").write_bytes(RULES)
    (folder / "mixer.kicad_prl").write_text('{"meta": {"filename": "mixer.kicad_prl"}}')
    (folder / "other.kicad_pcb").write_bytes(BOARD_FILE.replace(b"pcbnew", b"another-design"))
    return folder


@pytest.fixture
def bench(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Workbench:
    monkeypatch.setattr(tools, "Engine", ReportingEngine)
    make_project(tmp_path)
    return Workbench(tmp_path, Path("no-engine"), "fake")


async def changed(bench: Workbench) -> None:
    """The scripted session: the board opened and one part moved."""
    await bench.open_board(BOARD)
    await bench.move_parts([Move(part="R1", x_mm=12)], "")


RUN = reporting.RunFacts("full", True, False)


def zip_of(root: Path, number: int = 1) -> zipfile.ZipFile:
    return zipfile.ZipFile(root / saving.OUT_FOLDER / f"report-{number}.zip")


def contents(archive: zipfile.ZipFile) -> dict[str, bytes]:
    return {info.filename.split("/", 1)[1]: archive.read(info) for info in archive.infolist()}


def names(root: Path, number: int = 1) -> list[str]:
    with zip_of(root, number) as archive:
        return [info.filename.split("/", 1)[1] for info in archive.infolist()]


def tree(root: Path) -> dict[str, bytes]:
    """Every file under `root` but perfboard-out/, with its bytes."""
    return {
        path.relative_to(root).as_posix(): path.read_bytes()
        for path in sorted(root.rglob("*"))
        if path.is_file() and saving.OUT_FOLDER not in path.relative_to(root).parts
    }


def out_files(root: Path) -> list[str]:
    out = root / saving.OUT_FOLDER
    return sorted(path.name for path in out.iterdir()) if out.exists() else []


async def test_the_zip_holds_exactly_these_files_and_each_is_the_users_as_opened(
    bench: Workbench, tmp_path: Path
) -> None:
    before = tree(tmp_path)
    await changed(bench)
    answer = await bench.bug_report(True, RUN)
    assert names(tmp_path) == WITH_BOARD
    with zip_of(tmp_path) as archive:
        assert archive.testzip() is None
        assert all(info.filename.startswith(f"{TOP}/") for info in archive.infolist())
        held = {name: archive.read(f"{TOP}/{name}") for name in WITH_BOARD}
    root = tmp_path / "mixer"
    # The board, its project and its rules file as they are on disk: what a replay needs.
    assert held["board/board.kicad_pcb"] == (root / "mixer.kicad_pcb").read_bytes()
    assert held["board/board.kicad_pro"] == PROJECT
    assert held["board/board.kicad_dru"] == RULES
    # Not in it: the library table and libraries, view settings, the other board, the saved journal's path.
    everything = b"\n".join(held.values())
    assert b"another-design" not in everything and b"fp-lib-table" not in everything
    assert b"mixer.kicad_prl" not in everything and b"R.kicad_mod" not in everything
    journal = json.loads(held["journal.jsonl"])
    assert journal["journal"]["header"]["board_path"] == "board/board.kicad_pcb"
    assert journal["journal"]["header"]["engine_commit"] == "9d97045"  # every other field as it was
    assert held["journal.jsonl"].endswith(b"\n")
    assert tree(tmp_path) == before  # the user's own files only read
    assert answer.startswith(
        "bug report made: perfboard-out/report-1.zip, a new file in perfboard-out/ at the top of the "
        "folder you gave perfboard ("
    )
    assert tmp_path.name not in answer  # the folder's own name can be a login name


async def test_the_answer_lists_every_file_with_its_size_and_says_plainly_what_it_holds(
    bench: Workbench, tmp_path: Path
) -> None:
    await changed(bench)
    answer = await bench.bug_report(True, RUN)
    with zip_of(tmp_path) as archive:
        sizes = {info.filename: info.file_size for info in archive.infolist()}
    for name, size in sizes.items():
        assert f"- {name} ({answers.size_text(size)}): " in answer
    assert answer.startswith(
        "bug report made: perfboard-out/report-1.zip, a new file in perfboard-out/ at the top of the "
        "folder you gave perfboard ("
    )
    assert tmp_path.name not in answer  # the folder's own name can be a login name
    assert "Nothing was sent anywhere: it is one file on the user's disk" in answer
    assert "this zip holds their board file, which is their design" in answer
    assert "Sending it to a public issue makes the design public" in answer
    assert "make the report again with include_board false" in answer
    assert "the authors can't replay it" in answer
    assert "a step that was refused or failed changed nothing" in answer
    assert "the output of `doctor`" in answer
    assert len(answer.encode()) <= answers.MAX_ANSWER_BYTES


async def test_versions_say_what_ran_without_a_path_or_a_name(bench: Workbench, tmp_path: Path) -> None:
    await changed(bench)
    await bench.bug_report(True, reporting.RunFacts("full-no-playbook", False, True))
    with zip_of(tmp_path) as archive:
        versions = archive.read(f"{TOP}/versions.txt").decode().splitlines()
    assert versions[0] == "perfboard bug report: the versions that ran"
    assert f"engine version: {ENGINE_WORDS}" in versions
    assert f"the user's board file: version 20241229 ({answers.kicad_that_opens(20241229)})" in versions
    assert f"board files it reads: up to version {answers.NEWEST_FILE_VERSION}" in versions
    assert any(
        line.startswith("it writes: version 20261031 (the newest), and for KiCad 9.0 (up to file")
        for line in versions
    )
    assert "tools: full-no-playbook; save_board and bug_report offered" in versions
    assert "routers: perfboard's in-house router only" in versions
    assert "engine process: a running engine named with --engine" in versions
    assert "session: 1 journal entry (moves, routes, refills, undos) since the board was opened" in versions
    assert "the engine read: project file read; custom rules file read" in versions
    assert "board in this zip: yes" in versions
    assert not any(str(tmp_path) in line for line in versions)


async def test_no_name_of_this_machine_or_user_is_in_a_file_perfboard_writes(
    bench: Workbench, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The engine's words, the journal's path and the answer hold none of: the home folder, this computer's
    name, the user's name, the temp folder."""
    monkeypatch.setattr(privacy, "home_folder", lambda: "/home/annelise")
    monkeypatch.setattr(privacy, "host_name", lambda: "plotter-box-7")
    monkeypatch.setattr(privacy, "user_name", lambda: "annelise")

    async def leaky_open(self: ReportingEngine, board: Path) -> pb.SessionInfo:
        words = "engine abc1234 at /home/annelise/perfboard on plotter-box-7 by annelise, KiCad def5678"
        return pb.SessionInfo(session_id="s", main_branch_id="main", engine_version=words)

    monkeypatch.setattr(ReportingEngine, "open_session", leaky_open)
    await changed(bench)
    answer = await bench.bug_report(False, RUN)
    with zip_of(tmp_path) as archive:
        held = contents(archive)
    assert list(held) == NO_BOARD
    for name, data in {**held, "the answer": answer.encode()}.items():
        for private in (b"annelise", b"plotter-box-7", b"/home/", str(tmp_path).encode(), b"someone"):
            assert private not in data, (name, private)
    assert b"engine abc1234 at ~/perfboard on <host> by <user>, KiCad def5678" in held["versions.txt"]


async def test_this_machines_real_names_are_in_none_of_them(bench: Workbench, tmp_path: Path) -> None:
    await changed(bench)
    answer = await bench.bug_report(False, RUN)
    with zip_of(tmp_path) as archive:
        held = contents(archive)
    for data in [*held.values(), answer.encode()]:
        assert str(tmp_path).encode() not in data
        assert str(Path.home()).encode() not in data
        assert str(repo_root()).encode() not in data


async def test_a_board_that_names_the_home_folder_is_copied_as_it_is_and_the_user_is_told(
    bench: Workbench, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The board is the user's design and a replay needs it exactly, so it is never changed; the answer and
    the README say which file names a home folder or the user (never the name), so the user can leave the
    board out."""
    monkeypatch.setattr(privacy, "user_name", lambda: "annelise")
    folder = tmp_path / "mixer"
    dirty = BOARD_FILE + b'(model "/home/annelise/3d/x.step")\n(model "C:\\\\Users\\\\Anna\\\\y.step")\n'
    (folder / "mixer.kicad_pcb").write_bytes(dirty)
    (folder / "mixer.kicad_pro").write_bytes(PROJECT + b"annelise\n")
    await changed(bench)
    answer = await bench.bug_report(True, RUN)
    with zip_of(tmp_path) as archive:
        held = contents(archive)
    assert held["board/board.kicad_pcb"] == dirty  # as it is
    note = "board/board.kicad_pcb names a home folder (2 times); "
    note += "the file is copied as it is, so it is in the zip"
    assert f"note: {note}" in answer
    assert "board/board.kicad_pro names your login name (once)" in answer
    assert b"annelise" not in answer.encode()
    assert note in held["README.txt"].decode()
    assert b"annelise" not in held["README.txt"] + held["versions.txt"]
    # The way out: the same session, no board.
    again = await bench.bug_report(False, RUN)
    assert "\nnote: " not in again
    with zip_of(tmp_path, 2) as archive:
        assert list(contents(archive)) == NO_BOARD


async def test_the_report_with_no_board_has_none_of_it_and_says_what_that_loses(
    bench: Workbench, tmp_path: Path
) -> None:
    await changed(bench)
    answer = await bench.bug_report(False, RUN)
    with zip_of(tmp_path) as archive:
        held = contents(archive)
    assert list(held) == NO_BOARD
    everything = b"\n".join(held.values())
    assert b"(kicad_pcb" not in everything and PROJECT not in everything
    assert b"mixer" not in everything  # not even the file name
    assert json.loads(held["journal.jsonl"])["journal"]["header"]["board_path"] == "board/board.kicad_pcb"
    readme = held["README.txt"].decode()
    assert "No board file is in it" in readme and "can't be replayed" in readme
    assert "this zip holds no board file" in answer
    assert "they can't replay it" in answer
    assert "Sending it to a public issue" not in answer
    assert "board in this zip: no (made with include_board false)" in held["versions.txt"].decode()


async def test_the_readme_says_what_it_is_in_plain_words(bench: Workbench, tmp_path: Path) -> None:
    await changed(bench)
    await bench.bug_report(True, RUN)
    with zip_of(tmp_path) as archive:
        readme = archive.read(f"{TOP}/README.txt").decode()
    assert (
        "It was not sent anywhere. perfboard never sends anything. You choose whether to share it." in readme
    )
    assert "The board is in it, so it holds your design. If you attach this zip to a public issue" in readme
    assert "everyone can read your design" in readme
    assert "- board/board.kicad_pcb (" in readme and "- journal.jsonl (" in readme
    assert "perfboard-engine replay board/board.kicad_pcb journal.jsonl" in readme
    assert 'It should print "fingerprint_match":true.' in readme  # as the engine prints it, with no space
    assert "Not in it: the chat with Claude, your other boards and files, your footprint libraries" in readme
    assert (
        "The files are renamed board.*, but the project file and the board still hold your project's"
        in readme
    )
    assert "name (KiCad writes it inside them)." in readme
    assert "not kept" not in readme  # the old promise, which was false
    assert "inside a container it may not know your real login name" in readme
    assert "- board/board.kicad_pro holds your project's name (once)" in readme


async def test_a_second_report_gets_a_new_name_and_no_file_is_written_over(
    bench: Workbench, tmp_path: Path
) -> None:
    await changed(bench)
    await bench.bug_report(True, RUN)
    out = tmp_path / saving.OUT_FOLDER
    first = (out / "report-1.zip").read_bytes()
    (out / "report-7.zip").write_text("a file the user put here")
    (out / "report-3.zip").mkdir()  # even a folder with that name is not touched
    assert "report-8.zip" in await bench.bug_report(True, RUN)
    assert (out / "report-1.zip").read_bytes() == first
    assert (out / "report-7.zip").read_text() == "a file the user put here"
    assert (out / "report-1.zip").read_bytes() == first


async def test_a_report_never_goes_over_a_file_even_with_a_stale_number(
    bench: Workbench, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    await changed(bench)
    out = tmp_path / saving.OUT_FOLDER
    out.mkdir()
    (out / "report-1.zip").write_text("the user's own file")
    monkeypatch.setattr(reporting, "_highest", lambda out: 0)  # it was listed before report-1.zip appeared
    answer = await bench.bug_report(True, RUN)
    assert "perfboard-out/report-2.zip" in answer
    assert (out / "report-1.zip").read_text() == "the user's own file"


def test_the_zip_is_deterministic_and_safe_to_unpack(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    def made(root: Path) -> bytes:
        make_project(root)
        inputs = reporting.Inputs(
            root=root,
            board=BOARD,
            journal=JOURNAL,
            include_board=True,
            engine_version=ENGINE_WORDS,
            file_version=20241229,
            facts=None,
            run=RUN,
            opened=reporting.signatures(root / BOARD),
        )
        return (root / reporting.make(inputs).zip).read_bytes()

    first, second = made(tmp_path / "a"), made(tmp_path / "b")
    assert first == second  # the same inputs, the same bytes: no time, no name, no order from the disk
    monkeypatch.setattr(sys, "platform", "win32")  # zipfile would then say "made on Windows"
    assert made(tmp_path / "c") == first
    monkeypatch.undo()
    with zipfile.ZipFile(io.BytesIO(first)) as archive:
        infos = archive.infolist()
    assert [info.filename for info in infos] == [f"{TOP}/{name}" for name in WITH_BOARD]
    for info in infos:
        assert not info.filename.startswith("/") and ".." not in info.filename.split("/")
        assert "\\" not in info.filename and ":" not in info.filename
        assert info.date_time == (1980, 1, 1, 0, 0, 0)  # says nothing of when it was made
        assert info.create_system == 3 and not info.extra and not info.comment
        mode = info.external_attr >> 16
        assert stat.S_ISREG(mode) and stat.S_IMODE(mode) == 0o644  # a plain file, never a link
        assert not info.is_dir()


async def test_a_link_in_the_project_that_leads_out_of_the_board_folder_is_not_followed(
    bench: Workbench, tmp_path: Path
) -> None:
    secret = tmp_path.parent / f"{tmp_path.name}-secret.txt"
    secret.write_text("the contents of another file of the user's")
    (tmp_path / "mixer" / "mixer.kicad_dru").unlink()
    (tmp_path / "mixer" / "mixer.kicad_dru").symlink_to(secret)
    await changed(bench)
    answer = await bench.bug_report(True, RUN)
    with zip_of(tmp_path) as archive:
        held = contents(archive)
    assert list(held) == [name for name in WITH_BOARD if name != "board/board.kicad_dru"]
    assert b"another file of the user" not in b"\n".join(held.values())
    assert (
        "note: board.kicad_dru: your file of that kind is a link that leads outside the folder you gave "
        "perfboard" in answer
    )


async def test_a_session_with_no_change_yet_is_reported_with_its_start(
    bench: Workbench, tmp_path: Path
) -> None:
    await bench.open_board(BOARD)
    answer = await bench.bug_report(True, RUN)
    assert "the session so far: no change was made yet, so it holds only the start" in answer
    with zip_of(tmp_path) as archive:
        assert (
            "session: 0 journal entries (moves, routes, refills, undos)"
            in archive.read(f"{TOP}/versions.txt").decode()
        )


async def test_a_session_after_a_refused_step_is_reported_and_the_answer_says_it_is_not_in_the_journal(
    bench: Workbench, monkeypatch: pytest.MonkeyPatch
) -> None:
    await bench.open_board(BOARD)

    async def refuse(self: ReportingEngine, transaction: pb.Transaction) -> pb.ApplyResult:
        return pb.ApplyResult(committed=False)

    monkeypatch.setattr(ReportingEngine, "apply", refuse)
    with pytest.raises(EngineError):
        await bench.move_parts([Move(part="R1", x_mm=12)], "")
    answer = await bench.bug_report(True, RUN)
    assert "the session so far: no change was made yet" in answer
    assert "a step that was refused or failed changed nothing, so it is not there" in answer


async def test_a_route_that_cleared_the_boards_tracks_gets_no_note(bench: Workbench, tmp_path: Path) -> None:
    """L1-F1 (B491): such a journal replays now, so the report no longer warns that it may not."""
    await bench.open_board(BOARD)
    await bench.route_board("clear", 0, "", _no_progress)
    answer = await bench.bug_report(True, RUN)
    assert "cleared the board's own tracks" not in answer
    assert "may not replay" not in answer


async def test_a_file_changed_after_the_board_was_opened_is_noted(bench: Workbench, tmp_path: Path) -> None:
    await changed(bench)
    clean = await bench.bug_report(True, RUN)
    assert "changed on disk" not in clean
    (tmp_path / "mixer" / "mixer.kicad_pro").write_bytes(PROJECT + b" ")
    answer = await bench.bug_report(True, RUN)
    assert (
        "note: board.kicad_pro: your file of that kind was changed on disk after this session opened it"
        in answer
    )
    assert "a replay may not match" in answer


async def test_no_board_open_is_a_plain_refusal_that_points_to_doctor(tmp_path: Path) -> None:
    server = build_server(Workbench(tmp_path, Path("no-engine"), None), "full")
    with pytest.raises(
        ToolError, match=r"NO_BOARD: no board is open, so there is no session to report .*`doctor`"
    ):
        await server.call_tool("bug_report", {})
    assert not (tmp_path / saving.OUT_FOLDER).exists()


async def test_the_board_gone_since_open_is_refused_and_leaves_nothing(
    bench: Workbench, tmp_path: Path
) -> None:
    await changed(bench)
    (tmp_path / "mixer" / "mixer.kicad_pcb").unlink()
    with pytest.raises(EngineError, match="the board file is not there any more"):
        await bench.bug_report(True, RUN)
    assert out_files(tmp_path) == []
    assert "report-1.zip" in await bench.bug_report(False, RUN)  # the report with no board does not need it


async def test_an_engine_that_cannot_give_the_journal_is_a_refusal_with_names_scrubbed(
    bench: Workbench, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(privacy, "home_folder", lambda: "/home/annelise")
    await changed(bench)

    async def gone(self: ReportingEngine, session_id: str) -> bytes:
        raise EngineError("UNAVAILABLE", "socket closed at /home/annelise/run/engine.sock")

    monkeypatch.setattr(ReportingEngine, "journal", gone)
    with pytest.raises(
        EngineError, match=r"REPORT_FAILED: no report made: .*\(UNAVAILABLE: socket closed at ~/run"
    ) as raised:
        await bench.bug_report(True, RUN)
    assert "annelise" not in str(raised.value) and "paste the output of `doctor`" in str(raised.value)
    assert out_files(tmp_path) == []


async def test_a_report_into_perfboards_own_third_party_is_refused(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """B482: the default board root is KiCad's demo boards in the submodule, which is never written. The test
    stands a folder of its own in for it, so a broken refusal can't write into the real submodule."""
    never = tmp_path / "third_party"
    monkeypatch.setattr(tools, "_NEVER_WRITTEN", never.resolve())
    monkeypatch.setattr(tools, "Engine", ReportingEngine)
    make_project(never / "demos")
    bench = Workbench(never / "demos", Path("no-engine"), "fake")
    await bench.open_board(BOARD)
    with pytest.raises(ValueError, match="inside perfboard's own third_party/"):
        await bench.bug_report(True, RUN)
    assert not (never / "demos" / saving.OUT_FOLDER).exists()


def test_the_folder_that_is_never_written_is_the_repos_third_party() -> None:
    assert (repo_root() / "third_party").resolve() == tools._NEVER_WRITTEN


async def test_nothing_is_written_outside_the_board_folder(bench: Workbench, tmp_path: Path) -> None:
    elsewhere = tmp_path.parent / f"{tmp_path.name}-elsewhere"
    elsewhere.mkdir()
    (tmp_path / saving.OUT_FOLDER).symlink_to(elsewhere)
    await changed(bench)
    with pytest.raises(
        EngineError,
        match=r"REPORT_FAILED: no report made: perfboard-out/ in the folder you gave perfboard leads outside",
    ):
        await bench.bug_report(True, RUN)
    assert not any(elsewhere.iterdir())


async def test_a_file_named_like_the_out_folder_is_refused_and_kept(bench: Workbench, tmp_path: Path) -> None:
    (tmp_path / saving.OUT_FOLDER).write_text("the user's")
    await changed(bench)
    with pytest.raises(EngineError, match="REPORT_FAILED: no report made: can't make perfboard-out/"):
        await bench.bug_report(True, RUN)
    assert (tmp_path / saving.OUT_FOLDER).read_text() == "the user's"


@pytest.mark.skipif(os.geteuid() == 0, reason="root writes into read-only folders")
async def test_a_read_only_board_folder_is_refused_with_what_to_do(bench: Workbench, tmp_path: Path) -> None:
    await changed(bench)
    tmp_path.chmod(0o555)
    try:
        with pytest.raises(EngineError, match=r"no report made: can't make perfboard-out/.*") as raised:
            await bench.bug_report(True, RUN)
    finally:
        tmp_path.chmod(0o755)
    assert "make the report again once it is mended" in str(raised.value)
    assert out_files(tmp_path) == []


@pytest.mark.skipif(os.geteuid() == 0, reason="root writes into read-only folders")
async def test_a_perfboard_out_that_cannot_be_written_into_says_so(bench: Workbench, tmp_path: Path) -> None:
    await changed(bench)
    (tmp_path / saving.OUT_FOLDER).mkdir()
    (tmp_path / saving.OUT_FOLDER).chmod(0o555)
    try:
        with pytest.raises(
            EngineError, match=r"no report made: can't make perfboard-out/report-1\.zip: Permission denied"
        ) as raised:
            await bench.bug_report(True, RUN)
    finally:
        (tmp_path / saving.OUT_FOLDER).chmod(0o755)
    assert "(the project folder is read-only?)" in str(raised.value)


async def test_a_write_that_fails_half_way_leaves_no_zip(
    bench: Workbench, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    await changed(bench)
    add = reporting._add
    done: list[str] = []

    def disk_full_at_the_third(archive: zipfile.ZipFile, stream: Any, name: str, data: bytes) -> None:
        if len(done) == 2:
            raise OSError(errno.ENOSPC, os.strerror(errno.ENOSPC))
        add(archive, stream, name, data)
        done.append(name)

    monkeypatch.setattr(reporting, "_add", disk_full_at_the_third)
    with pytest.raises(
        EngineError, match=r"can't write perfboard-out/report-1\.zip: No space left"
    ) as raised:
        await bench.bug_report(True, RUN)
    assert "tell the user the reason" in str(raised.value)
    assert out_files(tmp_path) == []
    monkeypatch.setattr(reporting, "_add", add)
    assert "report-1.zip" in await bench.bug_report(True, RUN)  # the name was given back


async def test_an_interrupt_while_packing_leaves_no_zip(
    bench: Workbench, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    await changed(bench)

    class Interrupted(BaseException):  # like Ctrl-C: not an Exception
        pass

    def interrupted(*args: Any) -> None:
        raise Interrupted

    monkeypatch.setattr(reporting, "_add", interrupted)
    with pytest.raises(Interrupted):
        await bench.bug_report(True, RUN)
    assert out_files(tmp_path) == []


async def test_a_zip_over_the_limit_is_refused_with_what_to_do_and_leaves_nothing(
    bench: Workbench, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    await changed(bench)
    (tmp_path / "mixer" / "mixer.kicad_pcb").write_bytes(BOARD_FILE + os.urandom(60_000))  # does not pack
    monkeypatch.setattr(reporting, "REPORT_LIMIT_BYTES", 20_000)
    with pytest.raises(EngineError, match=r"no report made: the zip would be bigger than 20\.0 KB") as raised:
        await bench.bug_report(True, RUN)
    assert "the biggest file is board/board.kicad_pcb, 60.1 KB before packing" in str(raised.value)
    assert "include_board false" in str(raised.value) and "can't replay it" in str(raised.value)
    assert out_files(tmp_path) == []
    assert "report-1.zip" in await bench.bug_report(False, RUN)  # the report with no board is small


async def test_the_limit_stops_the_work_before_a_huge_board_is_packed_to_the_end(
    bench: Workbench, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    await changed(bench)
    (tmp_path / "mixer" / "mixer.kicad_pcb").write_bytes(os.urandom(6_000_000))
    monkeypatch.setattr(reporting, "REPORT_LIMIT_BYTES", 1_500_000)
    chunks: list[int] = []
    write = zipfile._ZipWriteFile.write  # type: ignore[attr-defined]

    def counting(self: Any, data: bytes) -> int:
        chunks.append(len(data))
        return int(write(self, data))

    monkeypatch.setattr(zipfile._ZipWriteFile, "write", counting)  # type: ignore[attr-defined]
    with pytest.raises(EngineError, match=r"the zip would be bigger than 1\.5 MB"):
        await bench.bug_report(True, RUN)
    assert sum(chunks) < 6_000_000  # it stopped on the way, not after all of the board


async def test_a_zip_one_byte_over_the_limit_is_refused_and_at_the_limit_goes_in(
    bench: Workbench, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """Small files are packed whole when the zip closes, so only the size of the finished file can say."""
    await changed(bench)
    await bench.bug_report(True, RUN)
    exact = (tmp_path / saving.OUT_FOLDER / "report-1.zip").stat().st_size
    shutil.rmtree(tmp_path / saving.OUT_FOLDER)
    monkeypatch.setattr(reporting, "REPORT_LIMIT_BYTES", exact)
    assert "report-1.zip" in await bench.bug_report(True, RUN)
    shutil.rmtree(tmp_path / saving.OUT_FOLDER)
    monkeypatch.setattr(reporting, "REPORT_LIMIT_BYTES", exact - 1)
    with pytest.raises(EngineError, match="the zip would be bigger than"):
        await bench.bug_report(True, RUN)
    assert out_files(tmp_path) == []


async def test_a_board_of_81_mb_that_packs_small_goes_in(bench: Workbench, tmp_path: Path) -> None:
    """The biggest board we have (Jetson, 81 MB) is text and packs to a tenth: the limit is on the zip."""
    big = BOARD_FILE + b"(segment (start 1 2) (end 3 4) (width 0.2) (layer F.Cu) (net 1))\n" * 1_250_000
    assert len(big) > 80_000_000
    (tmp_path / "mixer" / "mixer.kicad_pcb").write_bytes(big)
    await changed(bench)
    answer = await bench.bug_report(True, RUN)
    assert "report-1.zip, a new file in perfboard-out/ at the top of" in answer and "MB)" in answer
    assert (tmp_path / saving.OUT_FOLDER / "report-1.zip").stat().st_size < reporting.REPORT_LIMIT_BYTES
    with zip_of(tmp_path) as archive:
        assert archive.read(f"{TOP}/board/board.kicad_pcb") == big


async def test_a_file_too_big_to_read_is_refused_at_once(
    bench: Workbench, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    await changed(bench)
    monkeypatch.setattr(reporting, "MAX_FILE_BYTES", 10)
    with pytest.raises(EngineError, match=r"mixer\.kicad_pcb is \d+ bytes, too big to pack"):
        await bench.bug_report(True, RUN)
    assert out_files(tmp_path) == []


async def test_a_long_list_of_notes_is_cut_in_the_answer_and_whole_in_the_readme(
    bench: Workbench, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(privacy, "host_name", lambda: "plotter-box-7")
    monkeypatch.setattr(privacy, "user_name", lambda: "annelise")
    dirty = b'(a "/home/x/1")(b "plotter-box-7")(c "annelise")\n'
    folder = tmp_path / "mixer"
    for suffix in (".kicad_pcb", ".kicad_pro", ".kicad_dru"):
        (folder / f"mixer{suffix}").write_bytes(BOARD_FILE + dirty if suffix == ".kicad_pcb" else dirty)
    await changed(bench)
    answer = await bench.bug_report(True, RUN)
    assert answer.count("\nnote: ") == answers.MAX_REPORT_NOTES + 1
    assert "note: 4 more notes are in README.txt in the zip" in answer
    with zip_of(tmp_path) as archive:
        readme = archive.read(f"{TOP}/README.txt").decode()
    assert readme.count("names ") == 9
    assert len(answer.encode()) <= answers.MAX_ANSWER_BYTES
    assert "Tell the user plainly" in answer  # the words that matter come before the notes


async def test_the_tool_is_in_the_full_sets_with_save_board_only_and_says_nothing_is_sent() -> None:
    bench = Workbench(Path("."), Path("no-engine"), None)
    sets: tuple[ToolSet, ...] = ("full", "full-no-playbook")
    for tool_set in sets:
        server = build_server(bench, tool_set)
        described = {
            tool.name: " ".join((tool.description or "").split()) for tool in await server.list_tools()
        }
        text = described["bug_report"]
        assert "NOTHING IS SENT" in text and "their design" in text and "would make public" in text
        assert "include_board" in text and "Ask the user about the board first" in text
        assert "bug_report packs a zip in perfboard-out/" in (server.instructions or "")
    plain = build_server(bench, "plain")
    assert "bug_report" not in {tool.name for tool in await plain.list_tools()}
    assert "bug_report" not in (plain.instructions or "")
    unsaved = build_server(bench, "full", save=False)  # the head-to-head's runs (--no-save)
    assert {"bug_report", "save_board"}.isdisjoint(tool.name for tool in await unsaved.list_tools())
    assert "bug_report" not in (unsaved.instructions or "")


async def test_the_tool_is_called_with_or_without_the_board(bench: Workbench, tmp_path: Path) -> None:
    server = build_server(bench, "full")
    await changed(bench)
    first = await server.call_tool("bug_report", {})
    second = await server.call_tool("bug_report", {"include_board": False})
    assert "this zip holds their board file" in str(first) and "this zip holds no board file" in str(second)
    assert names(tmp_path, 1) == WITH_BOARD and names(tmp_path, 2) == NO_BOARD


def test_the_names_a_file_may_hold_are_counted_by_kind_and_never_named(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(privacy, "home_folder", lambda: "/srv/people/anna")
    monkeypatch.setattr(privacy, "host_name", lambda: "plotter-box-7")
    monkeypatch.setattr(privacy, "user_name", lambda: "annelise")
    data = (
        b'(model "/home/bob/a.step") (model "/Users/carol/b.step") (path "C:\\\\Users\\\\Dave\\\\c") '
        b'(path "C:\\Users\\Eve\\d") (path "/srv/people/anna/e")'
        b" plotter-box-7 plotter-box-7x annelise annelise_x (x-annelise)"
    )
    assert privacy.find(data) == {"a home folder": 5, "this computer's name": 1, "your login name": 1}
    assert privacy.find(b"(kicad_pcb (version 20241229))") == {}
    # A short login name would match ordinary words: not looked for in files; root never.
    for short in ("al", "root"):
        monkeypatch.setattr(privacy, "user_name", lambda short=short: short)
        assert privacy.find(b"al root al") == {}
    monkeypatch.setattr(privacy, "user_name", lambda: "")
    assert privacy.find(b"annelise") == {}


def test_scrub_replaces_what_names_this_machine_and_user(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(privacy, "home_folder", lambda: "/home/annelise")
    monkeypatch.setattr(privacy, "host_name", lambda: "plotter-box-7")
    monkeypatch.setattr(privacy, "user_name", lambda: "annelise")
    text = "/home/annelise/x /home/other/y /root/z on plotter-box-7 by annelise; plotter-box-70 stays"
    assert privacy.scrub(text) == "~/x <home>/y <home>/z on <host> by <user>; plotter-box-70 stays"
    monkeypatch.setattr(privacy, "home_folder", lambda: "")
    assert privacy.scrub("/ and /x") == "/ and /x"  # no home folder: nothing rewritten
    # Windows home folders, as KiCad writes them (two backslashes) and as people paste them, and under WSL.
    windows = r"C:\\Users\\Anna\\a.step C:\Users\Eve\b.step /mnt/c/Users/Bob/c.step /mnt/d/Users/Dan x"
    assert privacy.scrub(windows) == r"<home>\\a.step <home>\b.step <home>/c.step <home> x"


def test_the_sizes_a_person_reads() -> None:
    assert [answers.size_text(n) for n in (0, 999, 1000, 4200, 999_999, 1_000_000, 81_300_000)] == [
        "0 bytes", "999 bytes", "1.0 KB", "4.2 KB", "1000.0 KB", "1.0 MB", "81.3 MB",
    ]  # fmt: skip


async def test_the_answer_orders_claude_never_to_send_the_file_and_the_cut_can_not_reach_it(
    bench: Workbench, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The answer is read by Claude: with `gh` or `curl` at hand an order to "share it" could upload the
    user's design. It says the user can attach it, and that Claude never sends it, in its second line."""
    never = "Never upload, attach or send this file yourself, by any tool; only the user shares it."
    assert never == answers.NEVER_SEND_REPORT
    await changed(bench)
    answer = await bench.bug_report(True, RUN)
    assert answer.splitlines()[1] == never
    assert "The user can attach it to an issue on perfboard's GitHub page" in answer
    assert "Share it as an attachment" not in answer
    # With the most notes and the longest names the 4 KB cut may take the end, never the second line.
    long_note = "n" * 400
    text = answers.report_summary(
        "perfboard-out/report-1.zip",
        1000,
        [answers.ReportedFile(f"report-1/f{n}", "w" * 300, 10) for n in range(6)],
        True,
        [long_note] * 9,
        reporting.ISSUES_PLACE,
    )
    assert len(text.encode()) <= answers.MAX_ANSWER_BYTES and text.splitlines()[1] == never
    for tool_set in ("full", "full-no-playbook"):
        server = build_server(bench, tool_set)
        described = {t.name: " ".join((t.description or "").split()) for t in await server.list_tools()}
        assert never in described["bug_report"]
        assert described["bug_report"].index(never) < described["bug_report"].index("It holds the session")
        assert "Never upload, attach or send that file yourself, by any tool" in (server.instructions or "")


async def test_the_zip_says_the_project_name_is_still_in_it_without_saying_the_name(
    bench: Workbench, tmp_path: Path
) -> None:
    """The files are renamed board.*, but KiCad writes the project's name inside the project file (and the
    board names its schematic): the answer and the README say so and count it, never the name."""
    folder = tmp_path / "mixer"
    (folder / "mixer.kicad_pcb").write_bytes(
        BOARD_FILE + b'(sheetfile "mixer.kicad_sch")(sheetfile "mixer.kicad_sch")\n'
    )
    await changed(bench)
    answer = await bench.bug_report(True, RUN)
    for entry, times in (("board/board.kicad_pcb", "2 times"), ("board/board.kicad_pro", "once")):
        note = f"{entry} holds your project's name ({times}): KiCad writes it inside the files, so it is in"
        assert note in answer
    assert "the files are renamed board.*" in answer
    assert "mixer" not in answer
    with zip_of(tmp_path) as archive:
        held = contents(archive)
    assert held["board/board.kicad_pro"] == PROJECT  # the user's bytes, not changed
    assert b'"filename": "mixer.kicad_pro"' in held["board/board.kicad_pro"]
    assert b"mixer" not in held["README.txt"] + held["versions.txt"] + held["journal.jsonl"]
    assert "notes" not in held["README.txt"].decode().split("Notes:")[0]
    # A short project name is not looked for: it would match ordinary text.
    assert reporting._project_name_notes([reporting._Entry("x", "", b"ab ab")], "ab") == []


async def test_the_entries_of_the_journal_are_counted_not_the_adapters_revisions(
    bench: Workbench, tmp_path: Path
) -> None:
    """An undo takes a revision from the adapter's history, but the engine journals it as an entry."""
    await bench.open_board(BOARD)
    await bench.move_parts([Move(part="R1", x_mm=12)], "")
    await bench.undo(1)
    answer = await bench.bug_report(True, RUN)
    assert "every entry of this session (2 entries: moves, routes, refills and undos)" in answer
    assert "no change was made yet" not in answer
    with zip_of(tmp_path) as archive:
        versions = archive.read(f"{TOP}/versions.txt").decode()
    assert "session: 2 journal entries (moves, routes, refills, undos) since the board was opened" in versions


def test_a_journal_not_in_the_expected_form_is_said_not_counted(tmp_path: Path) -> None:
    make_project(tmp_path)
    inputs = reporting.Inputs(
        root=tmp_path,
        board=BOARD,
        journal=b'{"entries":[]}',
        include_board=False,
        engine_version=ENGINE_WORDS,
        file_version=None,
        facts=None,
        run=RUN,
        opened={},
    )
    report = reporting.make(inputs)
    with zipfile.ZipFile(tmp_path / report.zip) as archive:
        versions = archive.read(f"{TOP}/versions.txt").decode()
    assert "session: the journal's entries could not be counted" in versions
    assert any("still names the board by its full path" in note for note in report.notes)
    assert (
        reporting._entry_count(b"[]") is None and reporting._entry_count(b'{"journal":{"entries":3}}') is None
    )
    assert reporting._entry_count(journal_with(1)) == 1


async def test_a_file_changed_since_the_open_is_listed_as_it_is_now(bench: Workbench, tmp_path: Path) -> None:
    """ "As opened" holds only while the files did not change: a changed file is listed "as it is now"."""
    await changed(bench)
    clean = await bench.bug_report(True, RUN)
    assert "- report-1/board/board.kicad_pcb (" in clean and "as it was when this session opened it" in clean
    assert "as it is now" not in clean
    folder = tmp_path / "mixer"
    (folder / "mixer.kicad_pcb").write_bytes(BOARD_FILE + b" ")
    (folder / "mixer.kicad_dru").write_bytes(RULES + b" ")
    answer = await bench.bug_report(True, RUN)
    assert "your board as it is now (it changed on disk after this session opened it" in answer
    assert "as it was when this session opened it" not in answer
    assert "its custom design rules as they are now (they changed on disk" in answer
    assert "its project (net classes and rule settings): the router and the checks read it" in answer  # same
    assert (
        "note: board.kicad_pcb: your file of that kind was changed on disk after this session opened it"
        in answer
    )
    with zip_of(tmp_path, 2) as archive:
        held = contents(archive)
    assert held["board/board.kicad_pcb"] == BOARD_FILE + b" "
    assert "as it is now" in held["README.txt"].decode()


async def test_a_file_that_appeared_after_the_open_is_left_out_and_said(
    bench: Workbench, tmp_path: Path
) -> None:
    """The engine never read it, so a replay with it would not be the session's: it stays out."""
    (tmp_path / "mixer" / "mixer.kicad_dru").unlink()
    await changed(bench)
    (tmp_path / "mixer" / "mixer.kicad_dru").write_bytes(RULES)
    answer = await bench.bug_report(True, RUN)
    assert (
        "note: board.kicad_dru: your file of that kind appeared after this session opened the board" in answer
    )
    assert "the engine never read it; it is not in the zip" in answer
    assert names(tmp_path) == [n for n in WITH_BOARD if n != "board/board.kicad_dru"]


async def test_a_file_that_was_there_at_the_open_and_is_gone_is_said(
    bench: Workbench, tmp_path: Path
) -> None:
    await changed(bench)
    (tmp_path / "mixer" / "mixer.kicad_dru").unlink()
    answer = await bench.bug_report(True, RUN)
    gone = "your file of that kind was there when this session opened the board and is gone now"
    assert f"note: board.kicad_dru: {gone}" in answer
    assert "a replay may not match" in answer
    assert names(tmp_path) == [n for n in WITH_BOARD if n != "board/board.kicad_dru"]


async def test_a_board_that_is_now_a_link_out_of_the_folder_gets_true_words(
    bench: Workbench, tmp_path: Path
) -> None:
    await changed(bench)
    outside = tmp_path.parent / f"{tmp_path.name}-outside.kicad_pcb"
    outside.write_bytes(BOARD_FILE)
    (tmp_path / "mixer" / "mixer.kicad_pcb").unlink()
    (tmp_path / "mixer" / "mixer.kicad_pcb").symlink_to(outside)
    with pytest.raises(
        EngineError, match="the board file is now a link that leads outside the folder you gave"
    ):
        await bench.bug_report(True, RUN)
    assert out_files(tmp_path) == []


async def test_nothing_is_left_when_the_readme_fails_before_the_file_is_made(
    bench: Workbench, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The README is made before the zip file: an error (or Ctrl-C) there leaves no empty report-<n>.zip."""
    await changed(bench)

    def broken(*args: Any) -> bytes:
        raise RuntimeError("the README broke")

    monkeypatch.setattr(reporting, "_readme", broken)
    with pytest.raises(RuntimeError):
        await bench.bug_report(True, RUN)
    assert out_files(tmp_path) == []


async def test_the_file_work_is_off_the_event_loop(bench: Workbench, monkeypatch: pytest.MonkeyPatch) -> None:
    import threading

    await changed(bench)
    seen: list[str] = []
    make = reporting.make

    def spy(inputs: reporting.Inputs) -> reporting.Report:
        seen.append(threading.current_thread().name)
        return make(inputs)

    monkeypatch.setattr(reporting, "make", spy)
    await bench.bug_report(True, RUN)
    assert seen and seen[0] != threading.main_thread().name


async def test_the_answer_goes_through_the_scrub(bench: Workbench, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(privacy, "home_folder", lambda: "/home/annelise")
    monkeypatch.setattr(reporting, "ISSUES_PLACE", "an issue at /home/annelise/issues")
    await changed(bench)
    answer = await bench.bug_report(True, RUN)
    assert "an issue at ~/issues" in answer and "annelise" not in answer
