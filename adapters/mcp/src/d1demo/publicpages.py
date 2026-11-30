"""The pages a user reads (the public pages), found in this repo and in the public tree alike (B940).

Here they live in docs/public/. The script that makes the public repo (it stays private) moves them: the
README to the top, the others to docs/, and docs/public/ is gone. Code and tests that read a public page take
its path from here, so they work in both trees.
"""

from __future__ import annotations

from pathlib import Path

from perfboard_mcp.engine import repo_root

README = "README.md"
# The pages beside the README, by name, in the order of that script's PAGES list (a test keeps the two lists,
# and the pages in docs/public/, the same where the script is).
PAGES = ("install", "first-five-minutes", "limits", "safety", "demo", "known-problems", "schematic")


def page(name: str, root: Path | None = None) -> Path:
    """A public page by its file name (`README.md`, `demo.md`, ...): in docs/public/ where that folder is
    there, else where the public tree puts it."""
    top = repo_root() if root is None else root
    inside = top / "docs" / "public"
    if inside.is_dir():
        return inside / name
    return top / name if name == README else top / "docs" / name


def pages(root: Path | None = None) -> list[Path]:
    """Every public page, the README first."""
    return [page(name, root) for name in (README, *(f"{name}.md" for name in PAGES))]
