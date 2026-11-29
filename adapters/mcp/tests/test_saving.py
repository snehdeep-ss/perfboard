"""save_board (L1-T2) with a fake engine: a new folder under `<board root>/perfboard-out/` each time, never
over a file, never outside the board root, never the user's own files; the project's footprint libraries
still found; the answer says which KiCad opens the board; and each way it can fail says so, with nothing left
behind."""

from __future__ import annotations

import errno
import hashlib
import json
import os
from collections.abc import AsyncIterator
from pathlib import Path
from typing import Any

import pytest
from mcp.server.mcpserver.exceptions import ToolError
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import answers, saving, tools
from perfboard_mcp.engine import EngineError
from perfboard_mcp.server import ToolSet, build_server
from perfboard_mcp.tools import Move, Workbench

BOARD = "mixer/mixer.kicad_pcb"
# What our pinned KiCad writes (L1's S1 note: KiCad 9 and 10 refuse it).
OURS = 20261031
BOARD_FILE = f'(kicad_pcb\n\t(version {OURS})\n\t(generator "pcbnew")\n)\n'.encode()
PROJECT = b'{\n  "meta": {\n    "filename": "mixer.kicad_pro",\n    "version": 3\n  }\n}\n'
EXPORT = {
    "mixer.kicad_pcb": BOARD_FILE,
    "mixer.kicad_pro": PROJECT,
    "mixer.kicad_prl": b'{"meta": {"filename": "mixer.kicad_prl"}}',
    "mixer.kicad_dru": b"(version 1)\n",
}
TABLE = (
    b"(fp_lib_table\n  (version 7)\n"
    b'  (lib (name "mixer")(type "KiCad")(uri "${KIPRJMOD}/mixer.pretty")(options "")(descr ""))\n'
    b'  (lib (name "old")(type "KiCad")(uri "$(KIPRJMOD)/old.pretty")(options "")(descr ""))\n'
    b'  (lib (name "kicad")(type "KiCad")(uri "${KICAD9_FOOTPRINT_DIR}/R.pretty")(options "")(descr ""))\n)\n'
)
# A journal line as the engine writes it (compact, keys in order): its header names the board by full path.
JOURNAL = (
    b'{"journal":{"entries":[{"intent":"move R1 \xc2\xb5m"}],"head_fingerprint":{"items":"ab12"},'
    b'"header":{"board_path":"/home/someone/My \\"Boards\\"/mixer/mixer.kicad_pcb","engine_commit":"9d97045",'
    b'"item_id_seed":1,"kicad_commit":"137344c0","load_fingerprint":{"items":"cd34"}}}}'
)
# The same, as save_board writes it: only board_path changed, to the board's path in the board folder.
SAVED_JOURNAL = JOURNAL.replace(b'/home/someone/My \\"Boards\\"/mixer/mixer.kicad_pcb', BOARD.encode())

pytestmark = pytest.mark.anyio


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


def project(root: Path) -> Path:
    """A board folder as a user has it: the board, its project, its library table and library."""
    folder = root / "mixer"
    (folder / "mixer.pretty").mkdir(parents=True)
    (folder / "mixer.pretty" / "R.kicad_mod").write_text("(footprint R)\n")
    (folder / "mixer.kicad_pcb").write_bytes(BOARD_FILE.replace(str(OURS).encode(), b"20241229"))
    (folder / "mixer.kicad_pro").write_bytes(PROJECT)
    (folder / "fp-lib-table").write_bytes(TABLE)
    return folder


def hashes(folder: Path) -> dict[str, str]:
    """Every file under `folder` but perfboard-out/, by its sha256."""
    return {
        path.relative_to(folder).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
        for path in sorted(folder.rglob("*"))
        if path.is_file() and saving.OUT_FOLDER not in path.relative_to(folder).parts
    }


def test_the_board_file_version_says_which_kicad_opens_it() -> None:
    assert answers.board_file_version(BOARD_FILE) == OURS
    assert answers.board_file_version(b"(kicad_pcb (generator pcbnew))") is None
    assert answers.kicad_that_opens(OURS) == (
        "a KiCad nightly (10.99) whose file format is dated 20261031 or later; KiCad 9.0 and 10.0 refuse it "
        "(the format is newer than they know)"
    )
    assert answers.kicad_that_opens(20260206) == "KiCad 10.0 or newer; KiCad 9.0 refuses it"
    assert answers.kicad_that_opens(20241229) == "KiCad 9.0 or newer"
    assert "could not be read" in answers.kicad_that_opens(None)


