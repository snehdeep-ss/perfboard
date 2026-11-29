"""The public pages' places, here and in the public tree (B940). No engine."""

from __future__ import annotations

import re
from pathlib import Path

import pytest

from d1demo import publicpages
from perfboard_mcp.engine import repo_root

# The script that makes the public tree stays private (the user, 2026-11-29, B945 part 3), so it is only here.
SNAPSHOT_SCRIPT = repo_root() / "scripts" / "make-public-snapshot.sh"
# The public tree's sign: it has no docs/public/ (its pages are moved out of it). Keyed on the folder, not on
# the script, so a script renamed here still fails.
IN_THIS_REPO = (repo_root() / "docs" / "public").is_dir()


def test_every_public_page_is_there() -> None:
    found = publicpages.pages()
    assert [page.name for page in found] == ["README.md", *(f"{name}.md" for name in publicpages.PAGES)]
    assert all(page.is_file() for page in found)


@pytest.mark.skipif(not IN_THIS_REPO, reason="the public tree has no docs/public/ and no snapshot script")
def test_the_list_is_the_snapshot_scripts() -> None:
    """The script moves the pages its PAGES list names; a page only one list names would be found in one tree
    only."""
    listed = re.search(r"^PAGES=\(([^)]*)\)$", SNAPSHOT_SCRIPT.read_text(), re.MULTILINE)
    assert listed is not None, "the script's PAGES line changed its form: read it again"
    assert tuple(listed.group(1).split()) == publicpages.PAGES


def test_the_list_is_every_page_of_docs_public_but_the_leads_notes() -> None:
    """In this repo a new page in docs/public/ fails here until the list (and the script's) names it."""
    inside = repo_root() / "docs" / "public"
    if not IN_THIS_REPO:
        pytest.skip("the public tree has no docs/public/ (its pages are checked by the first test)")
    there = {page.name for page in inside.glob("*.md")} - {"SOURCES.md"}
    assert there == {page.name for page in publicpages.pages()}


def test_the_public_tree_puts_the_readme_at_the_top_and_the_others_in_docs(tmp_path: Path) -> None:
    (tmp_path / "docs").mkdir()
    assert publicpages.page("README.md", tmp_path) == tmp_path / "README.md"
    assert publicpages.page("demo.md", tmp_path) == tmp_path / "docs" / "demo.md"
    (tmp_path / "docs" / "public").mkdir()
    assert publicpages.page("README.md", tmp_path) == tmp_path / "docs" / "public" / "README.md"
    assert publicpages.page("demo.md", tmp_path) == tmp_path / "docs" / "public" / "demo.md"
