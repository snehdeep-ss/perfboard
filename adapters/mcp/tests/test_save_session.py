"""L1-T2's "done when", the machine half: a scripted MCP session over stdio routes multichannel and saves
it twice with save_board; the saved board opens in kicad-cli built from our pinned KiCad with the same DRC
counts, type by type, as the session's own full DRC; the second save gets a new name; the board folder is
unchanged but for the new files under perfboard-out/. Since L1-T3 the saved board is a KiCad 9 file (the
demo's own version, through KiCad's downgrade in the engine), so the counts also show the round trip. Since
L1-F1 (B491) KiCad's unrouted copy too: routed from an empty board, saved, and its saved journal replays.

Needs the built engine and our pinned kicad-cli (with _pcbnew.kiface): `pytest -m kicad_cli`, which
scripts/smoke.sh runs after building both. The board folder is a copy of KiCad's demo, so nothing is written
under third_party/.
"""

from __future__ import annotations

import getpass
import hashlib
import os
import re
import shutil
import socket
import subprocess
from collections import Counter
from pathlib import Path

import pytest
from mcp import Client
from mcp.client.stdio import StdioServerParameters
from test_session import Session

from d1demo.kicad_check import KICAD_CLI, kicad_cli_counts
from perfboard_mcp.engine import default_engine_binary, repo_root
from perfboard_mcp.saving import OUT_FOLDER

RUN = str(Path(__file__).resolve().parents[1] / "run.sh")
DEMO = repo_root() / "third_party" / "kicad" / "demos" / "multichannel"
# The engineer's board and its own project (L1-T3: a KiCad 9 file, so the save is a KiCad 9 file).
BOARD = "multichannel/multichannel_mixer.kicad_pcb"
SAVED = "multichannel_mixer"
# KiCad's unrouted copy (L1-F1, B491): four vias of `vbias` stand on it with no track, where a cleared route's
# pour is GND; before L1-F1 the journal of such a route didn't replay.
UNROUTED = "multichannel/multichannel_mixer-unrouted.kicad_pcb"
UNROUTED_SAVED = "multichannel_mixer-unrouted"
# Facts of this machine that must not be in a saved file: home folders, temp folders, the build, the engine's
# data folder and its scratch folder for exports (src/perfboard/kicad/ScratchFolder.cpp), the machine's name
# and the user's.
MACHINE_PATHS = (
    "/home/", "/tmp/", "build/Release", ".local/share/perfboard", "perfboard/engine/export",
    "perfboard/engine/downgrade",
    socket.gethostname(), getpass.getuser(),
)  # fmt: skip
# Where the check writes what the reviewer reads (scripts/smoke.sh step 9b sets it; else the test's folder).
REPORT_VARIABLE = "PERFBOARD_SAVE_REPORT"

pytestmark = [pytest.mark.engine, pytest.mark.kicad_cli, pytest.mark.anyio]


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


def drc_counts(answer: str) -> dict[str, int]:
    """check_drc's answer as counts by type, errors and warnings together, the findings the project excludes
    added in (kicad-cli's --severity-exclusions counts them too), and the parts whose library is in no table
    counted as lib_footprint_issues: kicad-cli's finding for such a part, "not checked" for our engine (the
    rule of scripts/drc-crosscheck.sh). multichannel's parts come from KiCad's own libraries, which its
    project table doesn't name."""
    counts = Counter[str]()
    for kind, count in re.findall(r"^- (\S+): (\d+)(?: or more)? \((?:error|warning)\)$", answer, re.M):
        counts[kind] += int(count)
    excluded = re.search(r"^excluded by the board's own project \([^)]*\): (.*)$", answer, re.M)
    for item in excluded.group(1).split(", ") if excluded else []:
        kind, count = item.rsplit(" ", 1)
        counts[kind] += int(count)
    unchecked = re.search(r"^parts not compared with their footprint library \([^)]*\): (.*)$", answer, re.M)
    if unchecked:
        assert "more)" not in unchecked.group(1), "the list of libraries not checked was cut"
        counts["lib_footprint_issues"] += sum(int(n) for n in re.findall(r" (\d+) \(", unchecked.group(1)))
    return dict(sorted(counts.items()))


