"""The lines of exit check 2 for the launch board bar (L1-T8b): each of a to g reads pass, MISS, not judged
yet or n/a, from made-up runs. No engine."""

from __future__ import annotations

import json
from pathlib import Path
from typing import Any

import pytest
from launch_examples import (
    OPEN,
    answer_text,
    finding,
    hung,
    item,
    physics,
    refused,
    run,
    shipped,
    with_cli,
    with_kinds,
)

from d1demo import barlines
from d1demo.barlines import (
    MISS,
    NA,
    NO,
    NOT_YET,
    PASS,
    REFUSAL_COLUMNS,
    YES,
    RefusalColumn,
    Verdict,
    check_page,
    duration_s,
    line_a,
    line_b,
    line_c,
    line_c_engine,
    line_d,
    line_e,
    line_f,
    line_physics,
    load_baseline,
    other_left_numbers,
    refused_for_copper,
    refused_packed_tighter,
    row_lines,
    run_kind,
    run_limit_s,
)
from perfboard_mcp import answers

ENG, OURS = "engineer's", "ours"


def pair(
    first: dict[str, Any] | None = None, second: dict[str, Any] | None = None, **more: Any
) -> list[dict[str, Any]]:
    """The two runs of a row: the same record, run 1 and run 2."""
    placement = more.pop("placement", ENG)
    return [first or run(placement, 1, **more), second or run(placement, 2, **more)]


def test_a_pad_whose_name_holds_a_dot_is_its_parts() -> None:
    # The run t8b2 (esp32-poe): a resistor array's pad "3.1" ("RM1.3.1") is RM1's, as KiCad's finding says.
    assert barlines.by_parts("+3.3VLAN", "RM1.3.1", "zone@1,2") == ("+3.3VLAN", "RM1", "copper")
    assert barlines.by_parts("N", "U1.4", "STITCH1@1a2b.1") == ("N", "STITCH1@1a2b", "U1")


# --- a: no hang ---


def test_a_passes_when_every_run_ends_within_its_limit() -> None:
    assert line_a(pair(), ENG).status == PASS


def test_a_misses_for_a_hung_run_and_says_hung() -> None:
    verdict = line_a([hung(), run(ENG, 2)], ENG)
    assert verdict.status == MISS
    assert "hung" in verdict.note and "failed" not in verdict.note
    assert run_kind(hung()) == "hung"


def test_a_misses_for_a_run_that_took_longer_than_its_limit_though_it_ended() -> None:
    long = run(ENG, 1, loads=[[0.0, 1.0], [run_limit_s(ENG) + 1, 1.0]])
    verdict = line_a([long, run(ENG, 2)], ENG)
    assert verdict.status == MISS and "ended after" in verdict.note


def test_a_reads_the_first_runs_hang_that_was_written_as_failed() -> None:
    failed = {
        "board": "sol",
        "placement": ENG,
        "repeat": 1,
        "failed": {"code": "UNAVAILABLE", "message": "x", "after_s": 9441.4},
    }
    assert line_a([failed, {**failed, "repeat": 2}], ENG).status == MISS
    assert duration_s(failed) == 9441.4


def test_a_is_not_judged_with_a_run_missing() -> None:
    assert line_a([run()], ENG).status == NOT_YET


def test_the_limit_is_the_budget_plus_60_seconds() -> None:
    assert run_limit_s(ENG) == answers.DEFAULT_ROUTE_S + 60
    assert run_limit_s(OURS) == answers.DEFAULT_ROUTE_S + answers.DEFAULT_PLACE_S + 60
    assert run_limit_s("as shipped") == 120


# --- b: the same result twice ---


def test_b_passes_for_the_same_placement_and_track_list() -> None:
    assert line_b(pair()).status == PASS


def test_b_misses_for_two_track_lists() -> None:
    verdict = line_b([run(ENG, 1), run(ENG, 2, tracks_sha256="ef" * 32)])
    assert verdict.status == MISS and "track lists differ" in verdict.note


def test_b_misses_for_two_placements() -> None:
    verdict = line_b([run(OURS, 1), run(OURS, 2, placement_sha256="00" * 32)])
    assert verdict.status == MISS and "placement digests differ" in verdict.note


def test_b_is_not_judged_without_a_placement_digest() -> None:
    old = [{k: v for k, v in run(ENG, n).items() if k != "placement_sha256"} for n in (1, 2)]
    assert line_b(old).status == NOT_YET


def test_b_misses_for_a_hung_or_failed_run() -> None:
    assert line_b([hung(), run(ENG, 2)]).status == MISS
    failed = {
        "board": "d",
        "placement": ENG,
        "repeat": 1,
        "failed": {"code": "UNAVAILABLE", "message": "", "after_s": 3},
    }
    assert "unavailable" in line_b([failed, run(ENG, 2)]).note


def test_b_passes_when_both_runs_refuse_the_same_way() -> None:
    assert line_b([refused(1), refused(2)]).status == PASS
    assert line_b([refused(1), refused(2, "another reason")]).status == MISS
    assert line_b([refused(1), run(OURS, 2)]).status == MISS


# --- c: the count is KiCad's, and named ---


def test_c_passes_for_a_right_answer() -> None:
    assert line_c_engine(pair()).status == PASS
    assert line_c_engine(pair(open_list=[])).status == PASS  # nothing left: "every connection is joined"


def test_c_misses_when_left_is_not_kicads_count() -> None:
    verdict = line_c_engine([run(ENG, 1, drc_unconnected=3), run(ENG, 2)])
    assert verdict.status == MISS and "not KiCad's DRC count 3" in verdict.note


def test_c_misses_when_a_named_connection_is_not_in_kicads_list() -> None:
    wrong = answer_text([("GND", "C1.2", "U1.4"), ("+3V3", "U9.9", "U9.8")])
    verdict = line_c_engine([run(ENG, 1, answer=wrong), run(ENG, 2)])
    assert verdict.status == MISS and "named connections are not in KiCad's list" in verdict.note


def test_c_misses_when_kicads_findings_are_another_set() -> None:
    # Same count, same nets, but KiCad's findings join other parts than the list does.
    joints = [["GND", "C1", "U1"], ["+3V3", "U1", "U7"]]
    verdict = line_c_engine([run(ENG, 1, drc_joints=joints), run(ENG, 2)])
    assert verdict.status == MISS and "by net and ends' parts" in verdict.note


def test_c_misses_when_the_list_is_not_as_long_as_left() -> None:
    verdict = line_c_engine([run(ENG, 1, open_list=OPEN[:1], drc_unconnected=2), run(ENG, 2)])
    assert verdict.status == MISS


