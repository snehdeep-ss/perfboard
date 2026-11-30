"""The version (L1-T10): one label everywhere, the adapter's `--version`, and the changelog's rules. No engine
runs: a made-up engine (a small script that answers `--version`) stands in for it. The real engine's lines
against its SessionInfo are SessionsTest's (tests/integration/api), and the adapter's `--version` with the
built engine is test_engine_facts_engine.py's.

  1. one version label: the engine's (the root CMakeLists.txt), the adapter's (pyproject.toml and
     `__version__`) and the changelog's newest entry; one source address default: the engine's and the image
     script's;
  2. `--version`: the adapter's line, then the engine's own lines as they come; a missing, failing or foreign
     engine is a plain line with the fix and exit 1; nothing of this machine is printed;
  3. the changelog: the public text's rules (no internal row, task or question number, no home folder, no
     board of our own tests by name; the router's internal name is the guard's, test_public_name.py).
"""

from __future__ import annotations

import re
import sys
import tomllib
from pathlib import Path

import pytest

from d1demo import publicpages
from perfboard_mcp import __main__ as entry
from perfboard_mcp import __version__, engine, version
from perfboard_mcp.engine import repo_root

REPO = repo_root()
CHANGELOG = REPO / "CHANGELOG.md"

# --- 1. one version label


def cmake_value(name: str) -> str:
    """A `set( NAME "value" ...)` of the root CMakeLists.txt."""
    found: list[str] = re.findall(
        rf'^set\(\s*{name}\s+"([^"]*)"', (REPO / "CMakeLists.txt").read_text(), re.MULTILINE
    )
    assert len(found) == 1, f"the root CMakeLists.txt must set {name} once"
    return found[0]


def changelog_versions(text: str) -> list[str]:
    """The versions of the changelog's entries (`## [0.1.0] - ...`), newest first."""
    return re.findall(r"^## \[([^\]]+)\]", text, re.MULTILINE)


def test_the_engine_the_adapter_and_the_changelog_say_the_same_version() -> None:
    pyproject = tomllib.loads((REPO / "adapters" / "mcp" / "pyproject.toml").read_text())
    engine = cmake_value("PERFBOARD_VERSION")
    assert re.fullmatch(r"\d+\.\d+\.\d+", engine), engine
    assert pyproject["project"]["version"] == engine
    assert __version__ == engine
    assert changelog_versions(CHANGELOG.read_text())[0] == engine


def test_the_source_address_starts_the_same_in_the_engine_and_the_image() -> None:
    """The engine's CMake default and the image script's `--source` default are one sentence: a build of a
    commit that is not public says so. The release image is built from the public repo's commit and passes
    that repo's address with `--source`."""
    image = re.findall(r'^source_text="([^"]*)"', (REPO / "packaging" / "make-image.sh").read_text(), re.M)
    assert image == [cmake_value("PERFBOARD_SOURCE_ADDRESS")] == ["not published yet"]


def test_the_changelogs_versions_are_read_newest_first() -> None:
    changelog = "# Changelog\n\n## [0.2.0] - not released yet\n\ntext [0.9.9] x\n\n## [0.1.0] - 2026-12-01\n"
    assert changelog_versions(changelog) == ["0.2.0", "0.1.0"]


# --- 2. the adapter's --version

ENGINE_LINES = [
    f"perfboard-engine {__version__}",
    "engine commit: abc1234",
    "built on: KiCad nightly 10.99.0, commit def5678",
    "board files it reads: up to version 20261031",
    "board files it writes: version 20261031 (the newest), 20260206 (for KiCad 10.0), 20241229 "
    "(for KiCad 9.0)",
    "source: not published yet",
]


def fake_engine(folder: Path, lines: list[str], exit_code: int = 0) -> Path:
    """A program that answers `--version` with `lines` and `exit_code`, and fails on anything else."""
    program = folder / "perfboard-engine"
    said = "\n".join(lines)
    program.write_text(
        f"#!/bin/sh\n[ \"$1\" = --version ] || exit 2\ncat <<'EOF'\n{said}\nEOF\nexit {exit_code}\n"
    )
    program.chmod(0o755)
    return program