def count_table(ours: dict[str, int], theirs: dict[str, int]) -> list[str]:
    """Both counts by type, one row each, marked where they differ."""
    rows = ["| type | ours (check_drc) | kicad-cli | same |", "|---|---|---|---|"]
    for kind in sorted(set(ours) | set(theirs)):
        mine, cli = ours.get(kind, 0), theirs.get(kind, 0)
        rows.append(f"| {kind} | {mine} | {cli} | {'yes' if mine == cli else 'NO'} |")
    return rows


def machine_paths(folder: Path) -> list[str]:
    """Each file in `folder` that names a path of this machine, with the path."""
    return [
        f"{path.name}: {found}"
        for path in sorted(folder.iterdir())
        for found in MACHINE_PATHS
        if found.encode() in path.read_bytes()
    ]


async def test_a_saved_board_opens_in_our_kicad_cli_with_the_same_drc_counts(tmp_path: Path) -> None:
    assert KICAD_CLI.is_file(), f"no kicad-cli at {KICAD_CLI}: smoke.sh builds it (kicad-cli pcbnew_kiface)"
    root = tmp_path / "boards"
    shutil.copytree(DEMO, root / "multichannel")
    before = hashes(root)
    async with Client(StdioServerParameters(command=RUN, args=["--board-root", str(root)])) as client:
        session = Session(client)
        await session.ok("open_board", {"board": BOARD})
        assert "nothing to save: no change since" in await session.refused("save_board", {})
        # Loom from an empty board; the second test below keeps the engineer's tracks and vias.
        await session.ok("route_board", {"existing_tracks": "clear"})
        drc = await session.text("check_drc", {"max_findings": 0})
        first = await session.text("save_board", {})
        second = await session.text("save_board", {})
    # B721: as the user sees the folder (here --board-root's folder, named "boards" as the image's mount is).
    where = (
        ", a new folder at the top of the folder you gave perfboard, next to multichannel/ (not inside it)"
    )
    assert f"into {OUT_FOLDER}/{SAVED}-1/{where}; nothing written over:" in first
    assert f"into {OUT_FOLDER}/{SAVED}-2/{where}; nothing written over:" in second
    assert "boards/" not in first
    # L1-T3: multichannel's file is a KiCad 9 one (20241229), so the board goes back as a KiCad 9 file.
    assert "Saved for KiCad 9.0 by KiCad's own downgrade (file 20241229), the release of the board" in first
    assert f"Opens in: {SAVED}-1.kicad_pcb: KiCad 9.0 or newer." in first
    assert hashes(root) == before  # the user's files only read
    out = root / OUT_FOLDER
    assert sorted(path.name for path in out.iterdir()) == [f"{SAVED}-1", f"{SAVED}-2"]
    board = f"{OUT_FOLDER}/{SAVED}-1/{SAVED}-1.kicad_pcb"
    # kicad-cli runs on a copy of the whole board folder, so the saved library table still leads to the
    # project's own library (multichannel_mixer.pretty): the library checks run on both sides.
    ours, theirs = drc_counts(drc), kicad_cli_counts(root, board)
    leaks = machine_paths(out / f"{SAVED}-1")
    # The journal's own claim: replayed on the user's board, it gives the board the session had saved.
    journal = out / f"{SAVED}-1" / f"{SAVED}-1.journal.jsonl"
    replay = subprocess.run(
        [str(default_engine_binary()), "replay", str(root / BOARD), str(journal)],
        capture_output=True, text=True, check=False, stdin=subprocess.DEVNULL,
    )  # fmt: skip
    report = Path(os.environ.get(REPORT_VARIABLE) or tmp_path / "save-check.md")
    report.write_text(
        "\n".join(
            ["# save_board's check (L1-T2)", "", "The first save's answer (routed):", "```", first, "```", "",
             f"DRC counts by type of {board}:", "", *count_table(ours, theirs), "",
             f"Machine facts in the saved folder ({', '.join(MACHINE_PATHS)}): "
             + ("; ".join(leaks) if leaks else "none"), "",
             f"The saved journal replayed on the board (exit {replay.returncode}):", "```",
             replay.stdout.strip() or replay.stderr.strip(), "```"]
        )
        + "\n"
    )  # fmt: skip
    assert theirs == ours, report.read_text()
    assert not leaks, leaks
    assert replay.returncode == 0 and '"fingerprint_match":true' in replay.stdout, report.read_text()