def test_c_misses_when_the_answer_shows_another_number_that_reads_as_left() -> None:
    text = answer_text(OPEN) + "\nThe in-house router left 50 connections open"
    verdict = line_c_engine([run(ENG, 1, answer=text), run(ENG, 2)])
    assert verdict.status == MISS and "another number reads as left" in verdict.note
    assert other_left_numbers(answer_text(OPEN), 2) == []  # the real answer's lines are all right


def test_c_misses_when_the_answer_names_fewer_and_does_not_say_so() -> None:
    nets = [(f"N{n}", f"R{n}.1", f"R{n}.2") for n in range(30)]
    good = run(ENG, 1, open_list=nets)
    assert (
        line_c_engine([good, run(ENG, 2, open_list=nets)]).status == PASS
    )  # 20 named, "10 more not named here"
    lines = [line for line in good["answer"].splitlines() if "more not named here" not in line]
    named = [index for index, line in enumerate(lines) if line.startswith("- ")]
    cut = [line for index, line in enumerate(lines) if index not in named[15:]]  # 15 named, nothing said
    verdict = line_c_engine([{**good, "answer": "\n".join(cut)}, good])
    assert verdict.status == MISS and "names 15 of 30" in verdict.note


def test_c_is_not_judged_without_an_answer_in_the_file() -> None:
    old = [{k: v for k, v in run(ENG, n).items() if k != "answer"} for n in (1, 2)]
    verdict = line_c_engine(old)
    assert verdict.status == NOT_YET and "no route answer" in verdict.note


def test_c_has_nothing_to_judge_when_nothing_was_routed() -> None:
    assert line_c_engine([refused(1), refused(2)]).status == NA
    assert line_c_engine([hung(), hung(repeat=2)]).status == NA


# --- d: nothing wrong drawn by the router ---


def test_d_passes_when_the_route_made_no_new_finding() -> None:
    known = [finding("clearance", "R1", "R2")]
    assert line_d(pair(copper_findings=known), ENG, shipped(copper_findings=known)).status == PASS


def test_d_misses_for_a_new_finding_that_names_a_track() -> None:
    now = [finding("clearance", "R1", "uuid:new-track")]
    verdict = line_d(pair(copper_findings=now), ENG, shipped())
    assert verdict.status == MISS and verdict.note == "1 new: clearance 1"


def test_d_reads_the_same_count_on_other_items_as_new() -> None:
    # B617: the shipped board has 2 clearance findings on its own tracks; the route leaves 2, on Loom's.
    old = [finding("clearance", "R1", "uuid:a"), finding("clearance", "R2", "uuid:b")]
    now = [finding("clearance", "R1", "uuid:x"), finding("clearance", "R2", "uuid:y")]
    verdict = line_d(pair(copper_findings=now), ENG, shipped(copper_findings=old))
    assert verdict.status == MISS and verdict.note == "2 new: clearance 2"


def test_d_does_not_count_a_finding_that_names_no_track_via_or_pour() -> None:
    # Pad against pad, new: the placement's (line e), not the router's.
    now = [finding("clearance", "R1", "R2")]
    assert line_d(pair(copper_findings=now), ENG, shipped()).status == PASS


def test_d_on_our_placement_compares_with_the_board_as_placed() -> None:
    placed = [finding("clearance", "R1", "uuid:stale")]
    after_route = [finding("clearance", "R1", "uuid:stale")]  # the same finding: the placement's, not Loom's
    ours = pair(placement=OURS, placed_copper_findings=placed, copper_findings=after_route)
    assert line_d(ours, OURS, shipped()).status == PASS
    worse = pair(
        placement=OURS,
        placed_copper_findings=placed,
        copper_findings=[*after_route, finding("hole_clearance", "R3", "uuid:v")],
    )
    assert line_d(worse, OURS, shipped()).status == MISS


def test_d_is_not_judged_without_findings_by_items() -> None:
    old = [{k: v for k, v in run(ENG, n).items() if k != "copper_findings"} for n in (1, 2)]
    assert line_d(old, ENG, shipped()).status == NOT_YET
    assert (
        line_d(pair(), ENG, {k: v for k, v in shipped().items() if k != "copper_findings"}).status == NOT_YET
    )


# --- e: no silent bad placement ---


def test_e_passes_for_a_placement_that_adds_nothing() -> None:
    assert line_e(pair(placement=OURS), OURS, shipped()).status == PASS


def test_e_misses_for_a_new_short_between_parts() -> None:
    placed = [finding("shorting_items", "R31", "U5")]
    verdict = line_e(pair(placement=OURS, placed_copper_findings=placed), OURS, shipped())
    assert verdict.status == MISS and verdict.note == "1 new: shorting_items 1"


def test_e_reads_the_same_count_on_other_items_as_new() -> None:
    before = [finding("clearance", "R1", "uuid:old")]
    placed = [finding("clearance", "R1", "R9")]
    verdict = line_e(
        pair(placement=OURS, placed_copper_findings=placed), OURS, shipped(copper_findings=before)
    )
    assert verdict.status == MISS


def test_e_leaves_other_types_to_d() -> None:
    placed = [finding("starved_thermal", "R1", "uuid:zone")]
    assert line_e(pair(placement=OURS, placed_copper_findings=placed), OURS, shipped()).status == PASS


def test_e_is_n_a_for_the_engineers_placement_and_passes_a_refusal() -> None:
    assert line_e(pair(), ENG, shipped()).status == NA
    verdict = line_e([refused(1), refused(2)], OURS, shipped(), "cd" * 32)
    assert verdict.status == PASS and "refused" in verdict.note


def test_e_is_not_judged_without_findings_after_the_placement() -> None:
    old = [{k: v for k, v in run(OURS, n).items() if k != "placed_copper_findings"} for n in (1, 2)]
    assert line_e(old, OURS, shipped()).status == NOT_YET


def _near(kind: str, *items: str, old_track: str | None = None) -> dict[str, Any]:
    return {**finding(kind, *items), **({} if old_track is None else {"old_track": old_track})}


def test_e_sets_apart_findings_with_old_unlocked_tracks_and_says_how_many() -> None:
    # B780: pico-ice ours had 1,431 findings between moved parts and the old tracks the route clears.
    placed = [
        _near("clearance", "R1", "uuid:t1", old_track="unlocked"),
        _near("hole_clearance", "R2", "uuid:v1", old_track="unlocked"),
        _near("shorting_items", "R3", "uuid:t2", old_track="unlocked"),
    ]
    verdict = line_e(pair(placement=OURS, placed_copper_findings=placed), OURS, shipped())
    assert verdict.status == PASS and verdict.note == "set apart: 3 with old tracks the route clears"


