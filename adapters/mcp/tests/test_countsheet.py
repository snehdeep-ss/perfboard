"""The count sheet (M7b-T3): the placements asked for, the held-out refusal, the VOID check, the saved rows
and the table, and a whole run with the engine's parts swapped for fakes. No engine."""

from __future__ import annotations

import asyncio
import dataclasses
import json
import re
from pathlib import Path
from typing import Any

import pytest
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from d1demo import countsheet
from d1demo.boards import BAR_BOARDS, BOARDS, HELD_OUT_SEEDS, DemoBoard
from d1demo.countsheet import (
    Placement,
    RefusedError,
    SavedRows,
    SourceInfo,
    earlier_sheet,
    freerouting_rows,
    parse_placements,
    plan,
    problems,
    saved_row_problem,
    sheet,
)
from d1demo.cycle import route_job
from d1demo.demo import EngineCommitError
from perfboard_mcp.engine import default_engine_binary

CONTROL, SEED1, SEED2 = Placement(), Placement(1), Placement(2)


def run(
    board: str, placement: Placement, repeat: int, track_list: str = "aaaaaaaa11", **more: Any
) -> dict[str, Any]:
    """A record like the sheet's runs: one finished run."""
    base: dict[str, Any] = {
        "board": board,
        "placement": placement.name,
        "repeat": repeat,
        "unrouted": 1,
        "vias": 40,
        "track_mm": 2500.04,
        "drc": {"by_type": {"clearance": 2}, "errors_by_type": {"clearance": 2}},
        "step_ms": 6810.0,
        "tracks_sha256": track_list,
        "may_have_hit_time_limit": False,
        "rip_up_cut_short": False,
    }
    return {**base, **more}


MADE = {
    "made": "2026-11-12 10:00 UTC",
    "machine": "a machine",
    "engine_path": "/x/perfboard-engine",
    "engine_commit": "abc1234",
    "kicad_commit": "137344c0",
    "checkout_head": "def5678",
    "checkout_dirty": False,
    "jobs": 4,
}


def freerouting_row(unrouted: int, vias: int, **more: Any) -> dict[str, Any]:
    """A saved route bar row made by Freerouting: a session hash and no track list hash."""
    base: dict[str, Any] = {
        "unrouted": unrouted,
        "vias": vias,
        "session_sha256": "5e55105a",
        "tracks_sha256": "",
    }
    return {**base, **more}


def saved_seed(seed: int, unrouted: int, vias: int, hpwl: float = 2069.9, **more: Any) -> dict[str, Any]:
    base: dict[str, Any] = {
        "kind": "ours",
        "seed": seed,
        "job_fields": {},
        "placement": {"hpwl_after_mm": hpwl},
    }
    return freerouting_row(unrouted, vias, **{**base, **more})


# --- the placements asked for ---


def test_placements_are_the_engineers_and_seed_numbers() -> None:
    assert parse_placements("control,1,2,3") == [CONTROL, SEED1, SEED2, Placement(3)]
    assert [p.name for p in parse_placements("2, control ,2")] == ["seed 2", "control"]  # no repeats
    for bad in ("0", "seed", "-1", "1.5", "", "²", "\u0661"):  # a superscript and an Arabic-Indic digit
        with pytest.raises(RefusedError):
            parse_placements(bad)


def fake_boards(*keys: str) -> dict[str, DemoBoard]:
    """Boards the plan can name; only their keys count here."""
    return {key: BOARDS["multichannel"] for key in keys}


def test_the_default_plan_is_the_engineers_and_three_seeds_per_board() -> None:
    planned = plan(fake_boards("multichannel", "one-air-max"), None, None)
    assert [(key, p.name) for key, p in planned] == [
        (key, name)
        for key in ("multichannel", "one-air-max")
        for name in ("control", "seed 1", "seed 2", "seed 3")
    ]


def test_the_default_plan_leaves_the_seeds_of_a_flagged_board_out() -> None:
    """M7b's held-out board (flagged `seeds_held_out`) keeps only its engineer's placement by default, so a
    sheet with no --placements routes nine placements (M7b's ten, less the board dropped in 2026-11)."""
    planned = plan(BAR_BOARDS, None, None)
    assert [(key, p.name) for key, p in planned if key == "kit-dev-coldfire"] == [
        ("kit-dev-coldfire", "control")
    ]
    assert len(planned) == 9


def test_the_held_out_rows_are_one_air_maxs_seeds_4_and_5() -> None:
    """M7c's Q32 a: one list, in boards.py, for the count sheet and the via sheet."""
    assert dict(HELD_OUT_SEEDS) == {"one-air-max": frozenset({4, 5})}


@pytest.mark.parametrize("seed", [4, 5])
def test_a_held_out_seed_is_refused_by_name(seed: int) -> None:
    for available in (fake_boards("multichannel"), fake_boards("multichannel", "one-air-max")):
        with pytest.raises(RefusedError) as raised:  # even if the board is not there yet
            plan(available, ["one-air-max"], [Placement(seed)])
        message = str(raised.value)
        assert "one-air-max" in message and f"seed {seed}" in message
        assert "Q32 a" in message and "M7c-T9" in message