def run_version(capsys: pytest.CaptureFixture[str], *argv: str) -> tuple[int, str]:
    code = version.main(list(argv))
    return code, capsys.readouterr().out


def test_the_adapter_says_its_version_and_the_engines_own_lines(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    engine = fake_engine(tmp_path, ENGINE_LINES)
    code, out = run_version(capsys, "--engine-binary", str(engine))
    assert code == 0
    assert out.splitlines() == [
        f"perfboard-mcp {__version__} (the MCP adapter)",
        f"the engine it starts ({engine}):",
        *("  " + line for line in ENGINE_LINES),
        "the schematic part is not in this install (no perfboard-schematic beside the engine).",
    ]
    assert run_version(capsys, "--engine-binary", str(engine)) == (code, out)  # the same every time


def fake_worker(folder: Path, script: str) -> None:
    """A `perfboard-schematic` beside the engine that runs `script` (a shell line)."""
    worker = folder / "perfboard-schematic"
    worker.write_text(f"#!/bin/sh\n{script}\n")
    worker.chmod(0o755)


def test_the_schematic_part_is_said_last(tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    """0.2.0: whether the worker beside the engine starts; the switch in the repo's or the image's words."""
    engine = fake_engine(tmp_path, ENGINE_LINES)
    fake_worker(tmp_path, "echo 'usage:' >&2; exit 2")
    code, out = run_version(capsys, "--engine-binary", str(engine))
    assert code == 0
    assert out.splitlines()[-1] == (
        "the schematic part is here (perfboard-schematic); its tools are off unless you start the adapter "
        "with --schematic."
    )
    code, out = run_version(capsys, "--container", "--engine-binary", str(engine))
    assert code == 0
    assert out.splitlines()[-1] == (
        "the schematic part is here (perfboard-schematic); its tools are off unless you start the image as "
        "`mcp --schematic`."
    )
    fake_worker(tmp_path, "exit 127")
    code, out = run_version(capsys, "--engine-binary", str(engine))
    assert code == 0  # the board part works: a broken schematic part is said, not a failed --version
    assert out.splitlines()[-1] == (
        "the schematic part is broken: perfboard-schematic is beside the engine, but it did not start "
        "(exit 127)."
    )
    assert str(tmp_path) not in out.splitlines()[-1]


def test_an_engine_of_another_version_is_named(tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    engine = fake_engine(tmp_path, ["perfboard-engine 9.9.9", *ENGINE_LINES[1:]])
    code, out = run_version(capsys, "--engine-binary", str(engine))
    assert code == 0
    assert out.splitlines()[-2] == f"note: the engine is version 9.9.9, the adapter {__version__}."


def test_no_engine_is_said_plainly_with_the_fix(
    tmp_path: Path, capsys: pytest.CaptureFixture[str], monkeypatch: pytest.MonkeyPatch
) -> None:
    code, out = run_version(capsys, "--engine-binary", str(tmp_path / "none"))
    assert code == 1
    assert out.splitlines()[1:] == [
        f"no engine found: {tmp_path / 'none'} is not there.",
        "Fix: build it with scripts/build.sh in the repo, or name one with --engine-binary.",
    ]
    # With no --engine-binary, the repo's build is named in plain words, never by this machine's path.
    monkeypatch.delenv("PERFBOARD_ENGINE", raising=False)
    monkeypatch.setattr(engine, "repo_root", lambda: tmp_path / "repo")
    code, out = run_version(capsys)
    assert code == 1
    assert "no engine found: the repo's build/Release/bin/perfboard-engine is not there." in out
    assert str(tmp_path) not in out and str(Path.home()) not in out


def test_in_the_image_the_fixes_are_in_the_images_words(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """`IMAGE --version` runs the adapter with --container: no scripts/build.sh in a fix (B823)."""
    code, out = run_version(capsys, "--container", "--engine-binary", str(tmp_path / "none"))
    assert code == 1
    assert out.splitlines()[-1] == "Fix: pull the image again."
    foreign = fake_engine(tmp_path, ["something else"])
    code, out = run_version(capsys, "--container", "--engine-binary", str(foreign))
    assert code == 1
    assert out.splitlines()[-1] == "Fix: pull the image again."
    assert "scripts/build.sh" not in out
    # Without the flag the words are the repo's, as before.
    code, out = run_version(capsys, "--engine-binary", str(foreign))
    assert "scripts/build.sh" in out.splitlines()[-1]


def test_the_engine_perfboard_engine_names_is_named_as_given(
    tmp_path: Path, capsys: pytest.CaptureFixture[str], monkeypatch: pytest.MonkeyPatch
) -> None:
    """A kept engine named by PERFBOARD_ENGINE is said to be that one, with its path as the user gave it."""
    monkeypatch.chdir(tmp_path)
    monkeypatch.setenv("PERFBOARD_ENGINE", "kept/perfboard-engine")
    code, out = run_version(capsys)
    assert code == 1
    assert out.splitlines()[1] == (
        "no engine found: the engine PERFBOARD_ENGINE names, kept/perfboard-engine is not there."
    )
    assert "build/Release" not in out
    (tmp_path / "kept").mkdir()
    fake_engine(tmp_path / "kept", ENGINE_LINES)
    code, out = run_version(capsys)
    assert code == 0
    assert (
        out.splitlines()[1]
        == "the engine it starts (the engine PERFBOARD_ENGINE names, kept/perfboard-engine):"
    )


def test_an_engine_that_prints_bytes_that_are_not_text_is_still_read(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    program = tmp_path / "perfboard-engine"
    said = f"perfboard-engine {__version__}".encode()
    program.write_bytes(b"#!/bin/sh\nprintf '" + said + b"\\nsource: \\377\\376\\n'\n")
    program.chmod(0o755)
    code, out = run_version(capsys, "--engine-binary", str(program))
    assert code == 0
    assert out.splitlines()[-2] == "  source: \ufffd\ufffd"


@pytest.mark.parametrize(
    ("lines", "exit_code"),
    [
        (ENGINE_LINES, 3),  # it fails
        ([], 0),  # it says nothing
        (["usage: something-else"], 0),  # not perfboard's engine, or one older than --version
    ],
)
def test_an_engine_that_does_not_answer_is_said_plainly(
    tmp_path: Path, capsys: pytest.CaptureFixture[str], lines: list[str], exit_code: int
) -> None:
    engine = fake_engine(tmp_path, lines, exit_code)
    code, out = run_version(capsys, "--engine-binary", str(engine))
    assert code == 1
    assert out.splitlines()[1] == f"the engine ({engine}) did not answer --version (exit {exit_code})."
    assert out.splitlines()[2].startswith("Fix: ")


def test_the_adapter_takes_version_as_its_first_word(
    tmp_path: Path, capsys: pytest.CaptureFixture[str], monkeypatch: pytest.MonkeyPatch
) -> None:
    engine = fake_engine(tmp_path, ENGINE_LINES)
    monkeypatch.setattr(sys, "argv", ["perfboard-mcp", "--version", "--engine-binary", str(engine)])
    with pytest.raises(SystemExit) as ended:
        entry.main()
    assert ended.value.code == 0
    assert capsys.readouterr().out.startswith(f"perfboard-mcp {__version__} (the MCP adapter)\n")


# --- 3. the changelog's rules (it is public)

# An internal row, task or question number: B667, L1-T10, M5-T19, D1c-T2, Q49.
_INTERNAL_NUMBER = re.compile(r"\b(?:B\d{2,4}|Q\d{1,3}|[A-Z]\d+[a-z]?-[A-Z]+\d*[a-z]?)\b")
# A home folder (Linux, macOS, Windows) or a machine of ours (the other machines' names end in "-box").
_PRIVATE = re.compile(r"/home/|/Users/|/root/|[A-Za-z]:\\Users|-box\b")
# The build machine's name is in no file of the repo, so the public tree never holds it (B940). This test
# reads it from a private settings file outside the repo, where that file exists; elsewhere (the public tree,
# another machine) it checks only the words above. The real guard is the private-name check that is run on
# every file of the public tree before it is published.
CLOUD_SETTINGS = Path.home() / ".config" / "perfboard" / "cloud.env"


def our_machines(settings: Path = CLOUD_SETTINGS) -> tuple[str, ...]:
    """The build machine's name (the line INSTANCE=), or none where the settings file is not there."""
    if not settings.is_file():
        return ()
    lines = [line for line in settings.read_text().splitlines() if line.startswith("INSTANCE=")]
    names = (line.removeprefix("INSTANCE=").strip().strip("\"'") for line in lines)
    return tuple(name for name in names if name)


def public_text_problems(text: str, machines: tuple[str, ...] | None = None) -> list[str]:
    problems = [f"internal number {hit.group()!r}" for hit in _INTERNAL_NUMBER.finditer(text)]
    problems += [f"private path or machine {hit.group()!r}" for hit in _PRIVATE.finditer(text)]
    names = our_machines() if machines is None else machines
    # Said without the name, so a failure prints none.
    problems += ["the build machine's name" for name in names if name.lower() in text.lower()]
    return problems


def published(text: str) -> str:
    """A page as it is published: its `<!-- UPDATE WHEN: ... -->` markers are stripped then (SOURCES.md)."""
    return re.sub(r"<!--.*?-->\n?", "", text, flags=re.DOTALL)


def test_the_changelog_keeps_the_public_texts_rules() -> None:
    # The list alone is asserted: a failure must not print the changelog's text (it may hold the name).
    problems = public_text_problems(published(CHANGELOG.read_text()))
    assert problems == []


def test_the_changelogs_rules_find_what_they_look_for(tmp_path: Path) -> None:
    assert public_text_problems("Fixed B667 (L1-T10, M5-T19, D1c-T2, Q49).") == [
        "internal number 'B667'",
        "internal number 'L1-T10'",
        "internal number 'M5-T19'",
        "internal number 'D1c-T2'",
        "internal number 'Q49'",
    ]
    assert public_text_problems("saved in /home/someone/x on example-box", ()) == [
        "private path or machine '/home/'",
        "private path or machine '-box'",
    ]
    # A made-up name stands for the build machine's here (B940).
    found = public_text_problems("built on Made-Up-Builder", ("made-up-builder",))
    assert found == ["the build machine's name"]
    settings = tmp_path / "cloud.env"
    settings.write_text('PROJECT=p\nINSTANCE="made-up-builder"\nZONE=z\n')
    assert our_machines(settings) == ("made-up-builder",)
    assert our_machines(tmp_path / "none.env") == ()
    assert published("a\n<!-- UPDATE WHEN: L1-T14 -->\nb\n") == "a\nb\n"
    assert public_text_problems("For 2- and 4-layer boards, KiCad 9.0 and 10.0, USB 2.0, 0.1.0.") == []


def test_the_changelog_links_only_pages_that_exist() -> None:
    """Its links are written for the public repo's layout (docs/<page>.md, as the README's): each one must be
    a public page (`publicpages`; in docs/public/ here, SOURCES.md's map), or a web address."""
    links = re.findall(r"\]\(([^)]+)\)", CHANGELOG.read_text())
    assert links
    for link in links:
        if link.startswith("https://"):
            continue
        assert link.startswith("docs/"), link
        name = link.removeprefix("docs/")
        assert name.removesuffix(".md") in publicpages.PAGES and publicpages.page(name).is_file(), link