def test_e_still_misses_a_finding_between_two_moved_parts_beside_set_apart_ones() -> None:
    placed = [
        _near("clearance", "R1", "uuid:t1", old_track="unlocked"),
        _near("shorting_items", "R31", "U5", old_track="none"),
    ]
    verdict = line_e(pair(placement=OURS, placed_copper_findings=placed), OURS, shipped())
    assert verdict.status == MISS
    assert verdict.note == "1 new: shorting_items 1; set apart: 1 with old tracks the route clears"


def test_e_still_misses_a_finding_with_a_locked_old_track() -> None:
    placed = [_near("clearance", "R1", "uuid:locked-track", old_track="locked")]
    verdict = line_e(pair(placement=OURS, placed_copper_findings=placed), OURS, shipped())
    assert verdict.status == MISS and verdict.note == "1 new: clearance 1"


def test_e_is_not_judged_for_a_run_with_no_record_of_old_tracks() -> None:
    placed = [finding("clearance", "R1", "uuid:t1")]
    older = [
        {k: v for k, v in run(OURS, n, placed_copper_findings=placed).items() if k != "old_tracks_known"}
        for n in (1, 2)
    ]
    verdict = line_e(older, OURS, shipped())
    assert verdict.status == NOT_YET and "no record of old tracks" in verdict.note


# --- f: nothing worse than the first run ---


def test_f_passes_when_no_more_is_left_than_the_first_run_left() -> None:
    baseline: dict[str, int | None] = {f"demo/{ENG}": 2}
    assert line_f(pair(), f"demo/{ENG}", baseline).status == PASS
    assert line_f(pair(open_list=OPEN[:1]), f"demo/{ENG}", baseline).status == PASS


def test_f_misses_when_more_is_left() -> None:
    verdict = line_f(pair(), f"demo/{ENG}", {f"demo/{ENG}": 1})
    assert verdict.status == MISS and "+1" in verdict.note


def test_f_judges_the_worse_of_the_two_runs() -> None:
    mixed = [run(ENG, 1, open_list=OPEN[:1]), run(ENG, 2)]
    assert line_f(mixed, f"demo/{ENG}", {f"demo/{ENG}": 1}).status == MISS


def _later_seed(**more: Any) -> dict[str, Any]:
    facts = run(OURS)["placement_facts"]
    return {
        **facts,
        "copper_check": {"outcome": "OUTCOME_CLEAN_LATER", "seeds_checked": 2, "winner_findings": 1},
        **more,
    }


def test_f_shows_beside_a_miss_that_the_search_passed_over_a_seed_and_the_verdict_stays() -> None:
    # B827: esp32-c3 ours: a clean later seed routes with 2 left where the first run had 0.
    runs = [run(OURS, n, placement_facts=_later_seed()) for n in (1, 2)]
    verdict = line_f(runs, f"demo/{OURS}", {f"demo/{OURS}": 1})
    assert verdict.status == MISS and verdict.note.startswith(
        "2 left; our first measured run of these boards left 1 (+1)"
    )
    assert "passed over a seed for 1 copper finding(s)" in verdict.note
    plain = line_f(pair(placement=OURS), f"demo/{OURS}", {f"demo/{OURS}": 1})
    assert (
        plain.status == MISS and plain.note == "2 left; our first measured run of these boards left 1 (+1)"
    )  # an older folder: no note


def test_f_says_nothing_of_a_passed_over_seed_when_the_row_is_not_worse() -> None:
    runs = [run(OURS, n, placement_facts=_later_seed()) for n in (1, 2)]
    assert (
        line_f(runs, f"demo/{OURS}", {f"demo/{OURS}": 2}).note
        == "2 left; our first measured run of these boards left 2"
    )


def test_e_is_not_judged_when_only_one_of_two_runs_has_a_record_of_old_tracks() -> None:
    placed = [finding("clearance", "R1", "uuid:t1")]
    known = run(OURS, 1, placed_copper_findings=[{**placed[0], "old_track": "unlocked"}])
    older = {k: v for k, v in run(OURS, 2, placed_copper_findings=placed).items() if k != "old_tracks_known"}
    assert line_e([known, older], OURS, shipped()).status == NOT_YET


def test_e_takes_the_note_and_the_miss_from_the_same_run() -> None:
    short = _near("shorting_items", "R31", "U5", old_track="none")
    apart = [_near("clearance", "R1", f"uuid:t{n}", old_track="unlocked") for n in range(5)]
    one = run(OURS, 1, placed_copper_findings=[short])
    two = run(OURS, 2, placed_copper_findings=[short, *apart])
    verdict = line_e([one, two], OURS, shipped())
    assert verdict.note == "1 new: shorting_items 1; set apart: 5 with old tracks the route clears"
    assert line_e([two, one], OURS, shipped()).note == verdict.note


def test_f_says_so_when_the_first_run_gave_no_count_or_the_placement_is_refused_now() -> None:
    baseline: dict[str, int | None] = {f"demo/{OURS}": None}
    assert line_f(pair(placement=OURS), f"demo/{OURS}", baseline).status == PASS
    verdict = line_f([refused(1), refused(2)], f"demo/{OURS}", {f"demo/{OURS}": 6})
    assert verdict.status == PASS and "refused now" in verdict.note and "no seed of 8" in verdict.note


def test_f_is_not_judged_without_the_first_run_file_or_row() -> None:
    assert line_f(pair(), f"demo/{ENG}", None).status == NOT_YET
    assert line_f(pair(), f"demo/{ENG}", {"other/x": 1}).status == NOT_YET


def test_the_baseline_is_read_from_its_file_and_a_missing_file_gives_none(tmp_path: Path) -> None:
    assert load_baseline(tmp_path / "nothing.json") is None
    (tmp_path / "bad.json").write_text("{")
    assert load_baseline(tmp_path / "bad.json") is None
    (tmp_path / "ok.json").write_text(json.dumps({"rows": {"a/ours": {"left": None}, "a/eng": {"left": 3}}}))
    assert load_baseline(tmp_path / "ok.json") == {"a/ours": None, "a/eng": 3}


def test_the_first_runs_numbers_are_the_t8_notes() -> None:
    baseline = load_baseline()
    assert baseline is not None and len(baseline) == 20
    # Rows of the T8 note: left on the engineer's placement, and on ours; None where the first run gave none.
    assert baseline["kit-dev-coldfire/engineer's"] == 37
    assert baseline["esp32-poe/engineer's"] == 30
    assert baseline["moteus-r5/engineer's"] == 16
    assert baseline["esp32-poe/ours"] == 75
    assert baseline["multichannel/ours"] == 6
    assert baseline["moteus-r5/ours"] is None
    assert baseline["sol-mainboard/engineer's"] is None and baseline["sol-mainboard/ours"] is None
    assert sum(value or 0 for key, value in baseline.items() if key.endswith("engineer's")) == 90


