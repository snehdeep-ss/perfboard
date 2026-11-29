"""The board file's tracks and their locks (B780: which old items a finding names). No KiCad, no engine."""

from __future__ import annotations

import pytest

from d1demo.boardfile import BoardFileError, kicad_id, track_locks

BOARD = """(kicad_pcb (version 20240108)
  (segment (start 1 1) (end 2 2) (width 0.2) (layer "F.Cu") (net 1) (uuid "AAA-1"))
  (segment (start 1 1) (end 2 2) (width 0.2) (layer "F.Cu") (net 1) (locked yes) (uuid "aaa-2"))
  (arc (start 1 1) (mid 2 2) (end 3 1) (width 0.2) (layer "F.Cu") (net 1) (uuid "aaa-3"))
  (via (at 5 5) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") locked (net 1) (uuid "aaa-4"))
  (via (at 6 6) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (tstamp "aaa-5"))
  (via (at 7 7) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
  (footprint "R" (uuid "aaa-6")))
"""


def test_every_track_arc_and_via_is_read_with_its_lock() -> None:
    assert track_locks(BOARD) == {
        "aaa-1": False,
        "aaa-2": True,
        "aaa-3": False,
        "aaa-4": True,
        "aaa-5": False,
    }


def _locks(item: str) -> dict[str, bool]:
    return track_locks(f"(kicad_pcb {item})")


def test_a_short_kicad_5_tstamp_is_the_id_kicad_makes_of_it() -> None:
    # kiid.cpp: 1 to 8 hex digits fill the last 4 bytes; the engine names the item by the full ID.
    seg = "(segment (start 1 1) (end 2 2) (width 0.2) (layer F.Cu) (net 1) (tstamp {}))"
    assert _locks(seg.format("5F000020")) == {"00000000-0000-0000-0000-00005f000020": False}
    assert _locks(seg.format("5f0")) == {"00000000-0000-0000-0000-0000000005f0": False}
    assert kicad_id("1234567") == "00000000-0000-0000-0000-000001234567"


def test_an_id_that_can_not_match_is_left_out() -> None:
    seg = "(via (at 1 1) (size 1) (drill 0.5) (net 1) {})"
    assert _locks(seg.format("(tstamp 0)")) == {}
    assert _locks(seg.format("(tstamp 00000000)")) == {}
    assert _locks(seg.format("")) == {}
    # not hex and not 8 digits: taken as it is, lower case (a full ID)
    full = "5F000020-0000-0000-0000-000000000001"
    assert _locks(seg.format(f'(uuid "{full}")')) == {full.lower(): False}


def test_the_lock_forms() -> None:
    seg = "(segment (start 1 1) (end 2 2) (uuid {}) {})"
    assert _locks(seg.format("xa", "locked")) == {"xa": True}  # the bare word
    assert _locks(seg.format("xb", "(locked yes)")) == {"xb": True}
    assert _locks(seg.format("xc", "(locked no)")) == {"xc": False}
    assert _locks(seg.format("xd", "(locked)")) == {"xd": True}  # no value: yes, as KiCad's parser reads it
    assert _locks(seg.format("xe", "")) == {"xe": False}


def test_items_that_share_an_id_count_as_locked_if_one_is() -> None:
    both = "(segment (uuid xa)) (segment (uuid xa) locked) (segment (uuid xb) locked) (segment (uuid xb))"
    assert _locks(both) == {"xa": True, "xb": True}


def test_a_text_that_is_no_board_is_refused() -> None:
    with pytest.raises(BoardFileError):
        track_locks("(kicad_sch)")