async def test_a_board_that_keeps_the_engineers_vias_goes_back_to_kicad_9(tmp_path: Path) -> None:
    """L1-T3, B487: one part nudged, the engineer's tracks and vias kept (each read from the KiCad 9 file
    with via protection "off"): the save is still a KiCad 9 file, with the engine's note, the same DRC counts
    in our pinned kicad-cli, and its journal replays (no route cleared anything: the answer promises it)."""
    root = tmp_path / "boards"
    shutil.copytree(DEMO, root / "multichannel")
    async with Client(StdioServerParameters(command=RUN, args=["--board-root", str(root)])) as client:
        session = Session(client)
        await session.ok("open_board", {"board": BOARD})
        await session.ok("move_parts", {"moves": [{"part": "R1", "x_mm": 182.56}], "intent": "a nudge"})
        drc = await session.text("check_drc", {"max_findings": 0})
        answer = await session.text("save_board", {})
    assert "Saved for KiCad 9.0 by KiCad's own downgrade (file 20241229)" in answer
    assert "Nothing was approximated or left out. Not a loss: KiCad 9.0 has no via protection" in answer
    assert "rebuilds it" in answer
    board = f"{OUT_FOLDER}/{SAVED}-1/{SAVED}-1.kicad_pcb"
    ours, theirs = drc_counts(drc), kicad_cli_counts(root, board)
    journal = root / OUT_FOLDER / f"{SAVED}-1" / f"{SAVED}-1.journal.jsonl"
    replay = subprocess.run(
        [str(default_engine_binary()), "replay", str(root / BOARD), str(journal)],
        capture_output=True, text=True, check=False, stdin=subprocess.DEVNULL,
    )  # fmt: skip
    report = Path(os.environ.get(REPORT_VARIABLE) or tmp_path / "save-check.md")
    with report.open("a") as stream:
        stream.write(
            "\n".join(
                ["", "## The engineer's tracks kept (one part nudged)", "", "```", answer, "```", "",
                 f"DRC counts by type of {board}:", "", *count_table(ours, theirs), "",
                 f"The saved journal replayed on the board (exit {replay.returncode}):", "```",
                 replay.stdout.strip() or replay.stderr.strip(), "```"]
            )
            + "\n"
        )  # fmt: skip
    assert theirs == ours, report.read_text()
    assert replay.returncode == 0 and '"fingerprint_match":true' in replay.stdout, report.read_text()


async def test_a_cleared_route_on_the_unrouted_copy_saves_and_its_journal_replays(tmp_path: Path) -> None:
    """L1-F1 (B491): KiCad's unrouted copy routed from an empty board (its stray vias go with the tracks),
    then saved: the answer promises the replay, the saved board opens in our pinned kicad-cli with the same
    DRC counts, and the saved journal replays on the user's board to the same fingerprint."""
    root = tmp_path / "boards"
    shutil.copytree(DEMO, root / "multichannel")
    async with Client(StdioServerParameters(command=RUN, args=["--board-root", str(root)])) as client:
        session = Session(client)
        await session.ok("open_board", {"board": UNROUTED})
        await session.ok("route_board", {"existing_tracks": "clear"})
        drc = await session.text("check_drc", {"max_findings": 0})
        answer = await session.text("save_board", {})
    assert "`perfboard-engine replay <the board> <this file>` rebuilds it" in answer
    folder = root / OUT_FOLDER / f"{UNROUTED_SAVED}-1"
    board = f"{OUT_FOLDER}/{UNROUTED_SAVED}-1/{UNROUTED_SAVED}-1.kicad_pcb"
    ours, theirs = drc_counts(drc), kicad_cli_counts(root, board)
    journal = folder / f"{UNROUTED_SAVED}-1.journal.jsonl"
    replay = subprocess.run(
        [str(default_engine_binary()), "replay", str(root / UNROUTED), str(journal)],
        capture_output=True, text=True, check=False, stdin=subprocess.DEVNULL,
    )  # fmt: skip
    report = Path(os.environ.get(REPORT_VARIABLE) or tmp_path / "save-check.md")
    with report.open("a") as stream:
        stream.write(
            "\n".join(
                ["", "## KiCad's unrouted copy, routed from an empty board (L1-F1)", "",
                 "```", answer, "```", "",
                 f"DRC counts by type of {board}:", "", *count_table(ours, theirs), "",
                 f"The saved journal replayed on the board (exit {replay.returncode}):", "```",
                 replay.stdout.strip() or replay.stderr.strip(), "```"]
            )
            + "\n"
        )  # fmt: skip
    assert theirs == ours, report.read_text()
    assert replay.returncode == 0 and '"fingerprint_match":true' in replay.stdout, report.read_text()