# --- g: the limits page ---

TABLE = "| Board | Left |\n|---|---|\n| a | 3 |\n| b | 0 |\n"


def test_g_says_no_page_yet_when_the_page_is_not_there(tmp_path: Path) -> None:
    verdict = check_page(TABLE, tmp_path / "limits.md", 1)
    assert verdict.status == NOT_YET and "no page yet" in verdict.note


def test_g_passes_for_the_same_cells(tmp_path: Path) -> None:
    page = tmp_path / "limits.md"
    page.write_text("# Limits\n\nHow to read it.\n\n" + TABLE + "\nAfter the table.\n")
    assert check_page(TABLE, page, 1).status == PASS


def test_g_misses_for_one_cell_that_differs(tmp_path: Path) -> None:
    page = tmp_path / "limits.md"
    page.write_text(TABLE.replace("| a | 3 |", "| a | 4 |"))
    verdict = check_page(TABLE, page, 1)
    assert verdict.status == MISS and verdict.note.startswith("1 cells differ")


def test_g_misses_for_a_missing_table_or_row(tmp_path: Path) -> None:
    page = tmp_path / "limits.md"
    page.write_text("| Board | Other |\n|---|---|\n| a | 3 |\n")
    assert check_page(TABLE, page, 1).status == MISS
    page.write_text("| Board | Left |\n|---|---|\n| a | 3 |\n")
    verdict = check_page(TABLE, page, 1)
    assert verdict.status == MISS and "rows" in verdict.note


# --- the columns not built yet ---


def test_no_cell_of_a_row_reads_not_built_yet() -> None:
    lines = row_lines(OURS, f"demo/{OURS}", shipped(), pair(placement=OURS), {})
    cells = [barlines.verdict_cell(lines["refusals"][column.title]) for column in REFUSAL_COLUMNS]
    assert cells == ["no", "no"]  # a placement that was made, and the run says no more of its copper check
    assert "not built" not in json.dumps(lines)
    # The physics is judged, not a column of its own task (L1-T8b), and the table shows it last.
    assert barlines.verdict_cell(lines["physics"]).startswith("pass: same bytes twice")
    assert barlines.LINES_HEAD.endswith("| Refused: packed tighter | Physics checks |")


# --- exit check 3: the physics ---


def test_the_physics_passes_with_the_same_bytes_twice_and_counts_the_findings() -> None:
    verdict = line_physics(pair(), ENG)
    assert verdict == Verdict(PASS, "same bytes twice; listed: return path 2, power loops 1, too thin 0")


def test_the_physics_says_what_return_path_only_counted() -> None:
    reports = physics()["reports"]
    counted = physics(reports=[{**reports[0], "counted": 7}, *reports[1:]])
    verdict = line_physics(pair(physics=counted), ENG)
    assert "return path 2 (likely fast; 5 more counted), power loops 1" in verdict.note


def test_a_failed_run_has_no_physics_answer_and_misses() -> None:
    failed = {**run(ENG, 2), "failed": {"code": "UNAVAILABLE", "message": "gone", "after_s": 3.0}}
    assert line_physics([run(ENG, 1), failed], ENG) == Verdict(
        MISS, "no answer: the run failed (unavailable)"
    )


def test_the_physics_on_a_refused_placement_reads_the_board_as_given() -> None:
    verdict = line_physics([refused(1), refused(2)], OURS)
    assert verdict.status == PASS and verdict.note.endswith("; the board as given (placement refused)")


def test_the_physics_misses_when_two_processes_give_different_bytes() -> None:
    other = run(ENG, 2, physics=physics(result_sha256="00" * 32))
    assert line_physics(pair(second=other), ENG) == Verdict(
        MISS, "the two engine processes gave different bytes"
    )
    other = run(ENG, 2, physics=physics(answer_sha256="00" * 32))
    assert line_physics(pair(second=other), ENG).status == MISS


def test_the_physics_misses_on_an_error() -> None:
    other = run(ENG, 2, physics={"error": "internal: it broke"})
    assert line_physics(pair(second=other), ENG) == Verdict(
        MISS, "the physics check failed in 1 of 2 runs: internal: it broke"
    )


def test_the_physics_misses_a_report_with_findings_and_no_source_or_heuristic() -> None:
    bare = physics(
        reports=[
            *physics()["reports"][:2],
            {"kind": "ANALYSIS_KIND_TOO_THIN", "findings": 3, "sources": 0, "heuristics": 0},
        ]
    )
    verdict = line_physics(pair(physics=bare), ENG)
    assert verdict == Verdict(MISS, "findings with no source or heuristic: too thin")


def test_the_physics_misses_a_kind_with_no_report() -> None:
    short = physics(reports=physics()["reports"][:2])
    assert line_physics(pair(physics=short), ENG) == Verdict(MISS, "no report for too thin")


def test_the_physics_of_an_older_run_or_a_hung_one_is_not_judged() -> None:
    older = [{k: v for k, v in r.items() if k != "physics"} for r in pair()]
    assert line_physics(older, ENG).status == NOT_YET
    assert line_physics([hung(ENG, 1), run(ENG, 2)], ENG).status == NA
    assert line_physics([run(ENG, 1)], ENG).status == NOT_YET


def test_a_column_is_read_by_its_reader() -> None:
    built = (RefusalColumn("Refused for copper", lambda runs, placement: Verdict(PASS, placement)),)
    lines = row_lines(OURS, f"demo/{OURS}", shipped(), pair(placement=OURS), {}, built)
    assert lines["refusals"] == {"Refused for copper": {"status": PASS, "note": OURS}}


def test_every_line_has_a_verdict_with_one_of_the_four_words() -> None:
    lines = row_lines(ENG, f"demo/{ENG}", shipped(), pair(), {f"demo/{ENG}": 2})
    assert list(lines["lines"]) == ["a", "b", "c", "c_engine", "d", "e", "f"]
    assert {v["status"] for v in lines["lines"].values()} <= {PASS, MISS, NOT_YET, NA}


# --- the numbers that read as left (item 8) ---

LEFT_FORMS = [
    "3 left",
    "left 3",
    "left: 3",
    "3 unrouted",
    "unrouted 3",
    "unrouted: 3",
    "3 open",
    "open 3",
    "3 not joined",
    "not joined 3",
    "3 not routed",
    "not routed: 3",
    "3 remaining",
    "remain 3",
    "3 more connections unrouted",
    "3 connections left",
]


