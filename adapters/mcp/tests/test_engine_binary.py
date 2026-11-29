"""Which engine the adapter starts: the build's own, or the one PERFBOARD_ENGINE names (M7b: long runs use a
kept copy, so a build beside them can't swap the program under them)."""

from pathlib import Path

import pytest

from perfboard_mcp.engine import default_engine_binary, repo_root


def test_the_build_engine_when_nothing_is_named(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.delenv("PERFBOARD_ENGINE", raising=False)
    assert default_engine_binary() == repo_root() / "build" / "Release" / "bin" / "perfboard-engine"


def test_the_named_engine_as_an_absolute_path(monkeypatch: pytest.MonkeyPatch, tmp_path: Path) -> None:
    monkeypatch.setenv("PERFBOARD_ENGINE", str(tmp_path / "kept" / "perfboard-engine"))
    assert default_engine_binary() == tmp_path / "kept" / "perfboard-engine"


def test_a_relative_name_is_read_from_the_callers_folder(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    monkeypatch.chdir(tmp_path)
    monkeypatch.setenv("PERFBOARD_ENGINE", "kept/perfboard-engine")
    assert default_engine_binary() == tmp_path / "kept" / "perfboard-engine"


def test_an_empty_name_means_the_build_engine(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setenv("PERFBOARD_ENGINE", "")
    assert default_engine_binary() == repo_root() / "build" / "Release" / "bin" / "perfboard-engine"
