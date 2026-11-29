"""`perfboard demo` (B686): the copy of KiCad's multichannel demo into a new folder of the user's, against
real temp folders and, for the byte-for-byte tests, the pinned demo itself. A test that cannot fail proves
nothing, so each rule has its test: an exact copy, nothing written over, a taken name of every kind, a
read-only and a missing folder, a copy that dies half way, and no private name in any output. The same
command in the image, with the real mounts and user ids, is packaging/check-image.sh's `demo` step.
"""

from __future__ import annotations

import errno
import getpass
import hashlib
import os
import shutil
import socket
import subprocess
import sys
from collections.abc import Callable
from pathlib import Path

import pytest
from kicad_submodule import needs_kicad

from d1demo import publicpages
from perfboard_mcp import demo, doctor
from perfboard_mcp.engine import repo_root

PINNED_DEMO = repo_root() / demo.DEMO_SOURCE
LIBRARY_FILES = ("A.kicad_mod", "B.kicad_mod", "C(D-1).kicad_mod")


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def tree(folder: Path) -> dict[str, str]:
    """Every path under `folder` and what it holds (a file's sha256, a folder's name, a link's target)."""
    found: dict[str, str] = {}
    for path in sorted(folder.rglob("*")):
        relative = path.relative_to(folder).as_posix()
        if path.is_symlink():
            found[relative] = f"link to {os.readlink(path)}"
        elif path.is_dir():
            found[relative] = "folder"
        else:
            found[relative] = sha256(path)
    return found


@pytest.fixture
def source(tmp_path: Path) -> Path:
    """A small stand-in for the demo folder: the files the demo needs, some of the files it leaves out, with
    contents that differ from file to file."""
    folder = tmp_path / "source" / "multichannel"
    (folder / demo.LIBRARY).mkdir(parents=True)
    for name in (*demo.PROJECT_FILES, "multichannel_mixer-unrouted.kicad_pcb", "channel_strip.kicad_sch"):
        (folder / name).write_bytes(f"contents of {name}\n".encode() * 50 + bytes(range(256)))
    for name in LIBRARY_FILES:
        (folder / demo.LIBRARY / name).write_bytes(f"footprint {name}\r\n".encode() * 20)
    return folder