@pytest.mark.parametrize("form", LEFT_FORMS)
def test_every_form_of_another_number_that_reads_as_left_is_caught(form: str) -> None:
    text = answer_text(OPEN) + f"\nthe router says: {form} here"
    assert other_left_numbers(text, 2) != []
    assert line_c_engine([run(ENG, 1, answer=text), run(ENG, 2)]).status == MISS


def test_the_real_answers_wordings_are_not_caught() -> None:
    text = answer_text(OPEN)
    assert "its plan did not draw 5 (KiCad's count above is what is left)" in text
    assert other_left_numbers(text, 2) == []


REVISION = "revision 4: routed; unrouted 2, ratsnest 1.5 mm, tracks 100 mm, vias 3"
LOOM = (
    "the router's own count: first pass 1, passes 2; "
    "its plan did not draw 5 (KiCad's count above is what is left)"
)


def test_the_revision_lines_unrouted_is_allowed_only_in_its_exact_form() -> None:
    assert other_left_numbers(REVISION, 2) == []
    assert other_left_numbers(REVISION.replace("unrouted 2", "unrouted 3"), 2) != []  # another number
    assert (
        other_left_numbers("note: " + REVISION.removeprefix("revision 4: "), 2) != []
    )  # not a revision line
    assert other_left_numbers(REVISION + ", 3 left", 2) != []  # the wording does not cover more


def test_the_routers_own_count_wording_is_allowed_only_in_its_exact_form() -> None:
    assert other_left_numbers(LOOM, 2) == []
    assert other_left_numbers(LOOM.replace("is what is left", "is what remains: 5 remaining"), 2) != []
    assert other_left_numbers(LOOM + "; left 5", 2) != []
    assert other_left_numbers(LOOM.replace("did not draw 5", "left 5"), 2) != []
    tried = LOOM.replace("draw 5 (", "draw 5 (3 tried, 2 not tried; ")
    assert other_left_numbers(tried, 2) == []  # the wording loom_counts writes when some were not tried


# --- 2c on the saved board, by kicad-cli (item 6) ---


def test_c_is_not_judged_without_kicad_cli_and_passes_with_its_report() -> None:
    assert line_c(pair()).status == NOT_YET and "kicad-cli was not run" in line_c(pair()).note
    both = [with_cli(run(ENG, 1)), with_cli(run(ENG, 2))]
    assert line_c(both).status == PASS


def test_c_sees_a_pad_number_that_the_engines_own_drc_can_not() -> None:
    # kicad-cli's report has the connection at pad 5 where the answer says pad 4: the engine's DRC names the
    # part only, so its column passes; the saved-board column misses.
    record = with_cli(run(ENG, 1))
    joints = [["GND", "C1.2", "U1.5"], *record["cli_joints"][1:]]
    wrong = {**record, "cli_joints": sorted(joints)}
    assert line_c_engine([wrong, run(ENG, 2)]).status == PASS
    verdict = line_c([wrong, with_cli(run(ENG, 2))])
    assert verdict.status == MISS and "kicad-cli" in verdict.note


def test_c_misses_when_kicad_clis_count_is_not_the_answers_left() -> None:
    record = with_cli(run(ENG, 1), cli_unconnected=3)
    verdict = line_c([record, with_cli(run(ENG, 2))])
    assert verdict.status == MISS and "not kicad-cli's count 3" in verdict.note


def test_c_is_not_judged_when_kicad_cli_gave_no_report() -> None:
    verdict = line_c([{**run(ENG, 1), "cli_failed": "kicad-cli wrote no report (exit 3): boom"}, run(ENG, 2)])
    assert verdict.status == NOT_YET and "gave no report" in verdict.note


def test_c_on_the_saved_board_has_nothing_to_judge_when_nothing_was_routed() -> None:
    assert line_c([refused(1), refused(2)]).status == NA


# --- a refused placement, and a board that did not open (items 3 and 4) ---

HASH = "cd" * 32


def test_e_passes_a_refusal_only_when_the_board_is_the_engineers() -> None:
    assert line_e([refused(1), refused(2)], OURS, shipped(), HASH).status == PASS
    moved = line_e([refused(1), refused(2, digest="00" * 32)], OURS, shipped(), HASH)
    assert moved.status == MISS and "changed the board" in moved.note
    assert line_e([refused(1, digest=None), refused(2, digest=None)], OURS, shipped(), HASH).status == NOT_YET
    assert line_e([refused(1), refused(2)], OURS, shipped(), None).status == NOT_YET


def test_d_and_e_are_not_judged_when_the_board_as_shipped_did_not_open() -> None:
    verdict = line_d(pair(), ENG, None)
    assert verdict.status == NOT_YET and "did not finish" in verdict.note
    assert line_e(pair(placement=OURS), OURS, None).status == NOT_YET
    # d on our placement compares with the board as placed, which needs no shipped run.
    assert line_d(pair(placement=OURS), OURS, None).status == PASS


def test_the_other_lines_are_judged_as_usual_without_a_shipped_run() -> None:
    lines = row_lines(ENG, f"demo/{ENG}", None, pair(), {f"demo/{ENG}": 2})["lines"]
    assert [lines[key]["status"] for key in "ab"] == [PASS, PASS]
    assert lines["c_engine"]["status"] == PASS and lines["f"]["status"] == PASS
    assert lines["d"]["status"] == NOT_YET


def test_a_hung_run_reads_the_limit_it_was_stopped_at() -> None:
    odd = hung(after_s=105.0)
    odd["hung"]["limit_s"] = 100.0
    verdict = line_a([odd, run(ENG, 2)], ENG)
    assert verdict.status == MISS and "stopped at 100 s" in verdict.note


# --- g needs both tables (item 14) ---


def test_g_does_not_pass_with_a_table_missing_from_the_run(tmp_path: Path) -> None:
    page = tmp_path / "limits.md"
    page.write_text(TABLE)
    verdict = check_page(TABLE, page)  # the default is two tables; the run's table.md holds one
    assert verdict.status == MISS and "1 of the 2 tables" in verdict.note
    assert check_page("no tables here", page).status == MISS
    assert check_page(TABLE, page, 1).status == PASS