def test_a_board_goes_back_to_the_kicad_release_of_its_file() -> None:
    """L1-T3: the oldest release that reads the user's file; a KiCad 10 board is not cut down to 9."""
    assert answers.kicad_target_for(20221018) == "9.0"  # a KiCad 7 file: 9.0 is the oldest we write
    assert answers.kicad_target_for(20241229) == "9.0"
    assert answers.kicad_target_for(20250907) == "10.0"  # a 9.99 nightly's file: KiCad 9 can't read it
    assert answers.kicad_target_for(20260206) == "10.0"
    assert answers.kicad_target_for(20260207) == ""  # a nightly's: kept in the newest format
    assert answers.kicad_target_for(None) == ""


def test_a_save_is_a_new_kicad_project_that_still_finds_the_projects_libraries(tmp_path: Path) -> None:
    folder = project(tmp_path)
    before = hashes(tmp_path)
    saved = saving.save(tmp_path, BOARD, EXPORT, JOURNAL)
    assert saved.folder == "perfboard-out/mixer-1"
    out = tmp_path / saved.folder
    assert [file.name for file in saved.files] == [
        "mixer-1.kicad_pcb", "mixer-1.kicad_dru", "mixer-1.kicad_prl", "mixer-1.kicad_pro",
        "mixer-1.journal.jsonl", "fp-lib-table",
    ]  # fmt: skip
    assert sorted(path.name for path in out.iterdir()) == sorted(file.name for file in saved.files)
    assert (out / "mixer-1.kicad_pcb").read_bytes() == BOARD_FILE
    assert json.loads((out / "mixer-1.kicad_pro").read_bytes())["meta"]["filename"] == "mixer-1.kicad_pro"
    assert json.loads((out / "mixer-1.kicad_prl").read_bytes())["meta"]["filename"] == "mixer-1.kicad_prl"
    assert (out / "mixer-1.journal.jsonl").read_bytes() == SAVED_JOURNAL + b"\n"
    table = (out / "fp-lib-table").read_text()
    assert '"${KIPRJMOD}/../../mixer/mixer.pretty"' in table
    assert '"${KIPRJMOD}/../../mixer/old.pretty"' in table
    assert '"${KICAD9_FOOTPRINT_DIR}/R.pretty"' in table  # other paths as they were
    # The path KiCad will read: the save folder, then back to the user's library.
    library = (out / "../../mixer/mixer.pretty").resolve()
    assert library == (folder / "mixer.pretty").resolve() and library.is_dir()
    assert hashes(tmp_path) == before  # the user's files only read


def test_the_saved_journal_names_the_board_by_its_path_in_the_board_folder() -> None:
    """The engine writes the full path it opened; replay opens the board named on its command line and checks
    its load fingerprint, so the saved journal can name it by its path in the board folder."""
    assert b"/home/" not in SAVED_JOURNAL and b'"board_path":"mixer/mixer.kicad_pcb"' in SAVED_JOURNAL
    assert saving.journal_for_copy(JOURNAL, BOARD) == (SAVED_JOURNAL, True)
    others = json.loads(JOURNAL)
    others["journal"]["header"]["board_path"] = BOARD
    assert json.loads(SAVED_JOURNAL) == others  # every other field as it was
    for odd in (b'{"entries":[]}', b"not json", b'{"journal":{"header":{"board_path":7}}}', b"[]"):
        assert saving.journal_for_copy(odd, BOARD) == (odd, False)
    twice = JOURNAL.replace(
        b'"move R1', b'"board_path":"/home/someone/My \\"Boards\\"/mixer/mixer.kicad_pcb","x":"', 1
    )
    assert saving.journal_for_copy(twice, BOARD) == (
        twice,
        False,
    )  # the field's text found twice: not guessed


def test_a_journal_not_in_the_expected_form_is_kept_and_said(tmp_path: Path) -> None:
    saved = saving.save(tmp_path, "mixer.kicad_pcb", EXPORT, b'{"entries":[]}')
    assert (tmp_path / saved.folder / "mixer-1.journal.jsonl").read_bytes() == b'{"entries":[]}\n'
    journal = next(file for file in saved.files if file.name.endswith(".journal.jsonl"))
    assert journal.what.endswith("still names the board by its full path: not in the form expected)")


def test_a_second_save_gets_a_new_name_and_nothing_is_written_over(tmp_path: Path) -> None:
    project(tmp_path)
    assert saving.save(tmp_path, BOARD, EXPORT, JOURNAL).folder == "perfboard-out/mixer-1"
    assert saving.save(tmp_path, BOARD, EXPORT, JOURNAL).folder == "perfboard-out/mixer-2"
    out = tmp_path / saving.OUT_FOLDER
    (out / "mixer-1" / "mixer-1.kicad_pcb").write_bytes(b"the user's edit")
    (out / "mixer-7").write_text("a file the user put here")
    assert saving.save(tmp_path, BOARD, EXPORT, JOURNAL).folder == "perfboard-out/mixer-8"  # newest highest
    assert (out / "mixer-1" / "mixer-1.kicad_pcb").read_bytes() == b"the user's edit"
    assert (out / "mixer-7").read_text() == "a file the user put here"