@pytest.fixture
def project(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Path:
    """The user's project folder, with a board of theirs in it; the test runs in the folder above it, so a
    relative `--board-root` names it the way a user types it."""
    folder = tmp_path / "work" / "proj"
    folder.mkdir(parents=True)
    (folder / "mine.kicad_pcb").write_bytes(b"(kicad_pcb (version 20241229))\n")
    monkeypatch.chdir(tmp_path / "work")
    return folder


Run = Callable[..., tuple[int, str, str]]


@pytest.fixture
def run(source: Path, capsys: pytest.CaptureFixture[str]) -> Run:
    """`demo.main` on the stand-in source: the exit code, what it printed to stdout, and to stderr."""

    def call(*words: str) -> tuple[int, str, str]:
        code = demo.main(["--source", str(source), *words])
        printed = capsys.readouterr()
        return code, printed.out, printed.err

    return call


# --- the copy


def test_the_copy_is_the_demo_byte_for_byte(project: Path, source: Path, run: Run) -> None:
    code, out, err = run("--board-root", "proj")
    assert (code, err) == (0, "")
    copied = project / demo.TARGET
    expected = [*demo.PROJECT_FILES, *(f"{demo.LIBRARY}/{name}" for name in LIBRARY_FILES)]
    assert sorted(tree(copied)) == sorted([*expected, demo.LIBRARY])
    for name in expected:
        assert sha256(copied / name) == sha256(source / name), name
    assert f"perfboard-demo/{demo.BOARD}" in out and f"{len(LIBRARY_FILES)} footprint files" in out


def test_what_is_left_out_is_not_copied(project: Path, run: Run) -> None:
    run("--board-root", "proj")
    names = set(tree(project / demo.TARGET))
    assert "multichannel_mixer-unrouted.kicad_pcb" not in names
    assert "channel_strip.kicad_sch" not in names


@needs_kicad
def test_the_pinned_demo_is_copied_exactly(project: Path, capsys: pytest.CaptureFixture[str]) -> None:
    assert demo.main(["--board-root", "proj"]) == 0
    out = capsys.readouterr().out
    copied = project / demo.TARGET
    library = sorted(path.name for path in (PINNED_DEMO / demo.LIBRARY).iterdir())
    assert library, "the demo's footprint library is empty"
    for name in (*demo.PROJECT_FILES, *(f"{demo.LIBRARY}/{item}" for item in library)):
        assert sha256(copied / name) == sha256(PINNED_DEMO / name), name
    assert sorted(path.name for path in (copied / demo.LIBRARY).iterdir()) == library
    assert sorted(path.name for path in copied.iterdir()) == sorted([*demo.PROJECT_FILES, demo.LIBRARY])
    assert f"{len(library)} footprint files" in out
    assert (copied / demo.BOARD).read_bytes().startswith(b"(kicad_pcb\n\t(version 20241229)")


def test_files_are_the_users_and_not_executable(project: Path, run: Run) -> None:
    run("--board-root", "proj")
    copied = project / demo.TARGET
    for path in copied.rglob("*"):
        assert path.stat().st_uid == os.getuid()
        if path.is_file():
            assert path.stat().st_mode & 0o111 == 0, path


def test_the_user_files_are_not_touched(project: Path, run: Run) -> None:
    before = tree(project)
    assert run("--board-root", "proj")[0] == 0
    after = tree(project)
    assert {name: after[name] for name in before} == before
    assert not any(name for name in after if name not in before and not name.startswith(demo.TARGET))


def test_what_it_says_next_is_the_line_of_the_demo_page(project: Path, run: Run) -> None:
    """The sentence the command prints is the one the public demo page tells the user to say."""
    _, out, _ = run("--board-root", "proj")
    assert out.splitlines()[-2].strip() == demo.CLAUDE_SAYS
    assert f"{demo.TARGET}/{demo.BOARD}" in demo.CLAUDE_SAYS  # it names where the board is, not just its name
    text = publicpages.page("demo.md").read_text()  # here and in the public tree (B940)
    assert "UPDATE WHEN: B686" not in text
    # Step 1 quotes the sentence, and step 3's own first line is the same sentence.
    assert f"`{demo.CLAUDE_SAYS}`" in text
    assert f'**"{demo.CLAUDE_SAYS}"**' in text
    assert "In the folder you made in step 1 (not `perfboard-demo/`), run `doctor`" in text


def test_the_pages_the_output_names_are_the_public_pages(project: Path, run: Run) -> None:
    """B692: the last lines name docs/install.md and docs/demo.md, the public tree's places of the public
    pages (docs/public/ here)."""
    _, out, _ = run("--board-root", "proj")
    assert "(docs/install.md)" in out and "in docs/demo.md." in out
    assert publicpages.page("install.md").is_file() and publicpages.page("demo.md").is_file()


# --- never over anything


def test_a_second_run_is_refused_and_changes_nothing(project: Path, run: Run) -> None:
    assert run("--board-root", "proj")[0] == 0
    before = tree(project)
    code, out, err = run("--board-root", "proj")
    assert code == 1 and out == ""
    assert err.count("\n") == 1  # one plain line
    assert err.startswith("perfboard demo: perfboard-demo already exists in proj")
    assert "Nothing was changed." in err and "Fix: move or rename it" in err
    assert "If an earlier run was stopped, remove perfboard-demo and run it again." in err
    assert tree(project) == before


def test_a_file_of_the_users_is_not_written_over(project: Path, run: Run) -> None:
    (project / demo.TARGET).write_text("my notes")
    code, _, err = run("--board-root", "proj")
    assert code == 1 and "already exists" in err
    assert (project / demo.TARGET).read_text() == "my notes"


def test_a_folder_of_the_users_with_that_name_is_left_as_it_is(project: Path, run: Run) -> None:
    mine = project / demo.TARGET
    mine.mkdir()
    (mine / demo.BOARD).write_text("a board I changed")
    before = tree(project)
    code, _, err = run("--board-root", "proj")
    assert code == 1 and "already exists" in err
    assert tree(project) == before


def test_a_link_with_that_name_is_not_followed(project: Path, tmp_path: Path, run: Run) -> None:
    elsewhere = tmp_path / "elsewhere"
    elsewhere.mkdir()
    (project / demo.TARGET).symlink_to(elsewhere)
    code, _, err = run("--board-root", "proj")
    assert code == 1 and "already exists" in err
    assert list(elsewhere.iterdir()) == []  # nothing went through the link
    assert (project / demo.TARGET).is_symlink()


def test_a_broken_link_with_that_name_is_not_followed(project: Path, tmp_path: Path, run: Run) -> None:
    (project / demo.TARGET).symlink_to(tmp_path / "nowhere" / "at-all")
    before = tree(project)
    code, _, err = run("--board-root", "proj")
    assert code == 1 and "already exists" in err
    assert tree(project) == before
    assert not (tmp_path / "nowhere").exists()  # the link's target was not made either


# --- a folder that can't take it


@pytest.mark.skipif(os.geteuid() == 0, reason="root can write a folder with no write permission")
def test_a_read_only_folder_is_refused_with_its_fix(project: Path, run: Run) -> None:
    before = tree(project)
    project.chmod(0o555)
    try:
        code, out, err = run("--board-root", "proj")
        assert (code, out) == (1, "")
        assert "perfboard-demo/ in proj can't be made" in err and "read-only or not yours" in err
        assert "Fix: make the folder writable for this user, or give --board-root another folder." in err
        assert "Traceback" not in err
    finally:
        project.chmod(0o755)
    assert tree(project) == before


@pytest.mark.skipif(os.geteuid() == 0, reason="root can write a folder with no write permission")
def test_a_read_only_folder_in_the_container_says_what_to_mount(project: Path, run: Run) -> None:
    project.chmod(0o555)
    try:
        code, _, err = run("--board-root", "proj", "--container")
    finally:
        project.chmod(0o755)
    assert code == 1
    assert "Fix: mount the folder without :ro, as a folder your user may write." in err


def test_a_missing_folder_is_refused_with_its_fix(project: Path, tmp_path: Path, run: Run) -> None:
    code, out, err = run("--board-root", "no-such-folder")
    assert (code, out) == (1, "")
    assert err == (
        "perfboard demo: no project folder: no-such-folder is not there. "
        "Fix: give --board-root a folder of yours.\n"
    )
    assert not (tmp_path / "work" / "no-such-folder").exists()  # it does not make the folder either


def test_a_missing_folder_in_the_container_says_to_mount_it(run: Run) -> None:
    code, _, err = run("--board-root", "/boards-that-is-not-mounted", "--container")
    assert code == 1
    assert "no project folder: /boards-that-is-not-mounted is not there." in err
    assert 'Fix: mount your project folder: -v "$PWD":/boards' in err


def test_a_file_in_place_of_the_folder_is_refused(project: Path, run: Run) -> None:
    code, _, err = run("--board-root", "proj/mine.kicad_pcb")
    assert code == 1 and "proj/mine.kicad_pcb is not a folder" in err


def test_the_container_says_the_mounted_folder_is_the_users(run: Run, project: Path) -> None:
    _, out, _ = run("--board-root", "proj", "--container")
    assert out.splitlines()[0].endswith("is now in perfboard-demo/ in proj (your folder).")
    assert f"(CC BY-SA 4.0, {demo.LICENCE_URL})" in out
    (project.parent / "proj-two").mkdir()
    _, plain, _ = run("--board-root", "proj-two")  # a source install: no container words
    assert "(your folder)" not in plain


def test_the_current_folder_is_the_default(project: Path, monkeypatch: pytest.MonkeyPatch, run: Run) -> None:
    monkeypatch.chdir(project)
    code, out, _ = run()
    assert code == 0
    assert "is now in perfboard-demo/ in the current folder." in out
    assert (project / demo.TARGET / demo.BOARD).is_file()


def test_perfboards_own_third_party_folder_is_never_written(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, run: Run
) -> None:
    fake_repo = tmp_path / "fake-repo"
    inside = fake_repo / "third_party" / "kicad" / "demos"
    inside.mkdir(parents=True)
    monkeypatch.setattr(doctor, "repo_root", lambda: fake_repo)
    code, _, err = run("--board-root", str(inside))
    assert code == 1 and "perfboard's own third_party/ folder, which it never writes" in err
    assert list(inside.iterdir()) == []


# --- an install without the demo


def test_a_demo_missing_from_the_install_is_refused_and_nothing_is_made(
    project: Path, source: Path, run: Run
) -> None:
    (source / demo.BOARD).unlink()
    code, _, err = run("--board-root", "proj")
    assert code == 1 and "the demo board is missing from this install." in err
    assert "Fix: fetch KiCad's demos: scripts/bootstrap.sh." in err
    assert not (project / demo.TARGET).exists()
    code, _, err = run("--board-root", "proj", "--container")
    assert "Fix: pull the image again." in err


def test_a_demo_with_no_library_is_refused(project: Path, source: Path, run: Run) -> None:
    shutil.rmtree(source / demo.LIBRARY)
    code, _, err = run("--board-root", "proj")
    assert code == 1 and "missing from this install" in err
    assert not (project / demo.TARGET).exists()


# --- a copy that dies half way


def test_a_copy_that_fails_half_way_is_taken_away_again(
    project: Path, monkeypatch: pytest.MonkeyPatch, run: Run
) -> None:
    before = tree(project)
    real = shutil.copyfileobj
    calls = []

    def dies_on_the_third(origin: object, written: object, length: int = 0) -> None:
        calls.append(1)
        if len(calls) == 3:
            raise OSError(errno.ENOSPC, "No space left on device")
        real(origin, written, length)  # type: ignore[arg-type]

    monkeypatch.setattr(shutil, "copyfileobj", dies_on_the_third)
    code, out, err = run("--board-root", "proj")
    assert (code, out) == (1, "")
    assert "can't be written (No space left on device)" in err and err.rstrip().count("\n") == 0
    assert "Nothing was changed." in err
    assert tree(project) == before  # two files and two folders were made, and are gone


@pytest.mark.parametrize("code", [errno.ENOSPC, errno.EDQUOT])
def test_a_full_disk_says_to_free_space(
    project: Path, monkeypatch: pytest.MonkeyPatch, run: Run, code: int
) -> None:
    def full(origin: object, written: object, length: int = 0) -> None:
        raise OSError(code, os.strerror(code))

    monkeypatch.setattr(shutil, "copyfileobj", full)
    before = tree(project)
    status, _, err = run("--board-root", "proj")
    assert status == 1
    assert "Fix: free some disk space, then run it again." in err
    assert "tell the perfboard authors" not in err
    assert tree(project) == before


def test_a_file_that_is_not_the_same_as_its_source_is_refused_and_removed(
    project: Path, monkeypatch: pytest.MonkeyPatch, run: Run
) -> None:
    before = tree(project)
    real = demo._digest

    def wrong_for_the_copy(path: Path) -> str:
        return "0" * 64 if demo.TARGET in path.parts else real(path)

    monkeypatch.setattr(demo, "_digest", wrong_for_the_copy)
    code, _, err = run("--board-root", "proj")
    assert code == 1 and "was written, but it is not the same as the demo's" in err
    assert tree(project) == before


def test_ctrl_c_half_way_leaves_nothing_behind(
    project: Path, monkeypatch: pytest.MonkeyPatch, source: Path
) -> None:
    before = tree(project)
    real = shutil.copyfileobj
    calls = []

    def interrupted(origin: object, written: object, length: int = 0) -> None:
        calls.append(1)
        if len(calls) == 2:
            raise KeyboardInterrupt
        real(origin, written, length)  # type: ignore[arg-type]

    monkeypatch.setattr(shutil, "copyfileobj", interrupted)
    with pytest.raises(KeyboardInterrupt):
        demo.main(["--source", str(source), "--board-root", "proj"])
    assert tree(project) == before


def test_a_file_that_cannot_be_removed_is_named(
    project: Path, monkeypatch: pytest.MonkeyPatch, run: Run
) -> None:
    """A failed copy whose clean-up fails too says what is left, and how to remove it."""
    real = shutil.copyfileobj
    calls = []

    def dies_on_the_second(origin: object, written: object, length: int = 0) -> None:
        calls.append(1)
        if len(calls) == 2:
            raise OSError(errno.EIO, "Input/output error")
        real(origin, written, length)  # type: ignore[arg-type]

    def cannot_remove(self: Path, missing_ok: bool = False) -> None:
        raise PermissionError(errno.EPERM, "Operation not permitted")

    monkeypatch.setattr(shutil, "copyfileobj", dies_on_the_second)
    monkeypatch.setattr(Path, "unlink", cannot_remove)
    code, _, err = run("--board-root", "proj")
    assert code == 1
    assert "Also it could not remove" in err and "Nothing was changed." not in err
    assert "Fix: remove" in err and "by hand (perfboard-demo/ in your project folder)" in err


# --- no private name


def test_no_output_names_this_machine(project: Path, tmp_path: Path, run: Run) -> None:
    """The success, the second run, a missing folder and the container's words: none holds the temp folder,
    any home folder, this host's name or this user's name."""
    printed = []
    for words in (
        ("--board-root", "proj"),
        ("--board-root", "proj"),
        ("--board-root", "gone", "--container"),
        ("--board-root", "gone"),
    ):
        printed.append("".join(run(*words)[1:]))
    text = "\n".join(printed)
    assert text.count("perfboard demo:") == 4
    for private in (
        str(tmp_path),
        str(Path.home()),
        socket.gethostname(),
        getpass.getuser(),
        "/home/",
        "/root",
    ):
        assert private not in text, private


def test_an_engine_less_install_needs_no_network_or_engine(project: Path, run: Run) -> None:
    """The copy itself opens no socket: a call to `socket.socket` fails the test. (It shows the copy needs
    no network; it does not show that the program's imports are free of side effects.)"""

    def no_sockets(*_: object, **__: object) -> None:
        raise AssertionError("the demo command opened a socket")

    real = socket.socket
    socket.socket = no_sockets  # type: ignore[assignment,misc]
    try:
        assert run("--board-root", "proj")[0] == 0
    finally:
        socket.socket = real  # type: ignore[misc]


# --- the program as a user runs it


def test_the_sub_command_runs_from_the_adapters_own_main(project: Path, source: Path, tmp_path: Path) -> None:
    here = Path(__file__).resolve().parents[1]
    env = {**os.environ, "PYTHONPATH": os.pathsep.join([str(here / "build" / "gen"), str(here / "src")])}
    command = [sys.executable, "-m", "perfboard_mcp", "demo", "--source", str(source), "--board-root", "proj"]
    first = subprocess.run(
        command, capture_output=True, text=True, env=env, cwd=tmp_path / "work", check=False
    )
    assert first.returncode == 0, first.stdout + first.stderr
    assert (
        first.stdout.splitlines()[0]
        == "perfboard demo: KiCad's multichannel demo board is now in perfboard-demo/ in proj."
    )
    second = subprocess.run(
        command, capture_output=True, text=True, env=env, cwd=tmp_path / "work", check=False
    )
    assert second.returncode == 1 and second.stdout == ""
    assert "already exists" in second.stderr
    bad = subprocess.run([*command, "--nonsense"], capture_output=True, text=True, env=env, check=False)
    assert bad.returncode == 2