def test_a_held_out_seed_is_refused_even_next_to_allowed_rows() -> None:
    with pytest.raises(RefusedError):
        plan(
            fake_boards("multichannel", "one-air-max"),
            ["multichannel", "one-air-max"],
            parse_placements("control,1,4"),
        )


def test_the_seeds_of_m7bs_held_out_boards_are_visible_now_and_one_air_maxs_others_too() -> None:
    """The M7c plan: kit-dev-coldfire's seeds were routed once in M7b's measured run, so they are visible;
    One-Air-Max's seeds other than 4 and 5 stay visible."""
    planned = plan(BAR_BOARDS, ["kit-dev-coldfire", "one-air-max"], parse_placements("control,1,3,6"))
    assert len(planned) == 8
    assert plan(BAR_BOARDS, ["kit-dev-coldfire"], [CONTROL]) == [("kit-dev-coldfire", CONTROL)]


def test_an_unknown_board_is_refused_and_a_held_out_board_missing_from_boards_py_too() -> None:
    with pytest.raises(RefusedError, match="unknown board `nosuch`"):
        plan(fake_boards("multichannel"), ["nosuch"], [CONTROL])
    with pytest.raises(
        RefusedError, match="unknown board `kit-dev-coldfire`"
    ):  # its control: allowed, but no board yet
        plan(fake_boards("multichannel"), ["kit-dev-coldfire"], [CONTROL])


# --- the VOID check ---


def test_two_equal_hashes_are_fine_and_two_different_ones_are_void() -> None:
    planned = [("multichannel", CONTROL), ("multichannel", SEED1)]
    good = [run("multichannel", p, n) for _, p in planned for n in (1, 2)]
    assert problems(planned, good) == []
    bad = [*good[:2], run("multichannel", SEED1, 1), run("multichannel", SEED1, 2, track_list="bbbbbbbb22")]
    found = problems(planned, bad)
    assert len(found) == 1 and "multichannel seed 1" in found[0] and "different track lists" in found[0]
    assert "`aaaaaaaa`" in found[0] and "`bbbbbbbb`" in found[0]


def test_a_failed_run_makes_the_sheet_void() -> None:
    planned = [("one-air-max", CONTROL)]
    failed = {
        "board": "one-air-max",
        "placement": "control",
        "repeat": 2,
        "failed": {"code": "TIME", "message": ""},
    }
    found = problems(planned, [run("one-air-max", CONTROL, 1), failed])
    assert found == ["one-air-max control: run 2 failed (TIME)"]


def test_a_board_named_twice_is_planned_once() -> None:
    planned = plan(fake_boards("multichannel"), ["multichannel", "multichannel"], [CONTROL, SEED1])
    assert [(key, p.name) for key, p in planned] == [("multichannel", "control"), ("multichannel", "seed 1")]


def test_the_flag_in_boards_py_only_trims_the_default_placements() -> None:
    flagged = dataclasses.replace(BOARDS["multichannel"], seeds_held_out=True)
    assert [p.name for _, p in plan({"newboard": flagged}, None, None)] == ["control"]
    assert plan({"newboard": flagged}, ["newboard"], [SEED1]) == [("newboard", SEED1)]  # named: routed
    assert plan({"newboard": BOARDS["multichannel"]}, None, [SEED1])  # unflagged: allowed


def test_three_or_more_runs_are_compared_too_and_a_missing_hash_is_void() -> None:
    planned = [("multichannel", CONTROL)]
    three = [run("multichannel", CONTROL, n, track_list="b" if n == 3 else "a") for n in (1, 2, 3)]
    assert "different track lists" in problems(planned, three)[0]
    same = [run("multichannel", CONTROL, n) for n in (1, 2, 3)]
    assert problems(planned, same) == []
    for hash_value in ("", None):  # two runs with an empty or null hash are not "equal"
        empty = [run("multichannel", CONTROL, n, tracks_sha256=hash_value) for n in (1, 2)]
        found = problems(planned, empty)
        assert len(found) == 1 and "no track list hash" in found[0]
    absent = [run("multichannel", CONTROL, n) for n in (1, 2)]
    for one in absent:
        del one["tracks_sha256"]
    assert "no track list hash" in problems(planned, absent)[0]
    text = sheet("loom-x", MADE, planned, empty, {})
    assert "**VOID:" in text and "VOID: differ" not in text and "(x2, equal)" not in text


def test_a_placement_with_one_run_so_far_is_not_void() -> None:
    assert problems([("multichannel", CONTROL)], [run("multichannel", CONTROL, 1)]) == []
    assert problems([("multichannel", CONTROL)], []) == []


# --- the saved rows ---


