"""The tuning round's script (M7b-T14): the grid read from the plan, the engine's switches, the frame's pick
and its table. No engine."""

from __future__ import annotations

import re
from pathlib import Path
from typing import Any

import pytest

from d1demo.boards import BAR_BOARDS
from d1demo.countsheet import Placement, RefusedError, SavedRows, parse_placements, plan
from d1demo.loomtune import (
    PLAN_FILE,
    START,
    TUNING_BOARDS,
    TUNING_SEEDS,
    Children,
    Reference,
    Setting,
    Verdict,
    choose_settings,
    decide,
    lines_passed,
    out_reason,
    parse_grid,
    pick,
    problems,
    read_plan,
    reference_for,
    references_for,
    table_md,
)
from perfboard_mcp.engine import repo_root

PLACEMENTS = [("multichannel", "seed 1"), ("multichannel", "seed 2"), ("one-air-max", "seed 1")]
PLANNED = [(board, Placement(int(name.split()[1]))) for board, name in PLACEMENTS]
REFERENCES = {
    ("multichannel", "seed 1"): Reference(0, 72),
    ("multichannel", "seed 2"): Reference(0, 66),
    ("one-air-max", "seed 1"): Reference(2, 247),
}


def runs_of(cells: list[tuple[int, int]], **more: Any) -> list[dict[str, Any]]:
    """Three runs, one per placement above, with (left, vias) each."""
    return [
        {
            "board": board,
            "placement": placement,
            "left": left,
            "vias": vias,
            "loom_fallback": False,
            "may_have_hit_time_limit": False,
            "placement_hpwl_nm": 1,
            **more,
        }
        for (board, placement), (left, vias) in zip(PLACEMENTS, cells, strict=True)
    ]


def grid_text(rows: list[str]) -> str:
    return (
        "text\n### The tuning grid for T14 (x)\n\n| # | a | b | c | d | e |\n|---|---|---|---|---|---|\n"
        + "\n".join(rows)
        + "\n\n### Next\n| 99 | 1 | 1 | 1 | 1 | 1 |\n"
    )


# --- the grid ---

# The plans stay private: the public tree has no docs/plan/, so its readers skip there (B940). Keyed on the
# folder, not the file: a plan file renamed here must still fail.
needs_plan = pytest.mark.skipif(
    not (repo_root() / "docs" / "plan").is_dir(), reason="docs/plan/ is not in this tree"
)


def test_without_the_plan_it_stops_with_a_plain_refusal(tmp_path: Path) -> None:
    """B952: the public tree has no plans, so there the program says what it needs instead of a traceback."""
    with pytest.raises(RefusedError, match="the tuning grid is read from the project's own plan"):
        read_plan(tmp_path / "M7b-loom-stage1.md")
    (tmp_path / "plan.md").write_text("the grid")
    assert read_plan(tmp_path / "plan.md") == "the grid"


@needs_plan
def test_the_plans_grid_has_sixteen_settings_and_starts_at_the_starting_values() -> None:
    grid = parse_grid(PLAN_FILE.read_text())
    assert [s.number for s in grid] == list(range(1, 17))
    assert grid[0].prices == START
    assert len({s.prices for s in grid}) == len(grid)  # no two settings alike


@needs_plan
def test_the_picked_setting_is_the_codes_own_default() -> None:
    """M7b-T14's pick is setting 11 of the plan's grid, and the code's defaults are its prices (START, the
    round's starting values, were the code's own before the pick)."""
    header = (repo_root() / "src/perfboard/kernel/SessionTypes.hpp").read_text()

    def number(name: str) -> int:
        found = re.search(rf"\b{name}\s*=\s*([0-9']+);", header)
        assert found, name
        return int(found.group(1).replace("'", ""))

    nm = 1_000_000
    picked = parse_grid(PLAN_FILE.read_text())[10]
    assert picked.number == 11
    assert (
        number("planVia"),
        number("searchViaNm") // nm,
        number("passNm") // nm,
        number("takeOutNm") // nm,
        number("memoryNm") // nm,
    ) == picked.prices


def test_a_grid_that_is_not_in_order_or_does_not_start_at_the_starting_values_is_refused() -> None:
    with pytest.raises(RefusedError, match="in order"):
        parse_grid(grid_text(["| 1 | 900 | 8 | 5 | 5 | 5 |", "| 3 | 900 | 12 | 5 | 5 | 5 |"]))
    with pytest.raises(RefusedError, match="not the starting values"):
        parse_grid(grid_text(["| 1 | 900 | 8 | 5 | 5 | 6 |"]))
    with pytest.raises(RefusedError, match="five whole prices"):
        parse_grid(grid_text(["| 1 | 900 | 8 | 5 | 5 |"]))
    with pytest.raises(RefusedError, match="no section"):
        parse_grid("nothing here")


