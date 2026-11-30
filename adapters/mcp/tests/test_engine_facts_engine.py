"""The engine's own facts (B667, L1-T10) with the built engine: a session's facts are true (Export writes the
versions they name), the adapter's own table (`answers.NEWEST_FILE_VERSION`, `answers.KICAD_RELEASES`, which
the open's refusal and save_board still read before a session exists) is the engine's, and the adapter's
`--version` prints the engine's lines under its own. The output is printed (run with -s to keep it). Run with
`pytest -m engine`."""

from __future__ import annotations

import shutil
from pathlib import Path

import pytest
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import __version__, answers, version
from perfboard_mcp.doctor import start_engine
from perfboard_mcp.engine import default_engine_binary, repo_root

pytestmark = [pytest.mark.engine, pytest.mark.anyio]

DEMO = repo_root() / "third_party/kicad/demos/ecc83/ecc83-pp.kicad_pcb"


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


def _board_of(files: dict[str, bytes]) -> bytes:
    return next(data for name, data in files.items() if name.endswith(".kicad_pcb"))


async def test_the_engines_facts_are_true_and_are_the_adapters_table(tmp_path: Path) -> None:
    board = tmp_path / DEMO.name
    shutil.copy(DEMO, board)
    shutil.copy(DEMO.with_suffix(".kicad_pro"), board.with_suffix(".kicad_pro"))
    running = await start_engine(default_engine_binary(), tmp_path)
    try:
        info = await running.engine.open_session(board)
        assert info.HasField("engine_facts")
        facts = info.engine_facts
        print(f"\n===== the session's engine_facts\n{facts}=====")
        assert facts.version == __version__
        assert info.engine_version == f"engine {facts.engine_commit}, KiCad {facts.kicad_commit}"
        branch = pb.BranchRef(session_id=info.session_id, branch_id=info.main_branch_id)
        newest = await running.engine.export_kicad(branch)
        assert answers.board_file_version(_board_of(dict(newest.files))) == facts.newest_board_file_version
        for release in facts.export_releases:
            written = (await running.engine.export_kicad(branch, release.id)).downgrade
            assert written.outcome == pb.KicadDowngrade.OUTCOME_WRITTEN, release.name
            assert written.file_version == release.board_file_version, release.name
            version_written = answers.board_file_version(_board_of(dict(written.files)))
            assert version_written is not None and version_written <= release.board_file_version
        # The adapter's own table, read before any session (the open's refusal, save_board's choice).
        assert facts.newest_board_file_version == answers.NEWEST_FILE_VERSION
        releases = sorted((release.board_file_version, release.id) for release in facts.export_releases)
        assert releases == list(answers.KICAD_RELEASES)
        await running.engine.close_session(info.session_id)
    finally:
        await running.engine.close()
        running.stop()


def test_the_adapters_version_prints_the_engines_lines(capsys: pytest.CaptureFixture[str]) -> None:
    code = version.main([])
    out = capsys.readouterr().out
    assert version.main([]) == 0 and capsys.readouterr().out == out  # the same every time
    print(f"\n===== run.sh --version\n{out}=====")
    lines = out.splitlines()
    assert code == 0
    assert lines[0] == f"perfboard-mcp {__version__} (the MCP adapter)"
    assert lines[1] == "the engine it starts (the repo's build/Release/bin/perfboard-engine):"
    assert lines[2] == f"  perfboard-engine {__version__}"
    assert [line.split(":")[0] for line in lines[3:-1]] == [
        "  engine commit",
        "  built on",
        "  board files it reads",
        "  board files it writes",
        "  source",
    ]
    assert lines[-1].startswith("the schematic part is ")  # here or not: the build decides (schematicpart.py)
