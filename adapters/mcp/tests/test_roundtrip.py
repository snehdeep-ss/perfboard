"""The board round trip's comparison (L1-T3, d1demo/roundtrip.py): lines grouped by kind, added, removed and
changed told apart, indentation and order counted on their own; no engine."""

from __future__ import annotations

from d1demo.roundtrip import Kind, compare, duplicate_ids, head, lines_in, teardrop_zones

ORIGINAL = """(kicad_pcb
\t(version 20241030)
\t(via
\t\t(at 1 2)
\t)
\t(segment
\t\t(start 0 0)
\t)
\t(gr_text "a")
)
"""


def test_each_kind_of_difference_is_counted_once_with_an_example() -> None:
    copy = """(kicad_pcb
\t(version 20241229)
\t(segment
\t\t(start 0 0)
\t)
\t(via
\t\t(at 1 2)
\t)
  (gr_text "a")
\t(dielectric_model constant)
)
"""
    reindented, kinds = compare(ORIGINAL, copy)
    assert reindented == 1  # the gr_text line, only its indentation
    assert kinds["kicad_pcb > version"] == Kind(0, 0, 1, "(version 20241030)  ->  (version 20241229)")
    assert kinds["kicad_pcb > dielectric_model"] == Kind(1, 0, 0, "+ (dielectric_model constant)")
    assert kinds["order"].changed > 0 and kinds["order"].example.startswith("line 2 of the kept lines: (via")
    assert set(kinds) == {"kicad_pcb > version", "kicad_pcb > dielectric_model", "order"}


def test_the_same_text_has_no_kinds() -> None:
    assert compare(ORIGINAL, ORIGINAL) == (0, {})


def test_a_lost_item_shows_as_removed() -> None:
    copy = ORIGINAL.replace("\t(via\n\t\t(at 1 2)\n\t)\n", "")
    _, kinds = compare(ORIGINAL, copy)
    assert kinds["kicad_pcb > via"] == Kind(0, 1, 0, "- (via")
    assert kinds["via > at"] == Kind(0, 1, 0, "- (at 1 2)")
    assert kinds["kicad_pcb > )"].removed == 1  # a closing bracket sits where its node opened


def test_a_line_s_kind_is_its_first_word() -> None:
    assert head('(property "Reference" "R1"') == "property"
    assert head(")") == ")"
    assert head('"a long text value"') == "text"


def test_each_line_knows_the_node_it_sits_in() -> None:
    assert lines_in(ORIGINAL)[:5] == [
        ("file", "(kicad_pcb"), ("kicad_pcb", "(version 20241030)"), ("kicad_pcb", "(via"),
        ("via", "(at 1 2)"), ("kicad_pcb", ")"),
    ]  # fmt: skip


def test_nets_numbered_again_compare_equal_and_an_item_on_another_net_does_not() -> None:
    """Review point 7: a net's number may change; an item that moved to another net is a real change."""
    original = '(kicad_pcb\n\t(net 0 "")\n\t(net 1 "GND")\n\t(net 2 "VCC")\n\t(via\n\t\t(net 2)\n\t)\n)\n'
    renumbered = '(kicad_pcb\n\t(net 0 "")\n\t(net 1 "VCC")\n\t(net 2 "GND")\n\t(via\n\t\t(net 1)\n\t)\n)\n'
    kinds = compare(original, renumbered)[1]
    assert "via > net" not in kinds and "kicad_pcb > net" not in kinds
    moved = renumbered.replace("\t\t(net 1)", "\t\t(net 2)")
    assert compare(original, moved)[1]["via > net"] == Kind(0, 0, 1, '(net "VCC")  ->  (net "GND")')
    named = '(kicad_pcb\n\t(via\n\t\t(net "VCC")\n\t)\n)\n'  # KiCad 10's form: no table, names
    assert compare(original, named)[1]["kicad_pcb > net"].removed == 3  # only the table, a format change


def test_duplicate_ids_and_teardrop_zones_are_counted() -> None:
    text = (
        "(kicad_pcb\n\t(zone\n\t\t(attr\n\t\t\t(teardrop\n\t\t\t\t(type padvia)\n\t\t\t)\n\t\t)\n"
        '\t\t(uuid "a")\n\t)\n\t(pad "1"\n\t\t(teardrops\n\t\t)\n\t\t(uuid "a")\n\t)\n'
        '\t(via\n\t\t(uuid "b")\n\t)\n)\n'
    )
    assert duplicate_ids(text) == {"a"}
    assert teardrop_zones(text) == 1