def test_only_the_rows_of_the_grid_section_are_read() -> None:
    grid = parse_grid(grid_text(["| 1 | 900 | 8 | 5 | 5 | 5 |", "| 2 | 900 | 12 | 5 | 5 | 5 |"]))
    assert [s.number for s in grid] == [1, 2]  # the "| 99 |" row after the next heading is left out


def test_flags_are_the_engines_two_switches() -> None:
    setting = Setting(4, (1350, 12, 5, 0, 10))
    assert setting.flags() == ["--loom-via-prices", "1350,12", "--loom-pass-prices", "5,0,10"]
    assert Setting(1, START).changed() == 0


def test_changed_counts_the_prices_that_differ_from_the_start() -> None:
    assert Setting(4, (1350, 12, 5, 0, 10)).changed() == 4
    assert Setting(2, (900, 12, 5, 5, 5)).changed() == 1


def test_settings_can_be_chosen_by_number_but_only_from_the_grid() -> None:
    grid = [Setting(1, START), Setting(2, (900, 12, 5, 5, 5)), Setting(3, (900, 16, 5, 5, 5))]
    assert choose_settings(grid, None) == grid
    assert [s.number for s in choose_settings(grid, "3,1")] == [3, 1]
    for bad in ("4", "1,1", "a", ""):
        with pytest.raises(RefusedError):
            choose_settings(grid, bad)


# --- the pick ---


def test_lines_passed_counts_check_one_and_check_two_per_placement() -> None:
    runs = runs_of([(0, 50), (0, 70), (0, 300)])
    # mc seed 1: left 0 ok, vias 50 <= 72 ok; mc seed 2: left ok, 70 > 66 no;
    # oam seed 1: left 0 ok, 300 > 247 no
    assert lines_passed(runs, REFERENCES) == (4, 6)


def test_check_one_wants_zero_left_even_if_freerouting_leaves_some() -> None:
    references = {**REFERENCES, ("multichannel", "seed 1"): Reference(3, 72)}
    runs = runs_of([(1, 50), (0, 50), (0, 200)])
    assert lines_passed(runs, references) == (5, 6)  # mc seed 1: 1 left fails check 1 although 1 <= 3
    # One-Air-Max: Freerouting leaves 2, and 2 left is still a miss (a count can't show an island)
    assert lines_passed(runs_of([(0, 50), (0, 50), (2, 200)]), REFERENCES) == (5, 6)


def test_a_connection_left_on_a_multichannel_seed_puts_a_setting_out() -> None:
    assert out_reason(runs_of([(1, 10), (0, 10), (0, 10)])) == "1 left on multichannel seed 1"
    assert out_reason(runs_of([(0, 10), (0, 10), (5, 10)])) is None  # One-Air-Max's left do not put it out
    failed = runs_of([(0, 10), (0, 10), (0, 10)])
    failed[2] = {**failed[2], "failed": "no route line"}
    assert out_reason(failed) is not None


def run_table(by_setting: dict[int, list[tuple[int, int]]]) -> dict[int, list[dict[str, Any]]]:
    return {number: runs_of(cells) for number, cells in by_setting.items()}


def test_pick_prefers_more_lines_passed_before_fewer_left_or_vias() -> None:
    settings = [Setting(1, START), Setting(2, (900, 12, 5, 5, 5)), Setting(3, (900, 16, 5, 5, 5))]
    runs = run_table(
        {
            1: [(0, 50), (0, 70), (0, 300)],  # 4 lines, 0 left, 420 vias
            2: [(0, 50), (0, 60), (0, 300)],  # 5 lines
            3: [(0, 90), (0, 90), (0, 100)],  # 4 lines (two mc over) but the fewest oam vias
        }
    )
    picked = pick(settings, runs, REFERENCES)
    assert picked is not None and picked.number == 2


