"""Whether the schematic part is here (schematicpart.py, 0.2.0): the worker beside the engine, found by
starting it with no words. No engine and no KiCad run: a small script stands in for the worker."""

from __future__ import annotations

from pathlib import Path

import pytest

from perfboard_mcp import schematicpart


def engine_in(folder: Path) -> Path:
    """The engine's path in `folder` (only its folder is read: the engine itself is never started here)."""
    return folder / "perfboard-engine"


def worker(folder: Path, script: str) -> Path:
    path = folder / "perfboard-schematic"
    path.write_text(f"#!/bin/sh\n{script}\n")
    path.chmod(0o755)
    return path


def test_the_worker_is_looked_for_beside_the_engine(tmp_path: Path) -> None:
    assert schematicpart.worker_beside(engine_in(tmp_path)) == tmp_path / "perfboard-schematic"


def test_no_worker_is_missing(tmp_path: Path) -> None:
    assert schematicpart.find(engine_in(tmp_path)) == schematicpart.SchematicPart("missing")


def test_a_worker_that_prints_its_usage_is_here(tmp_path: Path) -> None:
    worker(tmp_path, "printf 'usage:\\n  perfboard-schematic netlist ...\\n' >&2; exit 2")
    assert schematicpart.find(engine_in(tmp_path)) == schematicpart.SchematicPart("here")


@pytest.mark.parametrize(
    ("script", "why"),
    [
        ("exit 127", "it did not start (exit 127)"),  # a library missing: the loader's own exit code
        ("echo 'usage:' >&2; exit 0", "it did not start (exit 0)"),  # not the worker's answer
        ("echo 'something else' >&2; exit 2", "it did not start (exit 2)"),
    ],
)
def test_a_worker_that_does_not_answer_with_its_usage_is_broken(
    tmp_path: Path, script: str, why: str
) -> None:
    worker(tmp_path, script)
    assert schematicpart.find(engine_in(tmp_path)) == schematicpart.SchematicPart("broken", why)


def test_a_worker_that_can_not_be_run_is_broken(tmp_path: Path) -> None:
    worker(tmp_path, "exit 2").chmod(0o644)
    part = schematicpart.find(engine_in(tmp_path))
    assert part.state == "broken"
    assert part.why == "it could not be run (PermissionError)"


def test_the_words_name_the_switch_and_no_path(tmp_path: Path) -> None:
    here = schematicpart.SchematicPart("here")
    assert schematicpart.words(here, in_container=True) == (
        "the schematic part is here (perfboard-schematic); its tools are off unless you start the image as "
        "`mcp --schematic`"
    )
    assert schematicpart.words(here, in_container=False).endswith("start the adapter with --schematic")
    worker(tmp_path, "exit 9")
    broken = schematicpart.find(engine_in(tmp_path))
    assert schematicpart.words(broken, in_container=False) == (
        "the schematic part is broken: perfboard-schematic is beside the engine, but it did not start "
        "(exit 9)"
    )
    assert str(tmp_path) not in schematicpart.words(broken, in_container=False)
    assert schematicpart.fix(in_container=True) == "pull the image again."
    assert "perfboard-schematic" in schematicpart.fix(in_container=False)