def test_a_board_at_the_top_of_the_board_folder(tmp_path: Path) -> None:
    (tmp_path / "fp-lib-table").write_bytes(TABLE)
    saved = saving.save(tmp_path, "mixer.kicad_pcb", EXPORT, JOURNAL)
    assert '"${KIPRJMOD}/../../mixer.pretty"' in (tmp_path / saved.folder / "fp-lib-table").read_text()
    assert (
        saved.files[-1].what
        == "the project's footprint libraries, still read from the folder you gave perfboard"
    )
    project_file = next(file for file in saved.files if file.name.endswith(".kicad_pro"))
    assert project_file.what.endswith("KiCad's defaults, as no mixer.kicad_pro is beside the board")  # B481


def test_the_answer_says_whose_rules_the_project_holds(tmp_path: Path) -> None:
    """B481, as far as the adapter can tell: KiCad's defaults still read a rules file named like the board."""

    def rules() -> str:
        saved = saving.save(tmp_path, "mixer.kicad_pcb", EXPORT, JOURNAL)
        return next(file.what for file in saved.files if file.name.endswith(".kicad_pro"))

    (tmp_path / "mixer.kicad_dru").write_text("(version 1)\n")
    assert rules().endswith(
        "KiCad's defaults plus the rules in mixer.kicad_dru (no mixer.kicad_pro beside the board)"
    )
    (tmp_path / "mixer.kicad_pro").write_bytes(PROJECT)
    assert rules().endswith(
        "from the project beside the board, mixer.kicad_pro and the rules in mixer.kicad_dru"
    )


def test_a_library_table_that_cant_be_read_is_saved_as_it_is_and_said(tmp_path: Path) -> None:
    unreadable = TABLE[:-2]  # its last bracket missing
    (tmp_path / "fp-lib-table").write_bytes(unreadable)
    saved = saving.save(tmp_path, "mixer.kicad_pcb", EXPORT, JOURNAL)
    assert (tmp_path / saved.folder / "fp-lib-table").read_bytes() == unreadable
    assert (
        "could not be pointed back, and KiCad won't find the project's own libraries" in saved.files[-1].what
    )


def test_no_library_table_no_table_saved(tmp_path: Path) -> None:
    saved = saving.save(tmp_path, "mixer.kicad_pcb", EXPORT, JOURNAL)
    assert saving.LIBRARY_TABLE not in [file.name for file in saved.files]


@pytest.mark.skipif(os.geteuid() == 0, reason="root writes into read-only folders")
def test_a_read_only_board_folder_is_refused_with_what_to_do(tmp_path: Path) -> None:
    project(tmp_path)
    tmp_path.chmod(0o555)
    try:
        with pytest.raises(
            saving.SaveError, match="can't make perfboard-out/ at the top of the folder you gave perfboard"
        ) as raised:
            saving.save(tmp_path, BOARD, EXPORT, JOURNAL)
    finally:
        tmp_path.chmod(0o755)
    assert "read-only" in raised.value.hint
    assert not (tmp_path / saving.OUT_FOLDER).exists()


def test_another_failure_gives_its_reason_not_the_read_only_hint(tmp_path: Path) -> None:
    project(tmp_path)
    (tmp_path / saving.OUT_FOLDER).symlink_to(tmp_path / "gone")  # a link to nothing
    with pytest.raises(saving.SaveError, match=r"can't make perfboard-out/.*File exists") as raised:
        saving.save(tmp_path, BOARD, EXPORT, JOURNAL)
    assert "tell the user the reason" in raised.value.hint
    assert not (tmp_path / "gone").exists()


def test_nothing_is_written_outside_the_board_folder(tmp_path: Path) -> None:
    root, elsewhere = tmp_path / "root", tmp_path / "elsewhere"
    project(root)
    elsewhere.mkdir()
    (root / saving.OUT_FOLDER).symlink_to(elsewhere)
    with pytest.raises(saving.SaveError, match="leads outside it"):
        saving.save(root, BOARD, EXPORT, JOURNAL)
    assert not any(elsewhere.iterdir())


def test_a_file_named_like_the_out_folder_is_refused(tmp_path: Path) -> None:
    project(tmp_path)
    (tmp_path / saving.OUT_FOLDER).write_text("the user's")
    with pytest.raises(saving.SaveError, match="can't make perfboard-out/"):
        saving.save(tmp_path, BOARD, EXPORT, JOURNAL)
    assert (tmp_path / saving.OUT_FOLDER).read_text() == "the user's"