def test_pick_then_fewest_left_then_fewest_vias() -> None:
    settings = [Setting(1, START), Setting(2, (900, 12, 5, 5, 5)), Setting(3, (900, 16, 5, 5, 5))]
    same_lines = {
        1: [(0, 50), (0, 60), (1, 300)],  # 5 lines, 1 left
        2: [(0, 50), (0, 60), (0, 300)],  # 5 lines, 0 left, 410 vias
        3: [(0, 40), (0, 60), (0, 300)],  # 5 lines, 0 left, 400 vias
    }
    picked = pick(settings, run_table(same_lines), REFERENCES)
    assert picked is not None and picked.number == 3
    # Left is compared before vias.
    only_left = {
        1: [(0, 40), (0, 60), (1, 300)],
        2: [(0, 50), (0, 60), (0, 300)],
        3: [(0, 60), (0, 60), (1, 300)],
    }
    picked = pick(settings, run_table(only_left), REFERENCES)
    assert picked is not None and picked.number == 2


def test_pick_breaks_a_tie_by_prices_changed_then_by_number() -> None:
    near, far = Setting(2, (900, 12, 5, 5, 5)), Setting(3, (1350, 12, 5, 5, 5))
    same = [(0, 50), (0, 60), (0, 300)]
    picked = pick([far, near], run_table({2: same, 3: same}), REFERENCES)
    assert picked is not None and picked.number == 2  # one price changed against two
    a, b = Setting(5, (900, 12, 5, 5, 5)), Setting(7, (900, 16, 5, 5, 5))
    picked = pick([b, a], run_table({5: same, 7: same}), REFERENCES)
    assert picked is not None and picked.number == 5  # as near, the lower number


def test_a_setting_that_is_out_is_never_picked_and_all_out_gives_no_pick() -> None:
    settings = [Setting(1, START), Setting(2, (900, 12, 5, 5, 5))]
    runs = run_table({1: [(1, 10), (0, 10), (0, 10)], 2: [(0, 50), (0, 60), (0, 300)]})
    picked = pick(settings, runs, REFERENCES)
    assert picked is not None and picked.number == 2
    runs = run_table({1: [(1, 10), (0, 10), (0, 10)], 2: [(0, 10), (2, 10), (0, 10)]})
    assert pick(settings, runs, REFERENCES) is None


# --- the table ---


def verdict_of(picked: Setting | None, reason: str | None = None) -> Verdict:
    return Verdict(REFERENCES, [], picked, reason)


def table_for(verdict: Verdict) -> str:
    settings = [Setting(1, START), Setting(2, (900, 12, 5, 5, 5))]
    runs = run_table({1: [(0, 50), (0, 70), (0, 300)], 2: [(1, 50), (0, 60), (0, 300)]})
    made = {"started_utc": "now", "engine_commit": "abc", "engine": "e", "engine_sha256": "0" * 64}
    return table_md("t", made, PLANNED, settings, runs, verdict)


def test_table_marks_the_pick_and_the_setting_that_is_out() -> None:
    text = table_for(verdict_of(Setting(1, START)))
    assert "**Pick: setting 1**" in text
    assert "1 left on multichannel seed 1" in text  # setting 2's row says why it is out
    assert "| **1** |" in text  # the picked row is bold
    assert "4 of 6" in text


def test_table_says_why_there_is_no_pick() -> None:
    assert "**No pick:** a run is missing." in table_for(verdict_of(None, "a run is missing"))


# --- the verdict ---


def stub_references(monkeypatch: pytest.MonkeyPatch, ok: bool = True) -> None:
    def fake(board: str, placement: Placement, run: dict[str, Any]) -> tuple[Reference | None, str | None]:
        found = REFERENCES.get((board, placement.name))
        return (found, None) if ok and found else (None, "no saved Freerouting row")

    monkeypatch.setattr("d1demo.loomtune.reference_for", fake)


GOOD = {
    1: [(0, 50), (0, 60), (0, 300)],
    2: [(0, 50), (0, 50), (0, 300)],
}
SETTINGS = [Setting(1, START), Setting(2, (900, 12, 5, 5, 5))]


def test_a_whole_round_makes_a_pick(monkeypatch: pytest.MonkeyPatch) -> None:
    stub_references(monkeypatch)
    verdict = decide(PLANNED, SETTINGS, run_table(GOOD), True)
    assert verdict.picked is not None and verdict.picked.number == 2 and verdict.no_pick_reason is None


def test_a_part_of_the_grid_or_a_missing_run_makes_no_pick(monkeypatch: pytest.MonkeyPatch) -> None:
    stub_references(monkeypatch)
    assert (
        decide(PLANNED, SETTINGS, run_table(GOOD), False).no_pick_reason == "only a part of the grid was run"
    )
    short = run_table(GOOD)
    short[2] = short[2][:2]
    assert decide(PLANNED, SETTINGS, short, True).no_pick_reason == "a run is missing"


