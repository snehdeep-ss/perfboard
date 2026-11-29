"""KiCad's submodule for the tests that read its files (B940). Where it is not fetched (a fresh git worktree,
or the public snapshot, whose `third_party/kicad` is an empty folder) those tests skip with a plain line;
after `scripts/bootstrap.sh` they run."""

from __future__ import annotations

import pytest

from perfboard_mcp.engine import repo_root

KICAD = repo_root() / "third_party" / "kicad"

needs_kicad = pytest.mark.skipif(
    not (KICAD / "include").is_dir(), reason="KiCad's submodule is not fetched (scripts/bootstrap.sh)"
)
