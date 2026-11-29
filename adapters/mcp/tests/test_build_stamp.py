"""The commit an engine names (B825): `cmake/WriteBuildStamp.cmake` writes `-dirty` after it when tracked
files have changes, and `scripts/build-commit.sh` (what the scripts that compare use) says the same. A made-up
repo stands in for ours, with a made-up KiCad inside it as a submodule's folder. No build runs."""

from __future__ import annotations

import re
import shutil
import subprocess
from pathlib import Path

import pytest

from perfboard_mcp.engine import repo_root

REPO = repo_root()
STAMP = REPO / "cmake" / "WriteBuildStamp.cmake"
SCRIPT = REPO / "scripts" / "build-commit.sh"

pytestmark = pytest.mark.skipif(shutil.which("cmake") is None, reason="needs cmake")


def git(folder: Path, *args: str) -> str:
    done = subprocess.run(
        [
            "git",
            "-c",
            "user.name=t",
            "-c",
            "user.email=t@example.invalid",
            "-c",
            "commit.gpgsign=false",
            *args,
        ],
        cwd=folder,
        capture_output=True,
        text=True,
        check=True,
    )
    return done.stdout.strip()


@pytest.fixture
def repo(tmp_path: Path) -> Path:
    """A repo with one tracked file and a nested repo at third_party/kicad (a gitlink, as a submodule is)."""
    folder = tmp_path / "repo"
    kicad = folder / "third_party" / "kicad"
    kicad.mkdir(parents=True)
    (kicad / "a.cpp").write_text("one\n")
    git(kicad, "init", "-q")
    git(kicad, "add", "a.cpp")
    git(kicad, "commit", "-q", "-m", "kicad")
    (folder / "tracked.txt").write_text("one\n")
    git(folder, "init", "-q")
    git(folder, "add", "tracked.txt", "third_party/kicad")
    git(folder, "commit", "-q", "-m", "first")
    return folder


def stamped_commit(folder: Path, out: Path) -> str:
    subprocess.run(
        [
            "cmake",
            f"-DPERFBOARD_ROOT={folder}",
            f"-DOUTPUT_FILE={out}",
            "-DPERFBOARD_VERSION=0.0.0",
            "-DPERFBOARD_SOURCE_ADDRESS=x",
            "-P",
            str(STAMP),
        ],
        check=True,
        capture_output=True,
    )
    found = re.search(r'k_generatedEngineCommit = "([^"]*)"', out.read_text())
    assert found
    return found[1]


def script_commit(folder: Path) -> str:
    done = subprocess.run([str(SCRIPT), str(folder)], capture_output=True, text=True, check=True)
    return done.stdout.strip()


def both(folder: Path, tmp_path: Path) -> str:
    """The commit the stamp writes; the script must say the same."""
    stamped = stamped_commit(folder, tmp_path / "BuildStamp.hpp")
    assert script_commit(folder) == stamped
    return stamped


def test_a_clean_tree_names_its_commit_alone(repo: Path, tmp_path: Path) -> None:
    short = git(repo, "rev-parse", "--short=8", "HEAD")
    assert both(repo, tmp_path) == short


def test_a_changed_tracked_file_adds_dirty(repo: Path, tmp_path: Path) -> None:
    short = git(repo, "rev-parse", "--short=8", "HEAD")
    (repo / "tracked.txt").write_text("two\n")
    assert both(repo, tmp_path) == f"{short}-dirty"
    git(repo, "checkout", "--", "tracked.txt")
    assert both(repo, tmp_path) == short  # back to the commit: clean again


def test_a_staged_change_is_dirty_too(repo: Path, tmp_path: Path) -> None:
    short = git(repo, "rev-parse", "--short=8", "HEAD")
    (repo / "tracked.txt").write_text("two\n")
    git(repo, "add", "tracked.txt")
    assert both(repo, tmp_path) == f"{short}-dirty"


def test_files_git_does_not_track_do_not_count(repo: Path, tmp_path: Path) -> None:
    short = git(repo, "rev-parse", "--short=8", "HEAD")
    (repo / "new.txt").write_text("not added\n")
    assert both(repo, tmp_path) == short


def test_changes_inside_the_kicad_folder_do_not_count(repo: Path, tmp_path: Path) -> None:
    """Our patches change files in KiCad's working tree, and the engine writes a folder into its demos: a
    normal bootstrap must read clean."""
    short = git(repo, "rev-parse", "--short=8", "HEAD")
    kicad = repo / "third_party" / "kicad"
    (kicad / "a.cpp").write_text("patched\n")
    (kicad / "stray").mkdir()
    (kicad / "stray" / "file").write_text("x\n")
    assert "third_party/kicad" in git(repo, "status", "--porcelain", "--untracked-files=no")  # git sees it
    assert both(repo, tmp_path) == short


def test_kicad_at_another_commit_than_the_pin_is_dirty(repo: Path, tmp_path: Path) -> None:
    short = git(repo, "rev-parse", "--short=8", "HEAD")
    kicad = repo / "third_party" / "kicad"
    (kicad / "a.cpp").write_text("two\n")
    git(kicad, "commit", "-q", "-a", "-m", "another")
    assert both(repo, tmp_path) == f"{short}-dirty"


def test_no_git_gives_an_empty_commit(tmp_path: Path) -> None:
    (tmp_path / "plain").mkdir()
    assert stamped_commit(tmp_path / "plain", tmp_path / "BuildStamp.hpp") == ""


def test_a_folder_that_is_no_repository_stops_the_script(tmp_path: Path) -> None:
    """A failed git must not read as a clean tree (the stamp stops with FATAL_ERROR; so does the script)."""
    (tmp_path / "plain").mkdir()
    done = subprocess.run([str(SCRIPT), str(tmp_path / "plain")], capture_output=True, text=True, check=False)
    assert done.returncode != 0
    assert done.stdout == ""


def test_a_git_that_fails_on_status_stops_both(repo: Path, tmp_path: Path) -> None:
    """Git can read HEAD but not the index: the script and the stamp both stop, neither says clean."""
    (repo / ".git" / "index").write_text("not an index\n")
    done = subprocess.run([str(SCRIPT), str(repo)], capture_output=True, text=True, check=False)
    assert done.returncode != 0
    assert done.stdout == ""
    stamp = subprocess.run(
        [
            "cmake",
            f"-DPERFBOARD_ROOT={repo}",
            f"-DOUTPUT_FILE={tmp_path / 'BuildStamp.hpp'}",
            "-DPERFBOARD_VERSION=0.0.0",
            "-DPERFBOARD_SOURCE_ADDRESS=x",
            "-P",
            str(STAMP),
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    assert stamp.returncode != 0