def write_lines(path: Path, rows: list[dict[str, Any]]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("".join(json.dumps(row) + "\n" for row in rows))


def test_freerouting_rows_come_from_the_boards_files_and_skip_failed_runs(tmp_path: Path) -> None:
    bar = tmp_path / "multichannel"
    write_lines(bar / "control" / "runs.jsonl", [
        {"kind": "control", "run": 1, "failed": {"code": "X"}},
        {"kind": "control", "run": 2, "unrouted": 5, "vias": 69},
    ])  # fmt: skip
    write_lines(bar / "t7-quiet" / "runs.jsonl", [
        {"kind": "ours", "seed": 1, "unrouted": 0, "vias": 72},
        {"kind": "ours", "seed": 2, "unrouted": 0, "vias": 66},
    ])  # fmt: skip
    found = freerouting_rows("multichannel", tmp_path)
    assert {name: (row["unrouted"], row["vias"]) for name, row in found.rows.items()} == {
        "control": (5, 69),
        "seed 1": (0, 72),
        "seed 2": (0, 66),
    }
    assert [source.file for source in found.sources] == [
        "multichannel/control/runs.jsonl",
        "multichannel/t7-quiet/runs.jsonl",
    ]
    assert freerouting_rows("one-air-max", tmp_path) == SavedRows()  # nothing saved: no rows, no error


def test_a_board_without_named_files_uses_the_route_bars_own_folders(tmp_path: Path) -> None:
    write_lines(
        tmp_path / "newboard" / "control" / "runs.jsonl",
        [{"kind": "control", "run": 1, "unrouted": 3, "vias": 9}],
    )
    write_lines(
        tmp_path / "newboard" / "ours" / "runs.jsonl", [{"kind": "ours", "seed": 3, "unrouted": 4, "vias": 8}]
    )
    assert set(freerouting_rows("newboard", tmp_path).rows) == {"control", "seed 3"}


def test_a_bad_json_line_is_refused_with_its_place(tmp_path: Path) -> None:
    path = tmp_path / "newboard" / "control" / "runs.jsonl"
    path.parent.mkdir(parents=True)
    path.write_text('{"kind": "control", "run": 1}\nnot json\n')
    with pytest.raises(RefusedError, match=r"runs.jsonl:2: not JSON"):
        freerouting_rows("newboard", tmp_path)


def test_a_saved_row_is_shown_only_if_it_is_freerouting_s_and_the_same_placement() -> None:
    """The marker of a Freerouting row: a session hash, and no track list hash (a Loom row is the other way
    round)."""
    mine = run("multichannel", SEED1, 1, placement_facts={"hpwl_after_mm": 2069.9})
    assert saved_row_problem(SEED1, saved_seed(1, 0, 72), mine) is None
    assert saved_row_problem(CONTROL, freerouting_row(5, 69), run("multichannel", CONTROL, 1)) is None
    loom_row = saved_seed(1, 46, 0, session_sha256="", tracks_sha256="fd21521f")
    assert "not a Freerouting row" in str(saved_row_problem(SEED1, loom_row, mine))
    assert "not a Freerouting row" in str(saved_row_problem(CONTROL, loom_row, mine))
    assert "not a Freerouting row" in str(saved_row_problem(SEED1, {"unrouted": 0, "vias": 1}, mine))
    other_job = saved_seed(1, 0, 72, job_fields={"gap_nm": 0})
    assert 'job fields {"gap_nm": 0}' in str(saved_row_problem(SEED1, other_job, mine))
    assert "job fields" in str(saved_row_problem(SEED1, {**saved_seed(1, 0, 72), "job_fields": None}, mine))
    assert "another one (HPWL 2,011.0 mm, this run's 2,069.9 mm)" in str(
        saved_row_problem(SEED1, saved_seed(1, 0, 72, hpwl=2011.0), mine)
    )
    no_hpwl = {**saved_seed(1, 0, 72), "placement": {}}
    assert "no HPWL" in str(saved_row_problem(SEED1, no_hpwl, mine))
    old_run = run("multichannel", SEED1, 1)  # made before the facts were saved: not checked for the HPWL
    assert saved_row_problem(SEED1, saved_seed(1, 0, 72, hpwl=1.0), old_run) is None


def test_a_row_that_may_not_stand_beside_loom_is_a_dash_with_a_footnote() -> None:
    planned = [("multichannel", SEED1), ("multichannel", SEED2)]
    rows = [
        run("multichannel", p, n, placement_facts={"hpwl_after_mm": 2069.9})
        for _, p in planned
        for n in (1, 2)
    ]
    saved = SavedRows({"seed 1": saved_seed(1, 0, 72, hpwl=2011.0), "seed 2": saved_seed(2, 0, 66)})
    text = sheet("loom-x", MADE, planned, rows, {"multichannel": saved})
    first, second = table_lines(text)
    assert first[13:] == ["— [1]", "—"] and second[13:] == ["0", "66"]
    assert (
        "[1] multichannel seed 1: the saved Freerouting row is not shown: its placement is another one"
        in text
    )


def test_a_run_without_placement_facts_matches_by_seed_and_says_so() -> None:
    """Sheets made before the facts were saved (build/loom-count/loom-1.0/) still show their Freerouting
    rows."""
    planned = [("multichannel", SEED1), ("multichannel", SEED2)]
    rows = [run("multichannel", p, n) for _, p in planned for n in (1, 2)]
    saved = SavedRows({"seed 1": saved_seed(1, 0, 72), "seed 2": saved_seed(2, 0, 66)})
    text = sheet("loom-x", MADE, planned, rows, {"multichannel": saved})
    first, second = table_lines(text)
    assert first[13:] == ["0 [1]", "72"] and second[13:] == ["0 [1]", "66"]
    assert text.count("[1] This run's record was made before the placement's facts were saved") == 1


def test_a_table_made_by_an_engine_with_changes_keeps_the_dirty_mark(tmp_path: Path) -> None:
    """An engine built from changed files names its commit with "-dirty" (B825): the line is still read."""
    write_lines(tmp_path / "multichannel" / "control" / "runs.jsonl", [freerouting_row(5, 69)])
    (tmp_path / "multichannel" / "control" / "table.md").write_text(
        "# Route bar\n\nMade 2026-11-03 08:50 UTC, commit `c3991480-dirty`, Freerouting x.\n"
    )
    saved = freerouting_rows("multichannel", tmp_path)
    assert saved.sources == (
        SourceInfo("multichannel/control/runs.jsonl", "2026-11-03 08:50 UTC", "c3991480-dirty"),
    )


def test_the_sheet_says_where_the_freerouting_rows_come_from(tmp_path: Path) -> None:
    write_lines(tmp_path / "multichannel" / "control" / "runs.jsonl", [freerouting_row(5, 69)])
    (tmp_path / "multichannel" / "control" / "made.json").write_text(
        json.dumps({"made": "2026-11-03 08:50 UTC", "engine_commit": "c399148", "kicad_commit": "b1d58a59"})
    )
    write_lines(tmp_path / "multichannel" / "t7-quiet" / "runs.jsonl", [saved_seed(1, 0, 72)])
    (tmp_path / "multichannel" / "t7-quiet" / "table.md").write_text(
        "# Route bar\n\nMade 2026-11-03 08:50 UTC, commit `c399148` (with adapter changes), Freerouting x.\n"
    )
    saved = freerouting_rows("multichannel", tmp_path)
    assert saved.sources == (
        SourceInfo("multichannel/control/runs.jsonl", "2026-11-03 08:50 UTC", "c399148", "b1d58a59"),
        SourceInfo("multichannel/t7-quiet/runs.jsonl", "2026-11-03 08:50 UTC", "c399148", ""),
    )
    planned = [("multichannel", CONTROL)]
    text = sheet(
        "loom-x", MADE, planned, [run("multichannel", CONTROL, n) for n in (1, 2)], {"multichannel": saved}
    )
    assert "`multichannel/control/runs.jsonl` (made 2026-11-03 08:50 UTC, engine `c399148`, KiCad " in text
    assert "KiCad `b1d58a59`, NOT the `137344c0` of this sheet's engine)" in text  # a KiCad that differs
    assert (
        "`multichannel/t7-quiet/runs.jsonl` (made 2026-11-03 08:50 UTC, engine `c399148`, "
        "KiCad commit not recorded)" in text
    )
    same_kicad = SavedRows({}, (SourceInfo("a/runs.jsonl", "2026-11-10", "b7e9f01", "137344c0"),))
    again = sheet("loom-x", MADE, planned, [], {"multichannel": same_kicad})
    assert "KiCad `137344c0`)" in again and "NOT" not in again


def test_a_folder_with_neither_made_json_nor_table_gets_the_files_own_date(tmp_path: Path) -> None:
    write_lines(tmp_path / "newboard" / "control" / "runs.jsonl", [freerouting_row(3, 9)])
    (source,) = freerouting_rows("newboard", tmp_path).sources
    assert re.fullmatch(r"\d{4}-\d\d-\d\d", source.made) and source.engine_commit == ""


def test_an_earlier_sheet_is_read_by_board_and_placement(tmp_path: Path) -> None:
    write_lines(
        tmp_path / "old" / "runs.jsonl",
        [
            run("multichannel", CONTROL, 2, vias=45, unrouted=2),
            run("multichannel", CONTROL, 1, vias=44, unrouted=3),
        ],
    )
    found = earlier_sheet("old", tmp_path)
    assert found[("multichannel", "control")]["vias"] == 44  # repeat 1 comes first, however they are saved
    with pytest.raises(RefusedError, match="--compare nope"):
        earlier_sheet("nope", tmp_path)


# --- the table ---


def table_lines(text: str) -> list[list[str]]:
    """The rows of the sheet's table, cell by cell, without the header and rules."""
    rows = [line for line in text.splitlines() if line.startswith("| ")]
    return [[cell.strip() for cell in row.strip("|").split("|")] for row in rows[1:]]


def test_the_sheet_shows_a_row_per_placement_with_freerouting_beside_it() -> None:
    planned = [("multichannel", CONTROL), ("multichannel", SEED1)]
    rows = [
        run("multichannel", p, n, unrouted=0 if p.seed else 4, vias=44 if p.seed is None else 39)
        for _, p in planned
        for n in (1, 2)
    ]
    freerouting = {"multichannel": SavedRows({"control": freerouting_row(5, 69)})}
    text = sheet("loom-x", MADE, planned, rows, freerouting)
    assert "VOID" not in text and "Not complete" not in text
    assert "Engine: `/x/perfboard-engine`, commit `abc1234`" in text
    first, second = table_lines(text)
    assert first[:3] == ["multichannel", "engineer's", "4"] and first[3] == "n/a" and first[4] == "44"
    assert first[5] == "2,500.0" and first[6] == "clearance 2"
    assert first[7] == "`aaaaaaaa` (x2, equal)" and first[8] == "no" and first[9] == "6.8 / 6.8"
    assert first[10:13] == ["n/a", "n/a", "n/a"]  # a run made before Loom's counts came over gRPC
    assert first[13:] == ["5", "69"]  # Freerouting's row
    assert second[1] == "seed 1" and second[13:] == ["—", "—"]  # none saved


def test_loom_s_own_counts_are_shown_and_a_left_that_is_not_kicad_s_says_so() -> None:
    """M7b-T9: Loom's own count of what is left beside KiCad's, what each stage drew, what our check refused
    and the cross-check (protobuf's JSON leaves the zeros out)."""
    planned = [("multichannel", CONTROL), ("multichannel", SEED1), ("multichannel", SEED2)]
    clean = {"drawn_first_pass": 474, "drawn_in_passes": 17, "cross_check": {"pieces": 812}}
    odd = {
        "drawn_first_pass": 400,
        "drawn_in_passes": 3,
        "drawn_fallback": 1,
        "fallback_tries": 2,
        "failed": 2,
        "own_check_refused": 3,
        "refused_by_walls": 1,
        "refused_by_own_via": 2,
        "no_access": 6,
        "cross_check": {"pieces": 700, "differences": 4},
    }
    rows = [
        *(run("multichannel", CONTROL, n, unrouted=0, loom=clean) for n in (1, 2)),
        *(run("multichannel", SEED1, n, unrouted=1, loom=odd) for n in (1, 2)),
        *(run("multichannel", SEED2, n, unrouted=0, loom={"drawn_first_pass": 9}) for n in (1, 2)),
    ]
    text = sheet("loom-x", MADE, planned, rows, {})
    first, second, third = table_lines(text)
    assert first[3] == "0" and first[10:13] == ["474 + 17 + 0 (0 tries)", "0", "0 of 812 pieces"]
    assert second[3] == "2, NOT KiCad's 1"
    assert second[10:13] == [
        "400 + 3 + 1 (2 tries)",
        "3 (walls 1, copper 0, own via 2); no access 6",
        "4 of 700 pieces",
    ]
    assert third[12] == "not checked"
    # The Check line names what to look at; it never voids the sheet.
    assert "VOID" not in text
    check = next(line for line in text.splitlines() if line.startswith("**Check:"))
    assert "multichannel control" not in check
    assert "multichannel seed 1: Loom's own count 2, NOT KiCad's 1, cross-check differences 4 of 700" in check
    assert "multichannel seed 2: cross-check not run" in check


def test_loom_s_left_counts_the_connections_not_tried_too() -> None:
    """M7b-T9 (the review): Loom's own count of what is left is failed + not_tried, as the kernel's tests add
    them; KiCad's count after the refill holds both."""
    planned = [("multichannel", CONTROL), ("multichannel", SEED1)]
    loom = {"failed": 1, "not_tried": 2, "cross_check": {"pieces": 10}}
    rows = [
        *(run("multichannel", CONTROL, n, unrouted=3, loom=loom) for n in (1, 2)),
        *(run("multichannel", SEED1, n, unrouted=1, loom=loom) for n in (1, 2)),
    ]
    text = sheet("loom-x", MADE, planned, rows, {})
    first, second = table_lines(text)
    assert first[3] == "3 (1 left, 2 not tried)"
    assert second[3] == "3 (1 left, 2 not tried), NOT KiCad's 1"
    assert "multichannel control" not in text.split("**Check:")[1].splitlines()[0]


def test_the_check_line_says_when_a_cross_check_could_not_run_or_the_runs_counts_differ() -> None:
    planned = [("multichannel", CONTROL), ("multichannel", SEED1)]
    failed_check = {"cross_check": {"error": "KiCad | stopped\nhere"}}
    rows = [
        *(run("multichannel", CONTROL, n, unrouted=0, loom=failed_check) for n in (1, 2)),
        run("multichannel", SEED1, 1, unrouted=0, loom={"searches": 5, "cross_check": {"pieces": 3}}),
        run("multichannel", SEED1, 2, unrouted=0, loom={"searches": 6, "cross_check": {"pieces": 3}}),
    ]
    text = sheet("loom-x", MADE, planned, rows, {})
    assert "VOID" not in text  # the hashes are equal
    check = next(line for line in text.splitlines() if line.startswith("**Check:"))
    assert "multichannel control: cross-check could not run: KiCad / stopped here" in check
    assert "multichannel seed 1: the runs gave other Loom counts" in check
    assert table_lines(text)[0][12] == "could not run: KiCad / stopped here"  # one cell, one line


def test_the_sheet_says_void_at_the_top_when_the_hashes_differ() -> None:
    planned = [("multichannel", CONTROL)]
    rows = [run("multichannel", CONTROL, 1), run("multichannel", CONTROL, 2, track_list="cccccccc33")]
    text = sheet("loom-x", MADE, planned, rows, {})
    assert text.splitlines()[2].startswith("**VOID:")
    assert "different track lists" in text.splitlines()[2]
    assert "VOID: differ" in table_lines(text)[0][7]


def test_a_partial_sheet_says_what_it_waits_for_and_a_failed_row_says_failed() -> None:
    planned = [("multichannel", CONTROL), ("multichannel", SEED1), ("multichannel", SEED2)]
    failed = {
        "board": "multichannel",
        "placement": "seed 2",
        "repeat": 1,
        "failed": {"code": "TIME", "message": ""},
    }
    rows = [run("multichannel", CONTROL, 1), run("multichannel", CONTROL, 2), failed]
    text = sheet("loom-x", MADE, planned, rows, {})
    assert "Not complete: still waiting for multichannel seed 1, multichannel seed 2" in text
    cells = table_lines(text)
    assert cells[1][2] == "waiting" and cells[2][2] == "failed"
    assert all(len(row) == len(cells[0]) for row in cells)  # a row with no run is as wide as the others
    assert "**VOID: multichannel seed 2: run 1 failed (TIME).**" in text


def test_the_earlier_sheets_left_and_vias_stand_beside_loom_and_a_possible_limit_is_flagged() -> None:
    planned = [("multichannel", CONTROL), ("multichannel", SEED1)]
    rows = [run("multichannel", CONTROL, n, rip_up_cut_short=True) for n in (1, 2)]
    earlier = {("multichannel", "control"): {"unrouted": 0, "vias": 44}}
    text = sheet("loom-x", MADE, planned, rows, {}, earlier, "loom-1.0")
    assert "| loom-1.0 left | loom-1.0 vias |" in text
    cells = table_lines(text)
    assert cells[0][-2:] == ["0", "44"] and cells[0][8] == "MAYBE"
    assert cells[1][-2:] == ["", ""] and len(cells[1]) == len(cells[0])  # no run yet: still as wide
    assert "A clock limit may have fired" in text


def test_the_earlier_sheets_cells_are_shown_as_they_are_saved() -> None:
    planned = [("multichannel", CONTROL), ("multichannel", SEED1)]
    rows = [run("multichannel", p, n) for _, p in planned for n in (1, 2)]
    earlier = {("multichannel", "control"): {"unrouted": 7, "vias": 50}}
    cells = table_lines(sheet("loom-x", MADE, planned, rows, {}, earlier, "old"))
    assert cells[0][-2:] == ["7", "50"] and cells[1][-2:] == ["—", "—"]


def test_the_sheet_says_when_a_boards_drc_ran_on_a_copy_with_dangling_checks_on() -> None:
    planned = [("one-air-max", CONTROL), ("multichannel", CONTROL)]
    made = {
        **MADE,
        "boards_with_dangling_turned_on": {
            "one-air-max": ["track_dangling", "via_dangling"],
            "multichannel": [],
        },
    }
    text = sheet("loom-x", made, planned, [], {})
    assert (
        "one-air-max's project ignores track_dangling, via_dangling: its runs were checked on a copy" in text
    )
    assert "multichannel's project ignores" not in text
    assert "project ignores" not in sheet("loom-x", MADE, planned, [], {})


def test_the_sheet_s_text_is_in_three_parts() -> None:
    """The heading, the rows and the footnotes (the sheet was one 82-line function)."""
    parts = [countsheet._heading, countsheet._row_line, countsheet._footnotes]
    assert all(callable(part) for part in parts)
    lines = sheet("loom-x", MADE, [("multichannel", CONTROL)], [], {}).splitlines()
    assert lines[0] == "# Loom count sheet: loom-x" and lines[-1].startswith("**Freerouting**")


# --- the whole run, with the engine's parts swapped for fakes ---


def fake_engine(
    monkeypatch: pytest.MonkeyPatch,
    tmp_path: Path,
    differ: bool = False,
    switches: list[bool | None] | None = None,
) -> tuple[list[tuple[str, str, int]], Path]:
    """Swaps what starts an engine: one_run, engine_commit, with_dangling_checked, provenance and the folders.
    Returns the runs made and the engine file; `switches`, if given, gets each run's fallback switch."""
    made: list[tuple[str, str, int]] = []

    async def one_run(
        board: DemoBoard, placement: Placement, repeat: int, fallback: bool | None = None
    ) -> dict[str, Any]:
        made.append((board.key, placement.name, repeat))
        if switches is not None:
            switches.append(fallback)
        other = differ and placement.seed == 1 and repeat == 2
        return run(board.key, placement, repeat, track_list="dddddddd44" if other else "aaaaaaaa11")

    async def engine_commit(_board: DemoBoard) -> dict[str, str]:
        return {"engine_commit": "feed123", "kicad_commit": "cafe456"}

    def with_dangling_checked(board: DemoBoard, _scratch: Path) -> tuple[DemoBoard, list[str]]:
        return board, ["track_dangling"] if board.key == "one-air-max" else []

    checkout = {"made": "2026-11-12 10:00 UTC", "machine": "a machine", "engine_commit": "def5678",
                "engine_dirty": True}  # fmt: skip
    monkeypatch.setattr(countsheet, "one_run", one_run)
    monkeypatch.setattr(countsheet, "engine_commit", engine_commit)
    monkeypatch.setattr(countsheet, "with_dangling_checked", with_dangling_checked)
    monkeypatch.setattr(countsheet, "provenance", lambda: checkout)
    monkeypatch.setattr(countsheet, "OUT_DIR", tmp_path / "out")
    monkeypatch.setattr(countsheet, "ROUTE_BAR_DIR", tmp_path / "bar")
    monkeypatch.setenv("PERFBOARD_ENGINE", "unset")
    engine = tmp_path / "perfboard-engine"
    engine.write_text("")
    return made, engine


def test_run_sheet_routes_each_placement_twice_and_the_sheet_has_the_engines_commit(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    made, engine = fake_engine(monkeypatch, tmp_path)
    planned = plan(BAR_BOARDS, ["multichannel", "one-air-max"], [CONTROL, SEED1])
    path, void = asyncio.run(countsheet.run_sheet("fake-1", planned, 2, None, engine))
    assert void == [] and path == tmp_path / "out" / "fake-1" / "sheet.md"
    assert sorted(made) == sorted(
        (key, name, repeat)
        for key in ("multichannel", "one-air-max")
        for name in ("control", "seed 1")
        for repeat in (1, 2)
    )  # four placements, each twice
    text = path.read_text()
    assert f"Engine: `{engine}`, commit `feed123` (its journal header; KiCad `cafe456`)" in text
    assert "Checkout's HEAD when the sheet was made: `def5678` (with changes not committed)" in text
    assert "VOID" not in text and "Not complete" not in text
    assert "one-air-max's project ignores track_dangling" in text
    folder = path.parent
    saved = json.loads((folder / "made.json").read_text())  # the sheet's provenance is kept
    assert saved["engine_commit"] == "feed123" and saved["checkout_head"] == "def5678"
    assert saved["engine_path"] == str(engine) and saved["boards_with_dangling_turned_on"]["one-air-max"]
    assert len((folder / "runs.jsonl").read_text().splitlines()) == 8


def test_main_exits_1_when_two_runs_of_a_placement_differ(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    made, engine = fake_engine(monkeypatch, tmp_path, differ=True)
    code = countsheet.main(
        [
            "--label",
            "fake-2",
            "--boards",
            "multichannel",
            "--placements",
            "control,1",
            "--engine",
            str(engine),
        ]
    )
    captured = capsys.readouterr()
    assert code == 1 and len(made) == 4
    assert "**VOID: multichannel seed 1: the runs gave different track lists" in captured.out
    assert "VOID: multichannel seed 1" in captured.err


def test_a_board_named_twice_on_the_command_line_is_routed_twice_over_not_four_times(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    made, engine = fake_engine(monkeypatch, tmp_path)
    code = countsheet.main(
        [
            "--label",
            "fake-3",
            "--boards",
            "multichannel,multichannel",
            "--placements",
            "1",
            "--engine",
            str(engine),
        ]
    )
    assert code == 0 and len(made) == 2  # one placement, twice


def test_a_bad_saved_line_or_an_engine_with_no_commit_leaves_the_label_free(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    made, engine = fake_engine(monkeypatch, tmp_path)
    bad = tmp_path / "bar" / "multichannel" / "control" / "runs.jsonl"
    bad.parent.mkdir(parents=True)
    bad.write_text("not json\n")
    args = [
        "--label",
        "fake-4",
        "--boards",
        "multichannel",
        "--placements",
        "control",
        "--engine",
        str(engine),
    ]
    with pytest.raises(SystemExit):
        countsheet.main(args)
    assert "runs.jsonl:1: not JSON" in capsys.readouterr().err
    assert not (tmp_path / "out" / "fake-4").exists() and made == []  # nothing made, the label is free
    bad.unlink()

    async def no_commit(_board: DemoBoard) -> dict[str, str]:
        raise EngineCommitError("the engine's journal header has no engine_commit")

    monkeypatch.setattr(countsheet, "engine_commit", no_commit)
    with pytest.raises(SystemExit):
        countsheet.main(args)
    assert "no engine_commit" in capsys.readouterr().err
    assert not (tmp_path / "out" / "fake-4").exists() and made == []


def test_main_reads_the_board_list_at_run_time_and_names_the_engine(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    """A board added to boards.py later is seen; the engine named is the one the adapter will start."""
    monkeypatch.setitem(BAR_BOARDS, "newboard", BOARDS["multichannel"])
    monkeypatch.setattr(countsheet, "OUT_DIR", tmp_path)
    monkeypatch.setenv("PERFBOARD_ENGINE", "unset")
    engine = tmp_path / "perfboard-engine"
    engine.write_text("")
    seen: list[Any] = []

    async def fake_run(
        label: str, planned: list[Any], jobs: int, earlier: str | None, path: Path, *, fallback: str | None
    ) -> Any:
        seen.append((label, [(k, p.name) for k, p in planned], jobs, earlier, path, fallback))
        sheet_path = tmp_path / "sheet.md"
        sheet_path.write_text("a sheet\n")
        return sheet_path, ["x: void"]

    monkeypatch.setattr(countsheet, "run_sheet", fake_run)
    code = countsheet.main(
        ["--label", "t-1.0", "--boards", "newboard", "--placements", "control,2", "--engine", str(engine)]
    )
    assert code == 1  # a void sheet exits non-zero
    assert seen == [("t-1.0", [("newboard", "control"), ("newboard", "seed 2")], 4, None, engine, None)]
    assert default_engine_binary() == engine  # the adapter starts this one
    assert "a sheet" in capsys.readouterr().out


def test_main_refuses_a_held_out_seed_before_anything_runs(capsys: pytest.CaptureFixture[str]) -> None:
    with pytest.raises(SystemExit) as stopped:
        countsheet.main(["--label", "never-made", "--boards", "one-air-max", "--placements", "control,5"])
    assert stopped.value.code == 2
    assert "held out" in capsys.readouterr().err
    assert not (countsheet.OUT_DIR / "never-made").exists()


def test_main_refuses_a_non_ascii_digit_with_the_sheets_own_message(
    capsys: pytest.CaptureFixture[str],
) -> None:
    with pytest.raises(SystemExit) as stopped:
        countsheet.main(["--label", "never-made", "--boards", "multichannel", "--placements", "²"])
    assert stopped.value.code == 2
    assert "`²` is not `control` or a seed number" in capsys.readouterr().err


# --- M7b-T8: Loom's fallback switch (the user's Q17 a: gate G2's sheet is made both ways) ---


def test_a_route_job_names_the_fallback_only_when_asked() -> None:
    branch = pb.BranchRef(session_id="s", branch_id="main")
    unset = route_job(branch, "route it", "loom")
    assert not unset.HasField("loom_fallback")  # the engine's default
    for switch in (False, True):
        job = route_job(branch, "route it", "loom", switch)
        assert job.HasField("loom_fallback") and job.loom_fallback is switch
        assert job.clear_existing and job.router == "loom"


def test_the_fallback_word_reaches_every_run_and_the_sheet_says_it(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    switches: list[bool | None] = []
    _made, engine = fake_engine(monkeypatch, tmp_path, switches=switches)
    planned = plan(BAR_BOARDS, ["multichannel"], [CONTROL, SEED1])
    path, void = asyncio.run(countsheet.run_sheet("fake-off", planned, 2, None, engine, fallback="off"))
    assert void == [] and switches == [False] * 4
    assert "Router: Loom, its fallback off," in path.read_text()
    assert json.loads((path.parent / "made.json").read_text())["fallback"] == "off"

    switches.clear()
    path, _void = asyncio.run(countsheet.run_sheet("fake-unset", planned, 2, None, engine))
    assert switches == [None] * 4  # not named: the jobs say nothing
    assert "Router: Loom, its fallback not named, so the engine's default," in path.read_text()


def test_main_takes_on_or_off_for_the_fallback_and_nothing_else(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    switches: list[bool | None] = []
    _made, engine = fake_engine(monkeypatch, tmp_path, switches=switches)
    args = ["--boards", "multichannel", "--placements", "1", "--engine", str(engine)]
    assert countsheet.main(["--label", "fake-on", *args, "--fallback", "on"]) == 0
    assert switches == [True, True]
    with pytest.raises(SystemExit) as stopped:
        countsheet.main(["--label", "fake-maybe", *args, "--fallback", "maybe"])
    assert stopped.value.code == 2
    assert "--fallback" in capsys.readouterr().err


def test_a_fallback_try_with_the_fallback_off_goes_into_the_check_line() -> None:
    planned = [("multichannel", CONTROL)]
    tried = run("multichannel", CONTROL, 1, loom={"fallback_tries": 2})
    rows = [tried, run("multichannel", CONTROL, 2, loom={"fallback_tries": 2})]
    said = "the fallback tried something with --fallback off"
    assert any(said in item for item in countsheet.checks(planned, rows, "off"))
    assert not any(said in item for item in countsheet.checks(planned, rows, "on"))
    assert not any(said in item for item in countsheet.checks(planned, rows))
    quiet = [run("multichannel", CONTROL, k, loom={"fallback_tries": 0}) for k in (1, 2)]
    assert not any(said in item for item in countsheet.checks(planned, quiet, "off"))
