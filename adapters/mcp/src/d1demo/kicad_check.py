"""Exit check 20's second half: KiCad's own `kicad-cli pcb drc`, built from our pinned KiCad, on the finished
board as saved, next to our DRC counts, type by type (as scripts/drc-crosscheck.sh does for the test boards).
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import tempfile
from collections import Counter
from pathlib import Path
from typing import Any

from perfboard_mcp.engine import repo_root

# Built by scripts/d1-demo.sh (the targets kicad-cli and pcbnew_kiface in our build folder).
KICAD_CLI = repo_root() / "build" / "Release" / "kicad" / "kicad-cli"
# The footprint library checks: when D1's demo was made the engine couldn't run them (no library table,
# BACKLOG B1), so they are left out of both sides (the page says how many kicad-cli found). History since
# M5-T6: the engine now runs them against the project's own table; the name and the rule stay so the saved
# demo reads the same.
ENGINE_SKIPPED = {"lib_footprint_issues", "lib_footprint_mismatch"}
# A full DRC of One-Air-Max takes seconds; this only stops a kicad-cli that hangs.
_TIMEOUT_S = 10 * 60


class KicadCliError(RuntimeError):
    """A kicad-cli run that failed, with its own error text."""


def kicad_cli_counts(board_folder: Path, board_name: str) -> dict[str, int]:
    """kicad-cli's DRC of `board_folder/board_name`, as counts by type (excluded findings counted too), run on
    a copy in a fresh folder with its own KiCad settings, so nothing is written next to the board."""
    with tempfile.TemporaryDirectory(prefix="perfboard-d1-kicad-cli-") as scratch:
        work = Path(scratch)
        copy = work / "board"
        shutil.copytree(board_folder, copy)
        for name in ("config", "cache", "docs"):
            (work / name).mkdir()
        report = work / "drc.json"
        environment = dict(os.environ)
        environment.update(
            KICAD_RUN_FROM_BUILD_DIR="1",  # find _pcbnew.kiface and KiCad's data in the build folder
            KICAD_CONFIG_HOME=str(work / "config"),
            KICAD_CACHE_HOME=str(work / "cache"),
            KICAD_DOCUMENTS_HOME=str(work / "docs"),
            KICAD_DRC_VIOLATION_LIMIT="100000",  # as the engine: KiCad's limit lifted (patch 0008)
        )
        command = [str(KICAD_CLI), "pcb", "drc", "--format", "json", "--severity-all",
                   "--severity-exclusions", "--all-track-errors", "--units", "mm",
                   "-o", str(report), str(copy / board_name)]  # fmt: skip
        done = subprocess.run(
            command,
            env=environment,
            capture_output=True,
            text=True,
            timeout=_TIMEOUT_S,
            stdin=subprocess.DEVNULL,
            check=False,
        )
        if not report.is_file():
            detail = (done.stderr.strip().splitlines() or ["no error text"])[-1]
            raise KicadCliError(
                f"kicad-cli wrote no report for {board_name} (exit {done.returncode}): {detail}"
            )
        found = json.loads(report.read_text())
    counts = Counter(
        item["type"] for item in found.get("violations", []) + found.get("unconnected_items", [])
    )
    return dict(sorted(counts.items()))


def compare(ours: dict[str, int], theirs: dict[str, int], capped: list[str]) -> list[dict[str, Any]]:
    """One row per type either side found (the engine's skipped types left out): both counts, and whether they
    agree. Both sides run the same KiCad, so a type KiCad stopped counting must stop at the same number too.
    """
    rows = []
    for kind in sorted((set(ours) | set(theirs)) - ENGINE_SKIPPED):
        our_count, their_count = ours.get(kind, 0), theirs.get(kind, 0)
        rows.append({"type": kind, "ours": our_count, "kicad_cli": their_count, "capped": kind in capped,
                     "agrees": our_count == their_count})  # fmt: skip
    return rows


def left_out(theirs: dict[str, int]) -> dict[str, int]:
    """What kicad-cli found of the types compare() leaves out."""
    return {kind: count for kind, count in theirs.items() if kind in ENGINE_SKIPPED}
