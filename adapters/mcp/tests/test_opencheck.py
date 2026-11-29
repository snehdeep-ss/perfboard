"""Exit check 7's table (L1-T3, d1demo/opencheck.py): our counts from a board file's text, and the table that
says whether each saved board opened in KiCad 9.0 and 10.0 with our counts; no engine, no containers."""

from __future__ import annotations

import json
from pathlib import Path

from d1demo.opencheck import COUNTED, counts, table

BOARD = """(kicad_pcb (version 20241229)
  (footprint "R" (at 1 2) (fp_arc (start 0 0)))
  (segment (start 0 0) (end 1 1))
  (segment (start 1 1) (end 2 2))
  (arc (start 0 0) (mid 1 1) (end 2 0))
  (via (at 3 3))
  (zone (net 1) (filled_polygon (layer "F.Cu") (pts)) (filled_polygon (layer "B.Cu") (pts)))
  (zone (keepout (tracks not_allowed)))
)
"""
OURS = {"footprints": 1, "tracks": 2, "arcs": 1, "vias": 1, "zones": 2, "filled_polygons": 2}


def test_our_counts_are_the_boards_top_level_items_and_its_zones_fills() -> None:
    assert counts(BOARD) == OURS
    assert tuple(counts(BOARD)) == COUNTED


def write(out: Path, theirs: dict[str, object], version: int = 20241229) -> None:
    saved = "perfboard-out/b-1/b-1.kicad_pcb"
    (out / "boards" / "perfboard-out" / "b-1").mkdir(parents=True, exist_ok=True)
    (out / "boards" / saved).write_text(f'(kicad_pcb (version {version}) (uuid "a") (uuid "b"))\n')
    (out / "boards" / "original.kicad_pcb").write_text('(kicad_pcb (version 20241229) (uuid "a"))\n')
    row = {
        "board": "b",
        "saved": saved,
        "original": "original.kicad_pcb",
        "route": "routed",
        "answer": "",
        "counts": OURS,
        "drc": {"clearance": 2},
    }
    (out / "ours.json").write_text(json.dumps([row]))
    for release in ("9.0", "10.0"):
        fact = {"file": saved, "kicad": release, **theirs}
        (out / f"facts-{release}.jsonl").write_text(json.dumps(fact) + "\n")
        (out / f"drc-{release}-b.json").write_text(json.dumps({"violations": [{"type": "clearance"}]}))


def test_the_table_passes_only_when_every_board_opens_with_our_counts(tmp_path: Path) -> None:
    write(tmp_path, {"opens": True, **OURS})
    text, good = table(tmp_path)
    assert good and "opens, counts equal (9.0)" in text and "| clearance | 2 | 1 | 1 |" in text
    write(tmp_path, {"opens": True, **OURS, "vias": 0})
    text, good = table(tmp_path)
    assert not good and "counts DIFFER" in text
    write(tmp_path, {"opens": False, "error": "Failed to load board"})
    text, good = table(tmp_path)
    assert not good and "does NOT open: Failed to load board" in text


def test_a_board_saved_for_kicad_10_must_be_refused_by_kicad_9(tmp_path: Path) -> None:
    """pic_programmer's file is newer than KiCad 9.0's, so save_board saves it for 10.0, which 9.0 refuses."""
    write(tmp_path, {"opens": False, "error": "LoadBoard gave no board"}, 20260206)
    saved = "perfboard-out/b-1/b-1.kicad_pcb"
    opened = {"file": saved, "kicad": "10.0", "opens": True, **OURS}
    (tmp_path / "facts-10.0.jsonl").write_text(json.dumps(opened) + "\n")
    text, good = table(tmp_path)
    assert good
    assert "| refused, as it must be (file 20260206) | opens, counts equal (10.0) |" in text
    (tmp_path / "facts-9.0.jsonl").write_text(json.dumps({**opened, "kicad": "9.0"}) + "\n")
    text, good = table(tmp_path)
    assert not good and "OPENS a 20260206 file" in text


def test_a_board_kept_in_the_newest_format_fails_the_check(tmp_path: Path) -> None:
    """B487's case: the user's KiCad 9 board saved in the newest format can't be opened by the user at all."""
    write(tmp_path, {"opens": False, "error": "Failed to load board"}, 20261031)
    text, good = table(tmp_path)
    assert not good and "NOT saved for a KiCad release (file 20261031)" in text


def test_an_id_written_twice_in_the_saved_file_fails_the_check(tmp_path: Path) -> None:
    """Review point 2: two items with one ID in the user's file (an export's ID drawn again)."""
    write(tmp_path, {"opens": True, **OURS})
    saved = tmp_path / "boards" / "perfboard-out/b-1/b-1.kicad_pcb"
    saved.write_text('(kicad_pcb (version 20241229) (uuid "a") (uuid "b") (uuid "b"))\n')
    text, good = table(tmp_path)
    assert not good and "1 IDs written twice" in text
