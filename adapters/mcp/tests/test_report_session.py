"""L1-T7's "done when", the machine half: a scripted MCP session over stdio (open multichannel, move a part,
undo it, route it, `bug_report`) makes a zip; the zip is unpacked into a fresh folder, and
`perfboard-engine replay` on what it holds gives `"fingerprint_match":true`. The same session's report with no
board holds no board. The user's own files are only read, nothing of this machine is in the zip (but what the
user's board itself holds), and a second report gets a new name.

The same on a second board that has a custom rules file (`tests/boards/custom-rules/`: its `.kicad_dru` goes
in the zip and the replay reads it), since the first has none."""

from __future__ import annotations

import getpass
import hashlib
import os
import shutil
import socket
import subprocess
import zipfile
from pathlib import Path

import pytest
from mcp import Client
from mcp.client.stdio import StdioServerParameters
from test_session import Session

from perfboard_mcp.engine import default_engine_binary, repo_root
from perfboard_mcp.saving import OUT_FOLDER

RUN = str(Path(__file__).resolve().parents[1] / "run.sh")
DEMO = repo_root() / "third_party" / "kicad" / "demos" / "multichannel"
# The engineer's board and its project (the same one test_save_session routes: its cleared route replays).
BOARD = "multichannel/multichannel_mixer.kicad_pcb"
# A small board with a project and a custom rules file.
RULES_DEMO = repo_root() / "tests" / "boards" / "custom-rules"
RULES_BOARD = "custom-rules/custom-rules.kicad_pcb"
# Facts of this machine that must not be in a file perfboard writes: home folders, temp folders, the build,
# the engine's data and scratch folders, the machine's name and the user's.
MACHINE_PATHS = (
    "/home/", "/tmp/", "build/Release", ".local/share/perfboard", "perfboard/engine/export",
    socket.gethostname(), getpass.getuser(),
)  # fmt: skip
# Where the check writes what the reviewer reads (the machine run sets it; else the test's folder).
REPORT_VARIABLE = "PERFBOARD_REPORT_CHECK"

pytestmark = [pytest.mark.engine, pytest.mark.anyio]


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


def hashes(root: Path) -> dict[str, str]:
    """Every file under `root` but perfboard-out/, by its sha256."""
    return {
        path.relative_to(root).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
        for path in sorted(root.rglob("*"))
        if path.is_file() and OUT_FOLDER not in path.relative_to(root).parts
    }


def listing(archive: zipfile.ZipFile) -> list[str]:
    return [f"{info.file_size:>10}  {info.filename}" for info in archive.infolist()]


def replay(board: Path, journal: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [str(default_engine_binary()), "replay", str(board), str(journal)],
        capture_output=True, text=True, check=False, stdin=subprocess.DEVNULL,
    )  # fmt: skip