def test_a_row_of_freerouting_that_cannot_stand_gives_its_own_reason(monkeypatch: pytest.MonkeyPatch) -> None:
    stub_references(monkeypatch, ok=False)
    verdict = decide(PLANNED, SETTINGS, run_table(GOOD), True)
    assert verdict.picked is None and "Freerouting's rows could not all stand" in str(verdict.no_pick_reason)
    assert len(verdict.reference_problems) == 3


def test_a_void_round_and_a_round_with_every_setting_out_make_no_pick(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    stub_references(monkeypatch)
    void = run_table(GOOD)
    void[1][0] = {**void[1][0], "may_have_hit_time_limit": True}
    assert "the round is void" in str(decide(PLANNED, SETTINGS, void, True).no_pick_reason)
    out = run_table({1: [(1, 10), (0, 10), (0, 10)], 2: [(0, 10), (3, 10), (0, 10)]})
    assert decide(PLANNED, SETTINGS, out, True).no_pick_reason == "every setting is out"


def test_a_failed_run_in_one_setting_does_not_stop_the_rest_from_matching_freerouting(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    seen: list[dict[str, Any]] = []

    def fake(board: str, placement: Placement, run: dict[str, Any]) -> tuple[Reference | None, str | None]:
        seen.append(run)
        return REFERENCES[(board, placement.name)], None

    monkeypatch.setattr("d1demo.loomtune.reference_for", fake)
    runs = run_table(GOOD)
    runs[1][0] = {"board": "multichannel", "placement": "seed 1", "failed": "boom"}
    references, reasons = references_for(PLANNED, runs)
    assert len(references) == 3 and reasons == []
    assert all("failed" not in run for run in seen)  # the matching used the other setting's run


# --- the row of Freerouting ---


def test_reference_for_says_why_a_row_cannot_stand(monkeypatch: pytest.MonkeyPatch) -> None:
    run = {"placement_hpwl_nm": 1_000_000}
    row = {"session_sha256": "x", "tracks_sha256": "", "unrouted": 2, "vias": 247, "job_fields": {}}
    row["placement"] = {"hpwl_after_mm": 1.0}

    def rows(saved: dict[str, Any] | None) -> None:
        found = SavedRows({"seed 1": saved} if saved else {})
        monkeypatch.setattr("d1demo.loomtune.freerouting_rows", lambda board: found)

    rows(row)
    assert reference_for("one-air-max", Placement(1), run) == (Reference(2, 247), None)
    rows(None)
    assert reference_for("one-air-max", Placement(1), run) == (None, "no saved Freerouting row")
    rows({**row, "session_sha256": "", "tracks_sha256": "abc"})
    assert "not a Freerouting row" in str(reference_for("one-air-max", Placement(1), run)[1])
    rows({**row, "placement": {"hpwl_after_mm": 9.0}})
    assert "another one" in str(reference_for("one-air-max", Placement(1), run)[1])
    rows(row)
    assert "no placement HPWL" in str(reference_for("one-air-max", Placement(1), {})[1])
    rows({**row, "vias": None})
    assert reference_for("one-air-max", Placement(1), run) == (None, "the saved row has no counts")


def test_only_the_six_tuning_placements_can_be_planned() -> None:
    planned = plan(BAR_BOARDS, list(TUNING_BOARDS), parse_placements(TUNING_SEEDS))
    assert [(board, p.name) for board, p in planned] == [
        ("multichannel", "seed 1"),
        ("multichannel", "seed 2"),
        ("multichannel", "seed 3"),
        ("one-air-max", "seed 1"),
        ("one-air-max", "seed 2"),
        ("one-air-max", "seed 3"),
    ]


def test_problems_name_a_fallback_a_clock_limit_and_a_failed_run() -> None:
    runs = {
        1: runs_of([(0, 1), (0, 1), (0, 1)], loom_fallback=True),
        2: runs_of([(0, 1), (0, 1), (0, 1)], may_have_hit_time_limit=True),
    }
    runs[2][0] = {**runs[2][0], "failed": "boom"}
    found = " ".join(problems(runs, ["a saved row can't stand"]))
    assert "the fallback was on" in found and "a clock limit may have fired" in found
    assert "boom" in found and "a saved row can't stand" in found


def test_a_stop_ends_the_running_engines_and_starts_no_other(tmp_path: Path) -> None:
    children = Children()
    with (tmp_path / "out").open("w") as out:
        process = children.start(["sleep", "30"], out, out)
        assert process is not None
        children.stop()
        assert process.poll() is not None
        assert children.start(["true"], out, out) is None
