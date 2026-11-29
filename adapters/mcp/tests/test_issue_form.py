"""The GitHub issue form for a bug report (L1-T7, `.github/ISSUE_TEMPLATE/bug_report.yml`), parsed as YAML: it
says plainly that nothing is sent and that a zip with the user's board makes the design public, and it asks
for what the authors need (the steps, what was expected, `doctor`'s output, the zip or why there is none). The
form itself holds no address (GitHub shows it on the repo's own issue page). The page's settings
(`config.yml`) keep blank issues on and link only into the public repo, and the bug report's answer names the
same issue page as the README (BACKLOG B676 (a)).

PyYAML is a dev dependency of the adapter only (never the image's). Until `uv lock` has been run with network
and the venv synced, the venv does not have it and these tests skip (BACKLOG B676)."""

from __future__ import annotations

import re
from typing import Any

import pytest

from d1demo import publicpages
from perfboard_mcp import reporting
from perfboard_mcp.engine import repo_root

yaml = pytest.importorskip(
    "yaml", reason="PyYAML is not in the venv yet: run `uv lock`, then scripts/mcp-setup.sh"
)

PATH = repo_root() / ".github" / "ISSUE_TEMPLATE" / "bug_report.yml"
CONFIG_PATH = PATH.with_name("config.yml")
TEXT = PATH.read_text()
FORM: dict[str, Any] = yaml.safe_load(TEXT)
BODY: list[dict[str, Any]] = FORM["body"]
BY_ID = {item["id"]: item for item in BODY if "id" in item}
INTRO = BODY[0]["attributes"]["value"]


def test_the_form_has_the_keys_github_needs() -> None:
    assert set(FORM) == {"name", "description", "title", "labels", "body"}
    assert FORM["name"] == "Bug report" and FORM["labels"] == ["bug"]
    assert [item["type"] for item in BODY] == [
        "markdown", "textarea", "textarea", "textarea", "dropdown", "dropdown", "dropdown", "dropdown",
        "textarea", "textarea", "checkboxes",
    ]  # fmt: skip
    assert BODY[0]["type"] == "markdown" and "id" not in BODY[0]  # a markdown block has no id


def test_the_ids_are_unique_and_each_field_has_a_label() -> None:
    ids = [item["id"] for item in BODY if "id" in item]
    assert ids == [
        "steps", "expected", "doctor", "how-run", "claude", "system", "report-zip", "board-facts", "more",
        "read-the-zip",
    ]  # fmt: skip
    assert len(ids) == len(set(ids))
    for item in BODY[1:]:
        assert item["attributes"]["label"]
    required = {name for name, item in BY_ID.items() if item.get("validations", {}).get("required")}
    assert required == {"steps", "expected", "doctor", "how-run", "claude", "system", "report-zip"}


def test_it_says_plainly_what_is_sent_and_what_a_public_issue_shows() -> None:
    assert "**perfboard sends nothing.**" in INTRO
    assert 'ask Claude: "make a bug report"' in INTRO
    assert "perfboard-out/report-1.zip" in INTRO
    assert "Open it with any zip tool and read every file before you attach it." in INTRO
    assert (
        "**This issue is public. If you attach a zip with your board in it, everyone can read your design.**"
        in INTRO
    )
    assert '"make a bug report without my board"' in INTRO and "We cannot replay that one" in INTRO
    # "As opened" has its limit, and the files are not anonymous.
    assert "If one of them changed on disk while the session ran" in INTRO
    assert "your project's name is still inside them" in INTRO


def test_it_asks_for_what_the_authors_need() -> None:
    steps = BY_ID["steps"]["attributes"]["description"]
    assert "A step that was refused or failed changed nothing, so it is not in the report zip" in steps
    doctor = BY_ID["doctor"]["attributes"]
    assert "`doctor`" in doctor["label"] and doctor["render"] == "text"
    assert "If you cannot run it, say why." in doctor["description"]
    zip_field = BY_ID["report-zip"]
    assert zip_field["type"] == "dropdown"
    assert zip_field["attributes"]["options"] == [
        "Attached, with my board in it (I know this makes my design public)",
        "Attached, made without my board (the changes and the versions only)",
        "Not attached, because my board must stay private",
        "Not attached, because I could not make one (say why below)",
        "Not attached, for another reason (say why below)",
    ]
    assert BY_ID["read-the-zip"]["attributes"]["options"] == [
        {"label": "If I attached a zip, I opened it and read every file in it first.", "required": False}
    ]


def test_there_is_no_address() -> None:
    assert "http" not in TEXT and "github.com" not in TEXT  # GitHub shows the form on the repo's own page


def readme_issue_page() -> str:
    """The issue page the README sends the user to: one address, the same each time it is named."""
    readme = publicpages.page("README.md").read_text()
    found: set[str] = set(re.findall(r"<(https://github\.com/[^>\s]+/issues)>", readme))
    assert len(found) == 1, found
    return found.pop()


def test_the_bug_reports_answer_names_the_readmes_issue_page() -> None:
    issues = readme_issue_page()
    assert f"an issue on perfboard's GitHub page ({issues})" == reporting.ISSUES_PLACE


def test_the_issue_pages_settings_keep_blank_issues_and_link_only_into_the_public_repo() -> None:
    config: dict[str, Any] = yaml.safe_load(CONFIG_PATH.read_text())
    assert set(config) == {"blank_issues_enabled", "contact_links"}
    assert config["blank_issues_enabled"] is True  # a question or an idea does not fit the bug form
    repo = readme_issue_page().removesuffix("/issues")
    links = config["contact_links"]
    assert [link["name"] for link in links] == ["Known problems"]
    for link in links:
        assert set(link) == {"name", "url", "about"} and link["about"]
        assert link["url"].startswith(f"{repo}/blob/main/docs/"), link["url"]
        page = link["url"].removeprefix(f"{repo}/blob/main/docs/")
        assert page.removesuffix(".md") in publicpages.PAGES and publicpages.page(page).is_file(), page