def test_a_failed_write_leaves_no_half_save(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    project(tmp_path)
    write_new = saving._write_new
    made: list[str] = []

    def disk_full_at_the_third(path: Path, data: bytes) -> None:
        if len(made) == 2:
            path.write_bytes(data[:1])  # a part was written before the disk filled
            raise OSError(errno.ENOSPC, os.strerror(errno.ENOSPC))
        write_new(path, data)
        made.append(path.name)

    monkeypatch.setattr(saving, "_write_new", disk_full_at_the_third)
    with pytest.raises(
        saving.SaveError, match=r"can't write mixer-1/mixer-1\.kicad_prl: No space left"
    ) as raised:
        saving.save(tmp_path, BOARD, EXPORT, JOURNAL)
    assert "tell the user the reason" in raised.value.hint
    assert not any((tmp_path / saving.OUT_FOLDER).iterdir())


def test_a_file_already_in_the_chosen_folder_is_never_written_over(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    project(tmp_path)
    folder = tmp_path / saving.OUT_FOLDER / "mixer-1"
    folder.mkdir(parents=True)
    (folder / "mixer-1.kicad_prl").write_text("the user's")
    monkeypatch.setattr(saving, "_new_folder", lambda out, stem: folder)
    with pytest.raises(saving.SaveError, match=r"can't write mixer-1/mixer-1\.kicad_prl: File exists"):
        saving.save(tmp_path, BOARD, EXPORT, JOURNAL)
    assert [path.name for path in folder.iterdir()] == ["mixer-1.kicad_prl"]
    assert (folder / "mixer-1.kicad_prl").read_text() == "the user's"


def test_a_folder_made_between_the_listing_and_the_mkdir_is_skipped(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    project(tmp_path)
    taken = tmp_path / saving.OUT_FOLDER / "mixer-1"
    taken.mkdir(parents=True)
    monkeypatch.setattr(saving, "_highest", lambda out, stem: 0)  # it was listed before mixer-1 appeared
    assert saving.save(tmp_path, BOARD, EXPORT, JOURNAL).folder == "perfboard-out/mixer-2"
    assert not any(taken.iterdir())


@pytest.mark.parametrize(
    "name", ["/tmp/x.txt", "../mixer.kicad_dru", "sub/mixer.txt", "other.kicad_pro", ".."]
)
def test_an_exported_name_that_is_not_the_boards_is_refused(tmp_path: Path, name: str) -> None:
    project(tmp_path)
    with pytest.raises(saving.SaveError, match="a file name that is not the board's") as raised:
        saving.save(tmp_path, BOARD, {**EXPORT, name: b"x"}, JOURNAL)
    assert "won't write" in raised.value.hint
    assert not (tmp_path / saving.OUT_FOLDER).exists()


def test_an_export_without_the_board_is_refused_with_its_own_hint(tmp_path: Path) -> None:
    project(tmp_path)
    with pytest.raises(saving.SaveError, match=r"no mixer\.kicad_pcb") as raised:
        saving.save(tmp_path, BOARD, {"mixer.kicad_pro": PROJECT}, JOURNAL)
    assert "try once more" in raised.value.hint
    assert not (tmp_path / saving.OUT_FOLDER).exists()


# What KiCad's downgrade gives for KiCad 9.0 (L1-T3): the board and its project, no view settings.
FOR_KICAD9 = {
    "mixer.kicad_pcb": BOARD_FILE.replace(str(OURS).encode(), b"20241229"),
    "mixer.kicad_pro": PROJECT,
}
WRITTEN = pb.KicadDowngrade(
    target="KiCad 9.0", file_version=20241229, outcome=pb.KicadDowngrade.OUTCOME_WRITTEN, files=FOR_KICAD9
)
BARCODES = pb.DowngradeChange(
    kind=pb.DowngradeChange.KIND_APPROXIMATE, feature="Barcodes", detail="Converted to polygons.", count=2
)
REFUSED = pb.KicadDowngrade(
    target="KiCad 9.0",
    file_version=20241229,
    outcome=pb.KicadDowngrade.OUTCOME_REFUSED_LOSS,
    changes=[BARCODES],
    reason="Export would lose data: ask again accepting the loss (KiCad's --force) to export anyway.",
)


class FakeEngine:
    """The engine calls a session with save_board makes: one part, R1; each change committed."""

    def __init__(self, address: str) -> None:
        self.exported = dict(EXPORT)
        self.downgrade = WRITTEN
        self.targets: list[str] = []
        self.accepted: list[bool] = []
        self.too_big_from = 10**9  # bytes: a message over this is refused as the engine refuses it
        self.revision = 0
        self.cleared: list[bool] = []

    async def open_session(self, board: Path) -> pb.SessionInfo:
        return pb.SessionInfo(session_id="s", main_branch_id="main")

    async def close_session(self, session_id: str) -> None:
        pass

    async def close(self) -> None:
        pass

    async def query(self, request: pb.QueryRequest) -> pb.QueryResponse:
        view: dict[str, Any] = {"footprints": [{"ref": "R1", "at": [10, 20], "rot": 0}]}
        return pb.QueryResponse(summary="1 part", items_json=json.dumps(view).encode())

    async def apply(self, transaction: pb.Transaction) -> pb.ApplyResult:
        self.revision += 1
        return pb.ApplyResult(committed=True, new_revision=self.revision)

    async def run_drc(self, branch: pb.BranchRef, max_findings_per_type: int = 0) -> pb.CheckReport:
        return pb.CheckReport()  # open_board's full DRC (B609)

    async def route(self, job: pb.RouteJob) -> AsyncIterator[pb.JobEvent]:
        self.revision += 1
        self.cleared.append(job.clear_existing)
        yield pb.JobEvent(
            done=pb.JobDone(apply_result=pb.ApplyResult(committed=True, new_revision=self.revision))
        )

    async def journal(self, session_id: str) -> bytes:
        return JOURNAL

    async def export_kicad(
        self, branch: pb.BranchRef, kicad_target: str = "", accept_loss: bool = False
    ) -> pb.ExportResponse:
        self.targets.append(kicad_target)
        self.accepted.append(accept_loss)
        response = pb.ExportResponse(files=self.exported)
        if kicad_target:
            response.downgrade.CopyFrom(self.downgrade)
            if accept_loss and self.downgrade.outcome == pb.KicadDowngrade.OUTCOME_REFUSED_LOSS:
                response.downgrade.CopyFrom(WRITTEN)
                response.downgrade.changes.extend(self.downgrade.changes)
        if response.ByteSize() > self.too_big_from:
            raise EngineError("EXPORT_TOO_BIG", f"the files are {response.ByteSize()} bytes, over the limit")
        return response


@pytest.fixture
def bench(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Workbench:
    monkeypatch.setattr(tools, "Engine", FakeEngine)
    project(tmp_path)
    return Workbench(tmp_path, Path("no-engine"), "fake")


async def test_the_answer_says_where_the_files_are_and_which_kicad_opens_the_board(
    bench: Workbench, tmp_path: Path
) -> None:
    server = build_server(bench, "full")
    await bench.open_board(BOARD)
    with pytest.raises(
        ToolError, match=r"nothing to save: no change since mixer/mixer\.kicad_pcb was opened"
    ):
        await server.call_tool("save_board", {})
    await bench.move_parts([Move(part="R1", x_mm=12)], "")
    answer = await bench.save_board()
    assert answer.startswith(
        f"saved revision 1 of {BOARD} into perfboard-out/mixer-1/, a new folder at the top of the folder you "
        "gave perfboard, next to mixer/ (not inside it); nothing written over:\n"
        "- mixer-1.kicad_pcb: the board as it is now\n"
    )
    assert "- mixer-1.journal.jsonl: every change of this session" in answer
    assert "- fp-lib-table: the project's footprint libraries, still read from mixer/" in answer
    assert "the rules this session checked against, from the project beside the board, mixer/mixer" in answer
    assert (
        "3D models and a drawing sheet named by a path in the project's folder are not pointed back" in answer
    )
    assert f"{tmp_path.name}/" not in answer  # B721: the folder as the user sees it, not by its own name
    assert "The folder holds no schematic, so KiCad's DRC there cannot compare the board with one." in answer
    # L1-T3: the user's file is a KiCad 9 one, so the board and project go back as KiCad 9 files, alone.
    assert (
        "Saved for KiCad 9.0 by KiCad's own downgrade (file 20241229), the release of the board the user "
        "gave (the user's board file is version 20241229). Nothing was approximated or left out." in answer
    )
    assert "Opens in: mixer-1.kicad_pcb: KiCad 9.0 or newer." in answer
    assert "Next: tell the user the folder" in answer
    assert len(answer.encode()) <= answers.MAX_ANSWER_BYTES
    out = tmp_path / saving.OUT_FOLDER / "mixer-1"
    assert sorted(path.name for path in out.iterdir()) == [
        "fp-lib-table", "mixer-1.journal.jsonl", "mixer-1.kicad_pcb", "mixer-1.kicad_pro",
    ]  # fmt: skip
    assert answers.board_file_version((out / "mixer-1.kicad_pcb").read_bytes()) == 20241229
    assert "perfboard-out/mixer-2/" in await bench.save_board()


async def test_a_board_kicad_would_cut_down_is_saved_in_the_newest_format_and_says_what(
    bench: Workbench, tmp_path: Path
) -> None:
    """L1-T3: nothing forced in silence. The engine refused KiCad 9.0 (barcodes would become polygons), so
    the newest files are saved, and the answer names the loss and the KiCad that opens them."""
    await bench.open_board(BOARD)
    engine = bench._engine
    assert isinstance(engine, FakeEngine)
    engine.downgrade = REFUSED
    await bench.move_parts([Move(part="R1", x_mm=12)], "")
    answer = await bench.save_board()
    assert engine.targets == ["9.0"]
    assert (
        "KiCad 9.0 can't hold this board as it is (the user's board file is version 20241229): Barcodes (2, "
        "approximated: Converted to polygons). So it is saved in the newest format only" in answer
    )
    assert "nothing was forced" in answer and REFUSED.reason in answer
    assert "Barcodes (2, approximated: Converted to polygons)" in answer  # KiCad's note, exactly
    assert "only if they say yes, call save_board again with accept_loss true" in answer
    assert f"Opens in: mixer-1.kicad_pcb: {answers.kicad_that_opens(OURS)}." in answer
    out = tmp_path / saving.OUT_FOLDER / "mixer-1"
    assert (out / "mixer-1.kicad_pcb").read_bytes() == BOARD_FILE
    assert (out / "mixer-1.kicad_prl").is_file()  # the newest export, whole


async def test_a_nightly_board_is_kept_in_the_newest_format(bench: Workbench, tmp_path: Path) -> None:
    """L1-T3: a board file newer than every KiCad release goes back as it came, in our newest format."""
    (tmp_path / BOARD).write_bytes(BOARD_FILE)
    await bench.open_board(BOARD)
    engine = bench._engine
    assert isinstance(engine, FakeEngine)
    await bench.move_parts([Move(part="R1", x_mm=12)], "")
    answer = await bench.save_board()
    assert engine.targets == [""]
    assert (
        "Kept in the newest format only: the user's board file is version 20261031, newer than every"
        in answer
    )
    assert f"Opens in: mixer-1.kicad_pcb: {answers.kicad_that_opens(OURS)}." in answer


def test_the_engines_report_is_said_in_one_line_and_capped() -> None:
    changes = [
        pb.DowngradeChange(kind=kind, feature=f"F{n}", count=n)
        for n, kind in enumerate(
            [pb.DowngradeChange.KIND_LEAVE_OUT, pb.DowngradeChange.KIND_BLOCK]
            + [pb.DowngradeChange.KIND_APPROXIMATE] * 6
        )
    ]
    line = answers.downgrade_changes(changes)
    assert line.startswith("F0 (0, left out); F1 (1, not possible at all); F2 (2, approximated)")
    assert line.endswith("; and 2 more kinds")


@pytest.mark.skipif(os.geteuid() == 0, reason="root writes into read-only folders")
async def test_a_folder_that_cant_be_written_is_a_tool_error_with_what_to_do(
    bench: Workbench, tmp_path: Path
) -> None:
    server = build_server(bench, "full")
    await bench.open_board(BOARD)
    await bench.move_parts([Move(part="R1", turn_deg=90)], "")
    tmp_path.chmod(0o555)
    try:
        with pytest.raises(
            ToolError, match=r"SAVE_FAILED: nothing saved: can't make perfboard-out/.*read-only"
        ):
            await server.call_tool("save_board", {})
    finally:
        tmp_path.chmod(0o755)


async def test_save_board_is_in_the_full_sets_only() -> None:
    bench = Workbench(Path("."), Path("no-engine"), None)
    sets: tuple[tuple[ToolSet, int], ...] = (("full", 24), ("full-no-playbook", 23))
    for tool_set, count in sets:
        server = build_server(bench, tool_set)
        names = {tool.name for tool in await server.list_tools()}
        assert "save_board" in names and len(names) == count
        assert "save_board writes it into perfboard-out/" in (server.instructions or "")
    plain = build_server(bench, "plain")
    assert "save_board" not in {tool.name for tool in await plain.list_tools()}
    assert "save_board" not in (plain.instructions or "")
    with pytest.raises(ToolError, match="NO_BOARD"):
        await build_server(bench, "full").call_tool("save_board", {})
    unsaved = build_server(bench, "full", save=False)  # the head-to-head's runs (--no-save)
    assert "save_board" not in {tool.name for tool in await unsaved.list_tools()}
    assert len(await unsaved.list_tools()) == 22 and "save_board" not in (unsaved.instructions or "")


async def test_a_save_into_perfboards_own_third_party_is_refused(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """B482: the default board root is KiCad's demo boards in the submodule, which is never written. The test
    stands a folder of its own in for it, so a broken refusal can't write into the real submodule."""
    never = tmp_path / "third_party"
    monkeypatch.setattr(tools, "_NEVER_WRITTEN", never.resolve())
    monkeypatch.setattr(tools, "Engine", FakeEngine)
    project(never / "demos")
    bench = Workbench(never / "demos", Path("no-engine"), "fake")
    await bench.open_board(BOARD)
    await bench.move_parts([Move(part="R1", x_mm=12)], "")
    with pytest.raises(ValueError, match="inside perfboard's own third_party/"):
        await bench.save_board()
    assert not (never / "demos" / saving.OUT_FOLDER).exists()


async def test_with_the_users_yes_the_copy_for_their_kicad_lists_every_loss(
    bench: Workbench, tmp_path: Path
) -> None:
    """B489: after an answer named the losses and the user said yes, accept_loss writes the copy for their
    KiCad, and the answer lists what was lost."""
    await bench.open_board(BOARD)
    engine = bench._engine
    assert isinstance(engine, FakeEngine)
    engine.downgrade = REFUSED
    await bench.move_parts([Move(part="R1", x_mm=12)], "")
    assert "accept_loss true" in await bench.save_board()
    answer = await bench.save_board(accept_loss=True)
    assert engine.accepted == [False, True]
    assert (
        "Saved for KiCad 9.0 by KiCad's own downgrade (file 20241229), the release of the board the user "
        "gave (the user's board file is version 20241229). With the losses the user accepted: Barcodes (2, "
        "approximated: Converted to polygons)." in answer
    )
    assert "Opens in: mixer-2.kicad_pcb: KiCad 9.0 or newer." in answer
    out = tmp_path / saving.OUT_FOLDER / "mixer-2"
    assert answers.board_file_version((out / "mixer-2.kicad_pcb").read_bytes()) == 20241229


async def test_accept_loss_is_refused_for_a_board_that_goes_back_in_the_newest_format(
    bench: Workbench, tmp_path: Path
) -> None:
    (tmp_path / BOARD).write_bytes(BOARD_FILE)
    await bench.open_board(BOARD)
    await bench.move_parts([Move(part="R1", x_mm=12)], "")
    with pytest.raises(ValueError, match="accept_loss is for a copy for an older KiCad"):
        await bench.save_board(accept_loss=True)
    assert not (tmp_path / saving.OUT_FOLDER).exists()


async def test_what_kicad_9_lacks_and_was_off_is_said_as_a_note(bench: Workbench) -> None:
    """B487: the engine's note (vias with protection "off", which KiCad 9.0 doesn't have) is in the answer."""
    await bench.open_board(BOARD)
    engine = bench._engine
    assert isinstance(engine, FakeEngine)
    engine.downgrade = pb.KicadDowngrade()
    engine.downgrade.CopyFrom(WRITTEN)
    engine.downgrade.notes.append(
        "Not a loss: KiCad 9.0 has no via protection; 410 vias had it switched off."
    )
    await bench.move_parts([Move(part="R1", x_mm=12)], "")
    answer = await bench.save_board()
    assert (
        "Nothing was approximated or left out. Not a loss: KiCad 9.0 has no via protection; 410 vias"
        in answer
    )


async def test_a_board_too_big_for_both_formats_goes_in_the_newest_alone(bench: Workbench) -> None:
    """B488: the engine refuses an answer over its message limit; the newest format alone still fits."""
    await bench.open_board(BOARD)
    engine = bench._engine
    assert isinstance(engine, FakeEngine)
    engine.too_big_from = pb.ExportResponse(files=engine.exported).ByteSize()
    await bench.move_parts([Move(part="R1", x_mm=12)], "")
    answer = await bench.save_board()
    assert engine.targets == ["9.0", ""]
    assert (
        "Kept in the newest format only: a copy for KiCad 9.0 beside it is too big for one answer" in answer
    )
    engine.too_big_from = 1  # even the newest format alone
    with pytest.raises(EngineError, match="SAVE_FAILED: nothing saved: the board's files are too big"):
        await bench.save_board()


async def test_a_session_whose_route_cleared_the_tracks_promises_the_replay(
    bench: Workbench, tmp_path: Path
) -> None:
    """L1-F1 (B491): a journal with a route that cleared the board's tracks replays now (the engine's
    ClearedRouteReplayTest, smoke's step 9b), so its line says "rebuilds it" as any other does."""
    await bench.open_board(BOARD)
    await bench.move_parts([Move(part="R1", x_mm=12)], "")
    assert "rebuilds it" in await bench.save_board()
    await bench.route_board("keep", 0, "", _no_progress)
    assert "rebuilds it" in await bench.save_board()
    await bench.route_board("clear", 0, "", _no_progress)
    engine = bench._engine
    assert isinstance(engine, FakeEngine) and engine.cleared == [False, True]
    answer = await bench.save_board()
    assert "`perfboard-engine replay <the board> <this file>` rebuilds it" in answer
    assert "may not rebuild" not in answer


async def test_the_tool_tells_the_ai_to_ask_before_accepting_a_loss() -> None:
    server = build_server(Workbench(Path("."), Path("no-engine"), None), "full")
    tool = next(tool for tool in await server.list_tools() if tool.name == "save_board")
    assert "never set it on your own" in json.dumps(tool.input_schema)
    assert "Ask the user before saving again with" in " ".join((tool.description or "").split())


async def _no_progress(value: float, total: float, stage: str) -> None:
    """Route progress: not looked at."""


async def test_a_kicad_8_board_is_saved_for_kicad_9_and_the_answer_says_their_kicad_cant_open_it(
    bench: Workbench, tmp_path: Path
) -> None:
    (tmp_path / BOARD).write_bytes(BOARD_FILE.replace(str(OURS).encode(), b"20221018"))
    await bench.open_board(BOARD)
    await bench.move_parts([Move(part="R1", x_mm=12)], "")
    answer = await bench.save_board()
    assert (
        "Saved for KiCad 9.0 by KiCad's own downgrade (file 20241229). The user's file is from KiCad 8 or "
        "older (version 20221018); the oldest KiCad perfboard can write for is 9.0, so their KiCad can't "
        "open this copy: they need KiCad 9.0 or newer. Nothing was approximated or left out." in answer
    )
    assert "the release of the board the user gave" not in answer


async def test_accept_loss_needs_the_refusal_of_this_revision(bench: Workbench) -> None:
    """B489: accept_loss is no blanket yes: only after an answer named the losses of this very revision."""
    await bench.open_board(BOARD)
    engine = bench._engine
    assert isinstance(engine, FakeEngine)
    engine.downgrade = REFUSED
    await bench.move_parts([Move(part="R1", x_mm=12)], "")
    with pytest.raises(ValueError, match="save without it first"):
        await bench.save_board(accept_loss=True)
    await bench.save_board()  # names the losses
    await bench.move_parts([Move(part="R1", x_mm=13)], "")  # a new revision: the yes was for the old one
    with pytest.raises(ValueError, match="named the losses of this revision"):
        await bench.save_board(accept_loss=True)


async def test_losses_other_than_the_accepted_ones_are_refused_again(
    bench: Workbench, tmp_path: Path
) -> None:
    await bench.open_board(BOARD)
    engine = bench._engine
    assert isinstance(engine, FakeEngine)
    engine.downgrade = REFUSED
    await bench.move_parts([Move(part="R1", x_mm=12)], "")
    await bench.save_board()
    more = pb.KicadDowngrade()
    more.CopyFrom(REFUSED)
    more.changes.add(kind=pb.DowngradeChange.KIND_LEAVE_OUT, feature="Net chains", count=1)
    engine.downgrade = more  # the losses changed between the answer and the yes
    answer = await bench.save_board(accept_loss=True)
    assert "These are not the losses the user accepted" in answer and "Net chains (1, left out)" in answer
    out = tmp_path / saving.OUT_FOLDER / "mixer-2"
    assert (out / "mixer-2.kicad_pcb").read_bytes() == BOARD_FILE  # the newest format: nothing accepted


def test_a_custom_rule_kicad_keeps_as_a_comment_is_said_plainly() -> None:
    rule = pb.DowngradeChange(
        kind=pb.DowngradeChange.KIND_LEAVE_OUT, feature="Custom DRC rule 'pour_holes'", count=1
    )
    refused = pb.KicadDowngrade(
        target="KiCad 9.0", outcome=pb.KicadDowngrade.OUTCOME_REFUSED_LOSS, changes=[rule], reason="x"
    )
    line = answers.for_users_kicad(20241229, "9.0", refused)
    assert "perfboard's DRC checked those custom rules, but the user's KiCad will not" in line
    assert "will not" not in answers.for_users_kicad(20241229, "9.0", WRITTEN)


def test_an_engine_that_gave_no_downgrade_is_not_said_to_refuse() -> None:
    line = answers.for_users_kicad(20241229, "9.0", pb.KicadDowngrade())
    assert (
        line == "Kept in the newest format only: the engine did not answer for KiCad 9.0 (an older engine?)."
    )


async def test_open_runs_a_full_drc_and_says_what_it_found(bench: Workbench) -> None:
    """B609 (M5-T11): the open runs one full DRC, so the first move has a base, and says its counts."""
    text = await bench.open_board(BOARD)
    assert "full DRC at open: 0 errors, 0 warnings (check_drc lists them)" in text


async def test_an_open_whose_full_drc_fails_still_opens_with_no_base(
    bench: Workbench, monkeypatch: pytest.MonkeyPatch
) -> None:
    """B609 (M5-T11): a full DRC that fails at open leaves the board open, as before it ran (no base), and the
    answer says why the first move can't say what it made new."""

    async def failing(
        self: FakeEngine, branch: pb.BranchRef, max_findings_per_type: int = 0
    ) -> pb.CheckReport:
        raise EngineError("DRC_FAILED", "KiCad stopped part-way")

    monkeypatch.setattr(FakeEngine, "run_drc", failing)
    text = await bench.open_board(BOARD)
    assert text.startswith(f"opened {BOARD}")
    assert "the full DRC at open failed (DRC_FAILED)" in text
    assert "run check_drc with no parts once" in text