async def test_the_zip_from_a_scripted_session_replays_on_a_fresh_folder(tmp_path: Path) -> None:
    root = tmp_path / "boards"
    shutil.copytree(DEMO, root / "multichannel")
    before = hashes(root)
    async with Client(StdioServerParameters(command=RUN, args=["--board-root", str(root)])) as client:
        session = Session(client)
        await session.ok("open_board", {"board": BOARD})
        await session.ok("move_parts", {"moves": [{"part": "R1", "turn_deg": 90}]})
        await session.ok("undo", {})  # an undo is a journal entry too: the answer counts it
        await session.ok("route_board", {"existing_tracks": "clear"})
        answer = await session.text("bug_report", {})
        no_board = await session.text("bug_report", {"include_board": False})
    where = "a new file in perfboard-out/ at the top of the folder you gave perfboard ("
    assert f"bug report made: {OUT_FOLDER}/report-1.zip, {where}" in answer
    assert f"bug report made: {OUT_FOLDER}/report-2.zip, {where}" in no_board
    assert "every entry of this session (3 entries: moves, routes, refills and undos)" in answer
    assert hashes(root) == before  # the user's files only read
    assert sorted(path.name for path in (root / OUT_FOLDER).iterdir()) == ["report-1.zip", "report-2.zip"]

    # The zip, unpacked into a fresh folder: what its readers have.
    fresh = tmp_path / "fresh"
    with zipfile.ZipFile(root / OUT_FOLDER / "report-1.zip") as archive:
        assert archive.testzip() is None
        entries = listing(archive)
        archive.extractall(fresh)
        held = {info.filename: archive.read(info) for info in archive.infolist()}
    assert sorted(held) == [f"report-1/{name}" for name in sorted(
        ["README.txt", "versions.txt", "journal.jsonl", "board/board.kicad_pcb", "board/board.kicad_pro"]
    )]  # fmt: skip
    leaks = [
        f"{name}: {path}"
        for name, data in held.items()
        if not name.startswith("report-1/board/")  # the user's own board: copied as it is
        for path in MACHINE_PATHS
        if path.encode() in data
    ]
    assert not leaks, leaks
    result = replay(fresh / "report-1/board/board.kicad_pcb", fresh / "report-1/journal.jsonl")
    assert result.returncode == 0 and '"fingerprint_match":true' in result.stdout, (
        result.stdout + result.stderr
    )
    assert '"entries_replayed":3' in result.stdout  # the move, the undo and the route

    # The report with no board: no board in it, and the answer says what that loses.
    with zipfile.ZipFile(root / OUT_FOLDER / "report-2.zip") as archive:
        small = listing(archive)
        assert sorted(info.filename for info in archive.infolist()) == [
            "report-2/README.txt", "report-2/journal.jsonl", "report-2/versions.txt",
        ]  # fmt: skip
        assert b"(kicad_pcb" not in b"".join(archive.read(info) for info in archive.infolist())
    assert "this zip holds no board file" in no_board and "they can't replay it" in no_board

    report = Path(os.environ.get(REPORT_VARIABLE) or tmp_path / "report-check.md")
    zip_bytes = (root / OUT_FOLDER / "report-1.zip").stat().st_size
    lines = [
        "# bug_report's check (L1-T7)", "",
        "The report's answer (with the board):", "```", answer, "```", "",
        "The zip's entries, size before packing then name:", "```", *entries, "```", "",
        f"The zip is {zip_bytes} bytes.", "",
        "The report with no board, its entries:", "```", *small, "```", "",
        f"Machine facts in the files perfboard wrote ({', '.join(MACHINE_PATHS)}): none", "",
        f"`perfboard-engine replay` on the unpacked zip (exit {result.returncode}):", "```",
        result.stdout.strip() or result.stderr.strip(), "```",
    ]  # fmt: skip
    report.write_text("\n".join(lines) + "\n")


async def test_the_zip_of_a_board_with_a_rules_file_replays_with_it(tmp_path: Path) -> None:
    """The second board: a project and a custom rules file beside it. The zip holds both, as they were, and
    the replay of the unpacked zip matches."""
    root = tmp_path / "boards"
    shutil.copytree(RULES_DEMO, root / "custom-rules")
    before = hashes(root)
    async with Client(StdioServerParameters(command=RUN, args=["--board-root", str(root)])) as client:
        session = Session(client)
        await session.ok("open_board", {"board": RULES_BOARD})
        await session.ok("move_parts", {"moves": [{"part": "R1", "turn_deg": 90}]})
        await session.ok("undo", {})
        await session.ok("move_parts", {"moves": [{"part": "R3", "turn_deg": 90}]})
        answer = await session.text("bug_report", {})
    assert hashes(root) == before
    fresh = tmp_path / "fresh"
    with zipfile.ZipFile(root / OUT_FOLDER / "report-1.zip") as archive:
        archive.extractall(fresh)
        held = {info.filename: archive.read(info) for info in archive.infolist()}
        entries = listing(archive)
    top = "report-1/board/board"
    for suffix in (".kicad_pcb", ".kicad_pro", ".kicad_dru"):
        assert held[f"{top}{suffix}"] == (RULES_DEMO / f"custom-rules{suffix}").read_bytes()
    assert "- report-1/board/board.kicad_dru (" in answer and "its custom design rules" in answer
    result = replay(fresh / f"{top}.kicad_pcb", fresh / "report-1/journal.jsonl")
    assert result.returncode == 0 and '"fingerprint_match":true' in result.stdout, (
        result.stdout + result.stderr
    )
    assert '"entries_replayed":3' in result.stdout
    report = (
        Path(os.environ.get(REPORT_VARIABLE, "")).with_name("rules-check.md")
        if os.environ.get(REPORT_VARIABLE)
        else tmp_path / "rules-check.md"
    )
    lines = [
        "# bug_report's check on a board with a rules file (L1-T7)", "",
        "The zip's entries, size before packing then name:", "```", *entries, "```", "",
        f"`perfboard-engine replay` on the unpacked zip (exit {result.returncode}):", "```",
        result.stdout.strip() or result.stderr.strip(), "```",
    ]  # fmt: skip
    report.write_text("\n".join(lines) + "\n")
