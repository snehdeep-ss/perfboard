"""The layout playbook (SK-T9, SK exit check 7): every rule has its four parts; every source names a page or a
section, or says "(practice)", and is on the sources' list; every check names tools that exist, with arguments
they take, or says "none yet"; each section fits in one answer; and what wasn't read at its source is left
out, with a note.
"""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Any

import pytest

from perfboard_mcp import playbook
from perfboard_mcp.engine import repo_root
from perfboard_mcp.server import PLAYBOOK_INSTRUCTIONS, build_server
from perfboard_mcp.tools import Workbench

LIMIT = 4096
SOURCES_LIST = repo_root() / "docs" / "research" / "calc-sources" / "README.md"

RULE = re.compile(
    r"^- \*\*Rule:\*\* (?P<rule>.+?)\n  - \*\*Why:\*\* (?P<why>.+?)\n  - \*\*Check:\*\* (?P<check>.+?)\n"
    r"  - \*\*Source:\*\* (?P<source>.+?)(?=\n- |\Z)",
    re.MULTILINE | re.DOTALL,
)
# A place in a document: a page, a numbered section, a named section, a figure, or a web article's last
# paragraph (not a BACKLOG item: the plans stay private, so a reader could not follow it).
PLACE = re.compile(r'p\. ?\d|§\d|section "|Figures? \d|last paragraph')
# A rule from practice: in general, or measured in perfboard's own runs (its plans stay private, so no file).
PRACTICE = ("(practice)", "(practice, measured by perfboard)")
# Sources are apart at "; ", but not inside a quoted section's name ("The plain drawing (M8b-T6; ...)").
OUTSIDE_QUOTES = re.compile(r'; (?=(?:[^"]*"[^"]*")*[^"]*$)')
# `tool`, what it looks at in brackets, then `with `argument` `value`` and a note in brackets.
CHECK = re.compile(r"`(\w+)`(?: \([^)]*\))?(?: with `(\w+)`(?: `(\w+)`)?)?(?: \(.*\))?")

pytestmark = pytest.mark.anyio


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


def rules(book: playbook.Name = "layout") -> list[tuple[str, dict[str, str]]]:
    """Every rule of one playbook, with its section's name and its parts on one line each."""
    found = []
    for name, text in playbook.sections(book).items():
        for match in RULE.finditer(text):
            parts = {key: " ".join(value.split()) for key, value in match.groupdict().items()}
            found.append((name, parts))
    return found


def what_it_takes(schema: Any) -> set[str]:
    """Every argument name and every allowed value in a tool's input schema."""
    found: set[str] = set()
    if isinstance(schema, dict):
        found.update(schema.get("properties", {}))
        found.update(value for value in schema.get("enum", []) if isinstance(value, str))
        for value in schema.values():
            found |= what_it_takes(value)
    elif isinstance(schema, list):
        for value in schema:
            found |= what_it_takes(value)
    return found


async def schemas() -> dict[str, dict[str, Any]]:
    """Each full-set tool's input schema, by name (no engine is started)."""
    tools = await build_server(Workbench(Path("."), Path("no-engine"), None), "full").list_tools()
    return {tool.name: tool.input_schema for tool in tools}


def test_every_rule_has_its_four_parts() -> None:
    assert len(rules()) >= 25
    for name, text in playbook.sections().items():
        if name == "order":
            continue
        written = len(re.findall(r"^- \*\*Rule:\*\*", text, re.MULTILINE))
        assert written > 0, name
        assert len(RULE.findall(text)) == written, name
        for part in ("Why", "Check", "Source"):
            assert len(re.findall(rf"^  - \*\*{part}:\*\* ", text, re.MULTILINE)) == written, (name, part)
        for bullet in re.findall(r"^- (.{0,12})", text, re.MULTILINE):
            assert bullet.startswith(("**Rule:**", "Left out:")), (name, bullet)


@pytest.mark.parametrize("book", ["layout", "schematic"])
def test_every_source_names_a_place_or_says_practice_and_is_on_the_list(book: playbook.Name) -> None:
    """Both playbooks (B951): a source of perfboard's own names a file and a section that are in the public
    tree too, so a reader there can follow it; a plan's section could not be followed."""
    listed = SOURCES_LIST.read_text()
    assert len(rules(book)) >= 25, book
    for name, parts in rules(book):
        # Quotes in pairs: one stray quote would hide every "; " after it from the split below.
        assert parts["source"].count('"') % 2 == 0, (name, parts["source"])
        for source in OUTSIDE_QUOTES.split(parts["source"]):
            if source in PRACTICE:
                continue
            assert PLACE.search(source), (name, source)
            if source.startswith("perfboard, "):
                file = repo_root() / source.split(", ")[1]
                assert file.is_file(), (name, source)
                text = file.read_text()
                for place in re.findall(r'section "([^"]+)"', source):
                    assert place in text, (name, source)
            else:
                assert source.split(",")[0] in listed, (name, source)


async def test_every_check_names_tools_that_exist_or_says_none_yet() -> None:
    tools = await schemas()
    for name, parts in rules():
        check = parts["check"]
        if check.startswith("none yet"):
            continue
        for clause in re.split(r"; |, (?=`)", check):
            found = CHECK.fullmatch(clause)
            assert found is not None, (name, clause)
            tool, argument, value = found.groups()
            assert tool in tools, (name, clause)
            if argument is not None:
                properties = tools[tool]["properties"]
                assert argument in properties, (name, clause)
                assert value is None or value in json.dumps(properties[argument]), (name, clause)