def test_a_missing_baseline_file_is_none_even_when_the_default_path_is_moved(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    monkeypatch.setattr(barlines, "BASELINE_PATH", tmp_path / "nothing.json")
    assert load_baseline() is None


# --- e by the engine's own item kinds and locks (L1-T8c, B832) ---

APART_TWO = "set apart: {} with old tracks the route clears, {} with pours the refill redraws"


def kinds_run(number: int, *findings: dict[str, Any], **more: Any) -> dict[str, Any]:
    """A run of ours saved by the new bar: the findings carry their items' kinds, and the file's reading is
    not there unless `more` says so."""
    fields: dict[str, Any] = {"item_kinds_known": True, "old_tracks_known": False, **more}
    return run(OURS, number, placed_copper_findings=list(findings), **fields)


def e_by_kinds(*findings: dict[str, Any]) -> Verdict:
    return line_e([kinds_run(1, *findings), kinds_run(2, *findings)], OURS, shipped())


def test_e_sets_apart_a_finding_with_an_unlocked_old_track_by_its_kind() -> None:
    track = with_kinds(finding("clearance", "R1", "uuid:t1"), item("PAD"), item("TRACK"))
    verdict = e_by_kinds(track)
    assert verdict == Verdict(PASS, APART_TWO.format(1, 0))


def test_e_sets_apart_an_arc_track_and_a_via_too() -> None:
    arc = with_kinds(finding("clearance", "R1", "uuid:a"), item("PAD"), item("ARC_TRACK"))
    via = with_kinds(finding("hole_clearance", "R2", "uuid:v"), item("PAD"), item("VIA"))
    assert e_by_kinds(arc, via) == Verdict(PASS, APART_TWO.format(2, 0))


def test_e_counts_a_finding_with_a_locked_old_track() -> None:
    locked = with_kinds(finding("clearance", "R1", "uuid:t1"), item("PAD"), item("TRACK", locked=True))
    verdict = e_by_kinds(locked)
    assert verdict == Verdict(MISS, "1 new: clearance 1; " + APART_TWO.format(0, 0))


def test_e_counts_a_finding_with_a_locked_via_beside_an_unlocked_track() -> None:
    mixed = with_kinds(
        finding("clearance", "uuid:t1", "uuid:v1"), item("TRACK"), item("VIA", locked=True)
    )  # one locked among the items: it stays at a route, as the placement check's own rule says
    assert e_by_kinds(mixed).status == MISS


def test_e_sets_apart_a_pour_whose_fill_is_pending() -> None:
    pour = with_kinds(finding("clearance", "R1", "uuid:z"), item("PAD"), item("ZONE", pending=True))
    assert e_by_kinds(pour) == Verdict(PASS, APART_TWO.format(0, 1))


def test_e_counts_a_pour_whose_fill_is_not_pending() -> None:
    pour = with_kinds(finding("clearance", "R1", "uuid:z"), item("PAD"), item("ZONE", pending=False))
    verdict = e_by_kinds(pour)
    assert verdict.status == MISS and verdict.note.startswith("1 new: clearance 1")


def test_e_counts_a_finding_between_two_moved_parts_beside_set_apart_ones() -> None:
    between = with_kinds(finding("shorting_items", "R31", "U5"), item("PAD"), item("PAD"))
    track = with_kinds(finding("clearance", "R1", "uuid:t1"), item("PAD"), item("TRACK"))
    pour = with_kinds(finding("clearance", "R2", "uuid:z"), item("PAD"), item("ZONE", pending=True))
    verdict = e_by_kinds(between, track, pour)
    assert verdict == Verdict(MISS, "1 new: shorting_items 1; " + APART_TWO.format(1, 1))


def test_e_by_kinds_reads_a_track_the_file_has_no_id_for() -> None:
    # tigard (KiCad 5.1): 203 segments and 46 vias have no ID in the file, so the file's reading calls the
    # finding "none"; the engine's kinds still see the old track, and that is no disagreement.
    track = {
        **with_kinds(finding("clearance", "R1", "uuid:new"), item("PAD"), item("TRACK")),
        "old_track": "none",
    }
    runs = [kinds_run(n, track, old_tracks_known=True) for n in (1, 2)]
    assert line_e(runs, OURS, shipped()) == Verdict(PASS, APART_TWO.format(1, 0))


def test_e_says_so_when_the_file_and_the_engine_disagree_on_a_track() -> None:
    both = {
        **with_kinds(finding("clearance", "R1", "uuid:t1"), item("PAD"), item("TRACK")),
        "old_track": "locked",
    }
    runs = [kinds_run(n, both, old_tracks_known=True) for n in (1, 2)]
    verdict = line_e(runs, OURS, shipped())
    # The file says the track is locked and the engine's kinds say it is not: the file is the one outside
    # check on the engine under test, so the finding counts and the cell says the two differ.
    assert verdict.status == MISS
    assert verdict.note == (
        "1 new: clearance 1; "
        + APART_TWO.format(0, 0)
        + "; the board file and the engine's item kinds disagree on 1 finding(s)"
    )


def test_e_only_says_so_when_the_file_calls_a_track_unlocked_and_the_engine_locked() -> None:
    both = {
        **with_kinds(finding("clearance", "R1", "uuid:t1"), item("PAD"), item("TRACK", locked=True)),
        "old_track": "unlocked",
    }  # the safe direction: the engine counts it, the file would have set it apart
    runs = [kinds_run(n, both, old_tracks_known=True) for n in (1, 2)]
    verdict = line_e(runs, OURS, shipped())
    assert verdict.status == MISS and verdict.note.endswith("disagree on 1 finding(s)")


def test_e_of_an_old_run_with_only_the_files_reading_judges_as_before() -> None:
    # A run saved before the kinds: the file's marks decide, only old tracks are set apart, and the cell has
    # no pour count (so the saved run t8b2 reads as it did).
    placed = [
        _near("clearance", "R1", "uuid:t1", old_track="unlocked"),
        _near("clearance", "R2", "uuid:z", old_track="none"),
    ]
    verdict = line_e(pair(placement=OURS, placed_copper_findings=placed), OURS, shipped())
    assert verdict == Verdict(MISS, "1 new: clearance 1; set apart: 1 with old tracks the route clears")


def test_e_is_not_judged_for_a_run_with_neither_the_kinds_nor_the_file_reading() -> None:
    placed = [with_kinds(finding("clearance", "R1", "uuid:t1"), item("PAD"), item("TRACK"))]
    neither = [run(OURS, n, placed_copper_findings=placed, old_tracks_known=False) for n in (1, 2)]
    verdict = line_e(neither, OURS, shipped())
    assert verdict.status == NOT_YET and "no record of old tracks" in verdict.note


# --- the refusal columns (L1-T8c, B829) ---

COPPER_MESSAGE = (
    "not legal: copper. all 2 legal tries put copper too close by KiCad's own checks (clearance, shorts, "
    "hole clearance); the best by cost has 25 new findings: R45 with RV13 (clearance), C37 with RV13 "
    "(clearance)"
)
RULES_MESSAGE = (
    "no seed of 8 placed every part legally; the best leaves 6 breaking a rule (overlap, off the board, "
    "out of its area, in a keepout or off its edge); before this job, 70 of the 80 parts it moves already "
    "broke one"
)


def refusals(runs: list[dict[str, Any]], placement: str = OURS) -> tuple[Verdict, Verdict]:
    return refused_for_copper(runs, placement), refused_packed_tighter(runs, placement)


def test_a_copper_refusal_reads_yes_for_copper_and_no_for_packed_tighter() -> None:
    runs = [refused(1, COPPER_MESSAGE), refused(2, COPPER_MESSAGE)]
    copper, tighter = refusals(runs)
    assert copper == Verdict(YES, "all 2 legal tries put copper too close; the best has 25 new findings")
    assert tighter == Verdict(NO, "refused for copper")


def test_a_rules_refusal_reads_yes_for_packed_tighter_with_the_engines_counts() -> None:
    runs = [refused(1, RULES_MESSAGE), refused(2, RULES_MESSAGE)]
    copper, tighter = refusals(runs)
    assert copper == Verdict(NO, "refused for another reason")
    assert tighter == Verdict(
        YES, "70 of the 80 parts it moves already broke a rule as given; the best try leaves 6 breaking one"
    )


def test_a_rules_refusal_on_a_board_that_kept_the_rules_is_not_packed_tighter() -> None:
    message = RULES_MESSAGE.replace("70 of the 80", "0 of the 80")
    _, tighter = refusals([refused(1, message), refused(2, message)])
    assert tighter.status == NO and "kept the rules" in tighter.note


def test_a_placed_row_reads_no_in_both_columns_and_says_what_the_copper_check_did() -> None:
    later = {"copper_check": {"outcome": "OUTCOME_CLEAN_LATER", "winner_findings": 3}}
    first = {"copper_check": {"outcome": "OUTCOME_CLEAN_FIRST", "winner_findings": 0}}
    runs = [run(OURS, n, placement_facts={**run(OURS)["placement_facts"], **later}) for n in (1, 2)]
    copper, tighter = refusals(runs)
    assert copper == Verdict(
        NO, "a later legal try had none, after passing over one with 3 copper finding(s)"
    )
    assert tighter == Verdict(NO)
    runs = [run(OURS, n, placement_facts={**run(OURS)["placement_facts"], **first}) for n in (1, 2)]
    assert refusals(runs)[0] == Verdict(NO, "the first legal try had no copper finding")


def test_the_engineers_row_and_unreadable_rows_are_not_a_refusal() -> None:
    assert refusals(pair(), ENG) == (Verdict(NA, "the engineer's placement is not moved"),) * 2
    mixed = [refused(1, COPPER_MESSAGE), run(OURS, 2)]
    assert refusals(mixed)[0].status == NOT_YET
    odd = [refused(1, "something else broke"), refused(2, "something else broke")]
    copper, tighter = refusals(odd)
    # A copper refusal the bar can not read must not read "no" under "Refused for copper".
    assert copper.status == NOT_YET and "words are not read" in copper.note and tighter.status == NOT_YET
    assert refusals([hung(OURS, 1), hung(OURS, 2)])[0].status == NOT_YET


def test_the_refusal_cells_hold_the_words_of_a_run_that_says_what_it_is() -> None:
    lines = row_lines(
        OURS, f"demo/{OURS}", shipped(), [refused(1, RULES_MESSAGE), refused(2, RULES_MESSAGE)], {}
    )
    cells = {title: barlines.verdict_cell(verdict) for title, verdict in lines["refusals"].items()}
    assert cells["Refused for copper"] == "no: refused for another reason"
    assert cells["Refused: packed tighter"].startswith("yes: 70 of the 80 parts")
    assert "not built" not in json.dumps(lines)


# --- the physics on the board as shipped (L1-T8c, B834) ---


def test_the_engineers_physics_cell_shows_the_board_as_shipped() -> None:
    cell = row_lines(ENG, f"demo/{ENG}", shipped(), pair(), {})["physics"]
    assert cell == {
        "status": PASS,
        "note": "same bytes twice; listed: return path 2, power loops 1, too thin 0; "
        "as shipped: return path 2, power loops 1, too thin 0",
    }
    ours = row_lines(OURS, f"demo/{OURS}", shipped(), pair(placement=OURS), {})["physics"]
    assert "as shipped" not in ours["note"]  # ours is a placement of its own: only the engineer's row has it


def test_the_physics_on_the_board_as_shipped_misses_on_an_error_or_a_bad_report() -> None:
    errored = row_lines(ENG, f"demo/{ENG}", shipped(physics={"error": "INTERNAL: x"}), pair(), {})["physics"]
    assert errored["status"] == MISS and "failed on the board as shipped" in errored["note"]
    short = physics(reports=physics()["reports"][:2])
    missing = row_lines(ENG, f"demo/{ENG}", shipped(physics=short), pair(), {})["physics"]
    assert missing == {"status": MISS, "note": "on the board as shipped: no report for too thin"}


def test_the_physics_says_when_the_board_as_shipped_was_not_analysed() -> None:
    older = {k: v for k, v in shipped().items() if k != "physics"}
    note = row_lines(ENG, f"demo/{ENG}", older, pair(), {})["physics"]["note"]
    assert note.endswith(
        "as shipped: not analysed, saved in the run's file (made by an older version of this test)"
    )
    unopened = row_lines(ENG, f"demo/{ENG}", None, pair(), {})["physics"]["note"]
    assert unopened.endswith("as shipped: not analysed (the as-shipped run did not finish)")


def test_e_by_kinds_never_sets_apart_a_finding_by_any_other_kind() -> None:
    # Adding a kind to the sets of old tracks or pours must fail here: these never set a finding apart,
    # not even with a fill flag or an unlocked item.
    for kind in ("PAD", "RULE_AREA", "UNSPECIFIED", "OTHER", "FOOTPRINT", "REFERENCE_TEXT", "BOARD_TEXT"):
        found = with_kinds(finding("clearance", "R1", "uuid:x"), item(kind, pending=True), item(kind))
        verdict = e_by_kinds(found)
        assert verdict.status == MISS and verdict.note.startswith("1 new: clearance 1"), kind
    from d1demo import findingkeys

    assert {"KIND_TRACK", "KIND_ARC_TRACK", "KIND_VIA"} == findingkeys._TRACK_KINDS
    assert {"KIND_ZONE", "KIND_TEARDROP"} == findingkeys._POUR_KINDS


def test_e_where_only_some_findings_carry_kinds_falls_back_to_the_file_never_a_guess() -> None:
    with_items = with_kinds(finding("clearance", "R1", "uuid:t1"), item("PAD"), item("TRACK"))
    without = {**finding("clearance", "R2", "uuid:t2"), "old_track": "none"}
    # The flag says known, but one finding has no kinds: no set-apart by the kinds; the file reads it.
    runs = [kinds_run(n, with_items, without, old_tracks_known=True) for n in (1, 2)]
    verdict = line_e(runs, OURS, shipped())
    assert verdict.status == MISS and "set apart" not in verdict.note.replace("set apart: 0", "")
    # With no file reading either: not judged.
    runs = [kinds_run(n, with_items, without) for n in (1, 2)]
    assert line_e(runs, OURS, shipped()).status == NOT_YET


# --- exit check 15b on a launch board, from the refusal a run saved (B859) ---

ANSWER = "\n".join(
    [
        "PLACEMENT_NOT_LEGAL: not placed",
        "nothing changed: no seed of 8 placed every part legally. This board is packed tighter than our rule "
        "allows (no two parts' courtyards may meet): 2 of the 80 parts it moves already broke a rule before "
        "this job (2 too close to another part; a part can break more than one), so a longer search or other "
        "seeds are not likely to help.",
        "still breaking a rule in the best of 8 seeds:",
        "- C14: overlaps J2 (before this job too)",
        "- U1: overlaps J1, C3 (before this job too); off the board (new)",
        "next: keep the board as placed and tell the user it was not placed",
        "search 2.2 s of the 60 s limit",
    ]
)


def rule_break(
    part: str, rule: str, others: list[str], as_given: bool, fixed: bool = False
) -> dict[str, Any]:
    return {"part": part, "rule": rule, "others": others, "others_total": len(others), "as_given": as_given,
            "fixed": fixed}  # fmt: skip


BREAKS = [
    rule_break("C14", "RULE_OVERLAP", ["J2"], True),
    rule_break("U1", "RULE_OVERLAP", ["J1", "C3"], True),
    rule_break("U1", "RULE_OFF_BOARD", [], False),
    rule_break("J2", "RULE_OVERLAP", ["C14"], True, fixed=True),
]


def saved_refusal(breaks: list[dict[str, Any]] = BREAKS, answer: str = ANSWER) -> list[dict[str, Any]]:
    runs = [refused(n, RULES_MESSAGE) for n in (1, 2)]
    for one in runs:
        one["placement_refused"] = {**one["placement_refused"], "rule_breaks": breaks, "answer": answer}
    return runs


def test_15b_passes_when_each_part_has_its_rule_the_other_part_and_before_or_new() -> None:
    verdict = barlines.refusal_names_parts(saved_refusal(), OURS)
    assert verdict == Verdict(
        PASS,
        "2 parts named, 2 on a line of their own, each with its rule and the other part; of their 3 rules 2 "
        "broken before the job too, 1 new; no hint of more seeds or time",
    )
    assert barlines.refusal_part_lines(saved_refusal(), 1) == ["- C14: overlaps J2 (before this job too)"]


def test_15b_misses_a_part_without_its_other_part_or_its_before() -> None:
    no_other = ANSWER.replace("- C14: overlaps J2 (before", "- C14: overlaps something (before")
    verdict = barlines.refusal_names_parts(saved_refusal(answer=no_other), OURS)
    assert verdict.status == MISS and "C14 without its other part J2" in verdict.note
    no_before = ANSWER.replace("off the board (new)", "off the board")
    verdict = barlines.refusal_names_parts(saved_refusal(answer=no_before), OURS)
    assert verdict.status == MISS and "U1: 'off the board' should end '(new)'" in verdict.note
    swapped = ANSWER.replace(
        "overlaps J1, C3 (before this job too); off the board (new)",
        "overlaps J1, C3 (new); off the board (before this job too)",
    )
    verdict = barlines.refusal_names_parts(saved_refusal(answer=swapped), OURS)
    assert (
        verdict.status == MISS
        and "U1: 'overlaps J1, C3 (new)' should end '(before this job too)'" in verdict.note
    )
    # A reference inside a longer one is not that part: "J2" is not in "J23".
    inside = ANSWER.replace("- C14: overlaps J2 (before", "- C14: overlaps J23 (before")
    verdict = barlines.refusal_names_parts(saved_refusal(answer=inside), OURS)
    assert verdict.status == MISS and "C14 without its other part J2" in verdict.note
    alone = [rule_break("C14", "RULE_OVERLAP", [], True)]
    verdict = barlines.refusal_names_parts(saved_refusal(breaks=alone), OURS)
    assert verdict.status == MISS and "1 overlap or gap with no other part: C14" in verdict.note
    verdict = barlines.refusal_names_parts(saved_refusal(breaks=[BREAKS[3]]), OURS)
    assert verdict.status == MISS and "the engine named no part" in verdict.note


def test_15b_misses_an_answer_with_no_part_on_a_line_of_its_own() -> None:
    no_lines = "\n".join(line for line in ANSWER.split("\n") if not line.startswith("- "))
    for answer in (no_lines, ""):
        verdict = barlines.refusal_names_parts(saved_refusal(answer=answer), OURS)
        assert verdict.status == MISS and "the answer names no part on a line of its own" in verdict.note


def test_15b_says_one_part_in_the_singular() -> None:
    answer = "\n".join(line for line in ANSWER.split("\n") if not line.startswith("- U1"))
    verdict = barlines.refusal_names_parts(saved_refusal(breaks=BREAKS[:1], answer=answer), OURS)
    assert verdict.status == PASS and verdict.note.startswith("1 part named, 1 on a line of their own")


def test_15b_misses_an_answer_that_offers_more_seeds_or_time() -> None:
    for hint in ("next: more seeds (place_parts with seeds 16)", "ask again with a larger time_limit_s"):
        verdict = barlines.refusal_names_parts(saved_refusal(answer=f"{ANSWER}\n{hint}"), OURS)
        assert verdict.status == MISS and "offers more seeds or time" in verdict.note


def test_15b_is_not_judged_on_an_old_run_and_n_a_where_it_does_not_apply() -> None:
    old = [refused(n, RULES_MESSAGE) for n in (1, 2)]
    verdict = barlines.refusal_names_parts(old, OURS)
    assert verdict.status == NOT_YET and "without its parts" in verdict.note
    copper = [refused(n, COPPER_MESSAGE) for n in (1, 2)]
    assert barlines.refusal_names_parts(copper, OURS) == Verdict(NA, "not refused by the placement rules")
    assert barlines.refusal_names_parts(pair(), ENG).status == NA
    assert barlines.refusal_names_parts([run(OURS, 1), run(OURS, 2)], OURS).status == NA