async def test_everything_named_in_backticks_is_a_tool_or_what_a_tool_takes() -> None:
    tools = await schemas()
    takes = what_it_takes(list(tools.values()))
    for word in set(re.findall(r"`(\w+)`", playbook.whole())):
        assert word in tools or word in takes, word


def test_each_section_fits_in_one_answer() -> None:
    assert len(playbook.answer("").encode()) <= LIMIT
    for name, text in playbook.sections().items():
        assert len(text.encode()) <= LIMIT, name
        assert playbook.answer(name) == text
    assert playbook.answer(" CRYSTALS ").startswith("## crystals: Crystals")
    with pytest.raises(ValueError, match="no section named 'x'; the sections: order, floor-plan"):
        playbook.answer("x")


def test_the_index_lists_every_section_and_gives_the_order_of_work() -> None:
    index = playbook.answer("")
    for name in playbook.sections():
        assert f"\n- {name}: " in index, name
    assert "## order: The order of work" in index
    assert "`place_parts`" in index and "`route_board`" in index and "`check_drc`" in index


def test_the_head_to_heads_and_d1cs_lessons_are_in_it() -> None:
    text = " ".join(playbook.whole().split())
    assert "then search again around them" in text  # head-to-head, point 4
    assert "`gap_mm`" in text  # D1c: room between parts
    assert "route it again from empty" in text  # B155, B211


def test_the_first_measurements_lessons_are_in_it() -> None:
    """SK-T10: the routes after one search, and the ones after small moves. Each line came from the review of
    the revision: a step that would have misled the AI."""
    sections = {name: " ".join(text.split()) for name, text in playbook.sections().items()}
    assert "search again from its result" in sections["order"]
    # Stopping must not block a fix a clean DRC can't show; `order` is what every run reads.
    assert "stop moving parts unless a rule in this playbook asks for it" in sections["order"]
    assert "stop moving parts unless a rule in this playbook asks for it" in sections["routing"]
    routing = sections["routing"]
    assert "Search more than once" in routing
    assert "the same lists and `gap_mm`" in routing  # each search stands alone
    assert "plus any part you have placed by hand since" in routing  # or the next search moves it again
    assert (
        "if they aren't better, `undo` with `steps` 1" in routing
    )  # a search doesn't compare with its start
    assert "more vias alone is not" in routing  # or the AI throws away good work
    assert "`undo` with `steps` 2 (the move and its route)" in routing  # the default keeps the moved part


def test_the_rules_that_keep_the_tools_honest_are_in_it() -> None:
    """Each came from the review of SK-T9: a step that would have misled the AI."""
    sections = {name: " ".join(text.split()) for name, text in playbook.sections().items()}
    assert "ask the user before any move" in sections["order"]  # routing is lost after a move
    assert "not your zones" in sections["order"]  # the search would throw the floor plan away
    assert "doesn't show the parts you list" in sections["lining-up"]  # what `marks` `fixed` outlines
    assert "doesn't pull a capacitor of 10 µF or more" in sections["decoupling"]  # bulk parts get no pair
    assert "never claim them" in sections["routing"]  # copper no tool can draw
    assert "The hot loop first" in sections["switching-regulators"]
    assert "very close to the IC" in sections["switching-regulators"]  # a catch diode is in a buck's hot loop
    assert "floor for heat, not for voltage drop or EMI" in sections["tracks"]
    assert "same `fixed` and `movable` lists" in sections["routing"]  # each search stands alone
    assert "a `movable` list moves only its parts" in sections["lining-up"]
    assert "stays where it is when the module moves" in sections["radio"]
    assert "never invent an input or a source" in sections["order"]
    # A calculator for every worked example's kind of number: the AI knows what it can size.
    for tool in (
        "track_width",
        "regulator_heat",
        "crystal_caps",
        "average_current",
        "power_budget",
        "battery_life",
    ):
        assert f"`calc_{tool}`" in sections["order"], tool


def test_the_instructions_name_it_for_the_full_set_only() -> None:
    bench = Workbench(Path("."), Path("no-engine"), None)
    assert "layout_playbook" in (build_server(bench, "full").instructions or "")
    plain = build_server(bench, "plain").instructions or ""
    assert "layout_playbook" not in plain and "calc_" not in plain


async def test_the_arm_without_it_has_all_the_other_tools_and_no_word_of_it() -> None:
    """SK-T10's control: the only difference between the two arms is the playbook."""
    bench = Workbench(Path("."), Path("no-engine"), None)
    full, without = build_server(bench, "full"), build_server(bench, "full-no-playbook")
    full_tools = {tool.name for tool in await full.list_tools()}
    without_tools = {tool.name for tool in await without.list_tools()}
    assert full_tools - without_tools == {"layout_playbook"} and not without_tools - full_tools
    assert not await without.list_prompts()
    assert "layout_playbook" not in (without.instructions or "")
    assert (full.instructions or "") == (without.instructions or "") + PLAYBOOK_INSTRUCTIONS


def test_what_wasnt_read_at_its_source_is_left_out_with_a_note() -> None:
    sections = playbook.sections()
    assert "Left out" not in sections["switching-regulators"]  # ADI's article is read now
    assert "Left out: other u-blox modules' numbers" in sections["radio"]
    assert "no measured number yet" in sections["floor-plan"]


def test_it_is_plain_markdown_for_any_model() -> None:
    assert "claude" not in playbook.whole().lower()
