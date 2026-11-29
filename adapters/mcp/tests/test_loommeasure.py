"""The measured run's runner and tables (M7b-T15): the placements and blocks it plans, the quiet check, and
the tables made from made-up runs. No engine and no machine: the clock, the load and the busy programs are
fakes."""

from __future__ import annotations

import inspect
from pathlib import Path
from typing import Any

import pytest

from d1demo import loommeasure
from d1demo.boards import BAR_BOARDS
from d1demo.countsheet import Placement, RefusedError, SavedRows, one_run
from d1demo.loommeasure import (
    BOARD_SEEDS,
    PLAN_FREEROUTING_S,
    Data,
    bar_items,
    busy_items,
    is_held_out_row,
    measured_plan,
    quiet_items,
    tables_md,
    wait_for_quiet,
)
from perfboard_mcp.engine import repo_root

CONTROL = Placement()


def made_run(
    board: str, placement: Placement, block: str, repeat: int = 1, track_list: str = "aaaaaaaa11", **more: Any
) -> dict[str, Any]:
    """One finished run as the runner writes it."""
    base: dict[str, Any] = {
        "board": board,
        "placement": placement.name,
        "repeat": repeat,
        "block": block,
        "unrouted": 0,
        "vias": 42,
        "stacked_vias": 0,
        "track_mm": 2400.0,
        "drc": {"by_type": {}, "errors_by_type": {}},
        "step_ms": 5000.0 + repeat * 100,
        "tracks_sha256": track_list,
        "may_have_hit_time_limit": False,
        "rip_up_cut_short": False,
        "loom": {"planned": 200, "failed": 0, "drawn_first_pass": 200, "cross_check": None},
    }
    base["loom"] = {k: v for k, v in base["loom"].items() if v is not None}
    return {**base, **more}


# --- the plan ---


def test_the_plan_is_the_twelve_placements() -> None:
    plan = measured_plan()
    assert len(plan) == 12
    assert [key for key, _ in BOARD_SEEDS] == ["multichannel", "one-air-max", "kit-dev-coldfire"]
    for key in ("multichannel", "one-air-max", "kit-dev-coldfire"):
        assert [p.name for k, p in plan if k == key] == ["control", "seed 1", "seed 2", "seed 3"]


def test_a_board_with_no_seeds_gives_only_its_engineers_placement(monkeypatch: pytest.MonkeyPatch) -> None:
    """The plan's form allows a board with no legal seeds (an empty tuple): its engineer's placement only.
    No board of today's plan has one since B947, so made-up data pins the path."""
    monkeypatch.setattr(loommeasure, "BOARD_SEEDS", (("a", (1,)), ("b", ())))
    assert [(key, p.name) for key, p in measured_plan()] == [
        ("a", "control"),
        ("a", "seed 1"),
        ("b", "control"),
    ]


def test_the_held_out_rows_are_kit_dev_coldfires_three_seeds() -> None:
    held = [(key, p.name) for key, p in measured_plan() if is_held_out_row(key, p)]
    assert held == [("kit-dev-coldfire", f"seed {n}") for n in (1, 2, 3)]
    # The engineers' placements are visible on every board.
    assert not any(is_held_out_row(key, CONTROL) for key in BAR_BOARDS)


def test_step_2_is_multichannel_five_quiet_runs_a_placement_round_by_round() -> None:
    items = quiet_items()
    assert len(items) == 20
    assert {key for key, _, _ in items} == {"multichannel"}
    assert [repeat for _, _, repeat in items] == [r for r in range(1, 6) for _ in range(4)]


def test_step_3_is_every_placement_once() -> None:
    assert [(k, p.name) for k, p, _ in bar_items()] == [(k, p.name) for k, p in measured_plan()]
    assert {repeat for _, _, repeat in bar_items()} == {1}


def test_step_4_is_ten_runs_per_multichannel_placement_and_two_per_other_one() -> None:
    items = busy_items()
    counts: dict[tuple[str, str], int] = {}
    for key, placement, _ in items:
        counts[(key, placement.name)] = counts.get((key, placement.name), 0) + 1
    assert len(counts) == 12
    for (key, _), n in counts.items():
        assert n == (10 if key == "multichannel" else 2)
    assert len(items) == 4 * 10 + 8 * 2
    # The slow board goes last.
    assert items[-1][0] == "kit-dev-coldfire"


# The plans stay private: the public tree has no docs/plan/, so its readers skip there (B940). Keyed on the
# folder, not the file: a plan file renamed here must still fail.
needs_plan = pytest.mark.skipif(
    not (repo_root() / "docs" / "plan").is_dir(), reason="docs/plan/ is not in this tree"
)
# The plan whose numbers the runner copies; the runner itself never reads it (B952).
PLAN_FILE = repo_root() / "docs" / "plan" / "milestones" / "M7b-loom-stage1.md"


@needs_plan
def test_the_plans_freerouting_times_are_in_the_plan_file() -> None:
    text = PLAN_FILE.read_text().replace("\N{EN DASH}", "-")
    for number in PLAN_FREEROUTING_S.values():
        assert number in text


def test_a_timed_run_can_leave_the_cross_check_out_and_the_count_sheet_still_has_it_on() -> None:
    assert inspect.signature(one_run).parameters["cross_check"].default is True


def test_the_run_folder_must_sit_directly_under_build_loom_measure() -> None:
    assert loommeasure._folder(str(loommeasure.OUT_DIR / "x")).name == "x"
    with pytest.raises(RefusedError):
        loommeasure._folder("/tmp/x")
    with pytest.raises(RefusedError):
        loommeasure._folder(str(loommeasure.OUT_DIR / "x" / "y"))


# --- the quiet check ---


class FakeMachine:
    """A clock that moves by `sleep`, and a load and a busy list that follow a script by time."""

    def __init__(self, load_at: Any, busy_at: Any = lambda _t: []) -> None:
        self.now = 0.0
        self.load_at = load_at
        self.busy_at = busy_at
        self.said: list[str] = []

    def clock(self) -> float:
        return self.now

    def sleep(self, seconds: float) -> None:
        self.now += seconds

    def wait(self, **options: float) -> bool:
        return wait_for_quiet(
            lambda: float(self.load_at(self.now)),
            lambda: list(self.busy_at(self.now)),
            self.sleep,
            self.clock,
            say=self.said.append,
            **options,
        )


def test_a_machine_quiet_for_five_minutes_is_quiet() -> None:
    machine = FakeMachine(lambda _t: 0.3)
    assert machine.wait() is True
    assert 300 <= machine.now <= 310


def test_one_bad_look_starts_the_five_minutes_again() -> None:
    machine = FakeMachine(lambda t: 2.5 if 200 <= t < 210 else 0.2)
    assert machine.wait() is True
    assert machine.now >= 210 + 300


def test_a_load_of_exactly_one_is_not_quiet() -> None:
    machine = FakeMachine(lambda _t: 1.0)
    assert machine.wait(give_up_s=600) is False


def test_a_busy_program_is_not_quiet_even_at_low_load() -> None:
    machine = FakeMachine(lambda _t: 0.1, lambda _t: ["ninja"])
    assert machine.wait(give_up_s=600) is False
    assert any("ninja" in line for line in machine.said)


def test_a_machine_that_never_goes_quiet_is_given_up_on() -> None:
    machine = FakeMachine(lambda _t: 5.0)
    assert machine.wait(give_up_s=900) is False
    assert 900 <= machine.now <= 910


# --- the tables ---


def all_rows(**per: Any) -> list[dict[str, Any]]:
    """Rows for multichannel's control: 5 quiet runs, the bar's run and 10 busy runs, all one route."""
    rows = [made_run("multichannel", CONTROL, "quiet", n) for n in range(1, 6)]
    rows.append(made_run("multichannel", CONTROL, "bar"))
    cross = {"pieces": 1001, "differences": 0}
    rows += [
        made_run("multichannel", CONTROL, "busy", n, loom={"planned": 200, "cross_check": cross})
        for n in range(1, 11)
    ]
    return rows


def freerouting_saved(unrouted: int = 5, vias: int = 69) -> dict[str, Any]:
    return {
        "unrouted": unrouted,
        "vias": vias,
        "session_sha256": "5e55105a",
        "tracks_sha256": "",
        "router_s": 27.8,
        "loads": [[0.0, 3.0], [30.0, 9.4]],
    }


def test_the_time_table_gives_the_median_of_the_five_quiet_runs_and_the_ratio() -> None:
    data = Data(all_rows(), saved={"multichannel": SavedRows({"control": freerouting_saved()})})
    text = tables_md(data)
    # Quiet steps 5.1 .. 5.5 s: the median is 5.3 s; the plan's Freerouting time for the control is 25.9 s.
    row = next(
        line for line in text.splitlines() if line.startswith("| multichannel | engineer's") and "5.3" in line
    )
    assert "5.1 / 5.2 / 5.3 / 5.4 / 5.5" in row
    assert "| 25.9 |" in row
    assert "0.20" in row  # 5.3 / 25.9
    assert "27.8 (load 9.4)" in row  # the saved row's own time, with the peak load it was made under


def test_the_vias_table_shows_both_counts_and_the_ratio() -> None:
    rows = [made_run("one-air-max", CONTROL, "bar", vias=228, stacked_vias=0, unrouted=0)]
    saved = {"one-air-max": SavedRows({"control": freerouting_saved(9, 130)})}
    text = tables_md(Data(rows, saved=saved))
    row = next(line for line in text.splitlines() if line.startswith("| one-air-max | engineer's"))
    assert "228 (0 stacked)" in row
    assert "| 9 |" in row  # Freerouting's left
    assert "| 130 |" in row
    assert "1.75" in row


def test_two_different_track_lists_are_shown_not_hidden() -> None:
    rows = all_rows()
    rows[2] = made_run("multichannel", CONTROL, "quiet", 3, track_list="bbbbbbbb22")
    text = tables_md(Data(rows))
    row = next(
        line
        for line in text.splitlines()
        if line.startswith("| multichannel | engineer's") and "bbbbbbbb" in line
    )
    assert "2 track lists" in row
    assert "NO" in row


def test_hashes_are_compared_with_the_last_count_sheet() -> None:
    last = {("multichannel", "control"): {"tracks_sha256": "aaaaaaaa11"}}
    same = tables_md(Data(all_rows(), last=last))
    row = next(
        line
        for line in same.splitlines()
        if "`aaaaaaaa`" in line and "yes" in line and "| multichannel |" in line
    )
    assert "1 track list" in row
    other = tables_md(Data(all_rows(), last={("multichannel", "control"): {"tracks_sha256": "cccccccc33"}}))
    assert any("`cccccccc`" in line and "NO" in line for line in other.splitlines())


def test_the_one_engine_table_gives_the_one_percent_limit_rounded_down() -> None:
    rows = [
        made_run(
            "one-air-max",
            CONTROL,
            "bar",
            loom={"planned": 492, "drawn_first_pass": 473, "drawn_in_passes": 19},
        )
    ]
    text = tables_md(Data(rows))
    row = next(
        line for line in text.splitlines() if line.startswith("| one-air-max | engineer's") and "492" in line
    )
    assert "473 + 19 + 0" in row
    assert "| 4 |" in row


def test_the_clean_table_adds_up_the_cross_check_of_the_busy_runs() -> None:
    text = tables_md(Data(all_rows()))
    assert any("0 differences in 10 runs of 1001 pieces" in line for line in text.splitlines())


def test_a_cross_check_difference_and_a_changed_count_show_up() -> None:
    rows = all_rows()
    rows[7] = made_run(
        "multichannel",
        CONTROL,
        "busy",
        2,
        loom={"planned": 200, "cross_check": {"pieces": 1001, "differences": 3}},
    )
    rows[8] = made_run(
        "multichannel", CONTROL, "busy", 3, unrouted=4, loom={"planned": 200, "failed": 2, "cross_check": {}}
    )
    text = tables_md(Data(rows))
    assert "3 differences in 10 runs" in text
    assert "NOT KiCad's in 1 of 16 runs" in text


def test_the_held_out_table_holds_only_kit_dev_coldfires_seeds() -> None:
    rows = [made_run("kit-dev-coldfire", Placement(n), "bar", unrouted=37) for n in (1, 2)]
    rows.append(made_run("kit-dev-coldfire", CONTROL, "bar"))
    text = tables_md(Data(rows))
    section = text.split("## Exit check 7")[1].split("## ")[0]
    assert "| kit-dev-coldfire | seed 1 |" in section
    assert "| kit-dev-coldfire | seed 3 | not run |" in section
    assert "engineer's" not in section


def test_a_failed_run_is_a_row_and_is_listed() -> None:
    failed = {
        "board": "kit-dev-coldfire",
        "placement": "seed 1",
        "repeat": 1,
        "block": "bar",
        "failed": {"code": "ENGINE_DIED", "message": "gone", "after_s": 3.0},
    }
    text = tables_md(Data([failed]))
    assert "| kit-dev-coldfire | seed 1 | yes | failed |" in text
    assert "kit-dev-coldfire seed 1 run 1 failed (ENGINE_DIED: gone)" in text


def test_an_empty_run_makes_tables_with_no_run_words_and_no_verdict() -> None:
    text = tables_md(Data([]))
    assert text.count("not run") >= 12
    assert "smoke: not run" in text
    # Facts only: no cell marks a pass or a miss.
    assert "✓" not in text and "✗" not in text


def test_smoke_and_the_machine_are_in_the_tables() -> None:
    state = {
        "quiet": {
            "load_start": 0.4,
            "load_end": 0.5,
            "busy_during": [],
            "disturbed": True,
            "why": ["load 1.30 at the end"],
        },
        "yardsticks": {"start": {"a": 1}, "end": {"a": 2}},
    }
    data = Data(
        [], timing={"loom": state}, smoke={"exit": 1, "seconds": 600.0, "tail": ["smoke: step 7 failed"]}
    )
    text = tables_md(data)
    assert "DISTURBED: load 1.30 at the end" in text
    assert "FAILED (exit 1)" in text
    assert "smoke: step 7 failed" in text
    assert "no timing-rule state" in tables_md(Data([]))


def test_the_tables_are_written_to_the_folder(tmp_path: Path) -> None:
    # The command reads a folder under build/loom-measure; here only the pure part is checked.
    assert tables_md(Data([]), "x").startswith("# The measured run (M7b-T15): x")


def test_a_failed_run_is_counted_in_the_medians_and_the_hash_cells() -> None:
    rows = [r for r in all_rows() if not (r["block"] == "quiet" and r["repeat"] == 5)]
    rows = [r for r in rows if not (r["block"] == "busy" and r["repeat"] > 9)]
    text = tables_md(Data(rows))
    assert any("(4 of 5 runs)" in line for line in text.splitlines())
    assert any("9 of 10 runs, 1 track list" in line for line in text.splitlines())
    assert any("5 of 6 runs, 1 track list" in line for line in text.splitlines())


def test_a_missing_last_sheet_is_said_loudly() -> None:
    text = tables_md(Data(all_rows()))
    assert "THE LAST SHEET IS MISSING" in text
    assert "NOT FOUND" in text
    assert "held out: no earlier sheet" in tables_md(Data(all_rows(), last={("x", "y"): {}}))


def test_the_clock_limit_flags_are_shown_apart() -> None:
    rows = all_rows()
    rows[0] = made_run("multichannel", CONTROL, "quiet", 1, rip_up_cut_short=True)
    text = tables_md(Data(rows))
    row = next(
        line for line in text.splitlines() if "6 runs, 1 track list" in line and "0 of 16 runs" in line
    )
    assert "| 0 of 16 runs | 1 of 16 runs |" in row


def test_the_bar_can_be_asked_for_one_board() -> None:
    assert {k for k, _, _ in bar_items("one-air-max")} == {"one-air-max"}
    assert len(bar_items("kit-dev-coldfire")) == 4
    assert len(bar_items()) == 12


# --- the commands: which step gets which switches, and what is refused ---


class Calls:
    """Stands in for run_block and records how it was called."""

    def __init__(self) -> None:
        self.calls: list[dict[str, Any]] = []

    async def __call__(
        self, block: str, items: list[Any], folder: Path, *, cross_check: bool, busy: int
    ) -> int:
        self.calls.append({"block": block, "items": items, "cross_check": cross_check, "busy": busy})
        return 0


@pytest.fixture
def measure_folder(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Path:
    """A run folder the script would have made, under a stand-in OUT_DIR, with a kept engine named."""
    monkeypatch.setattr(loommeasure, "OUT_DIR", tmp_path)
    folder = tmp_path / "run"
    folder.mkdir()
    (folder / "engine.sha256").write_text("abc  perfboard-engine\n")
    monkeypatch.setenv("PERFBOARD_ENGINE", str(tmp_path / "kept" / "x" / "perfboard-engine"))
    return folder


def test_the_timed_steps_run_without_the_cross_check_and_the_busy_step_with_it(
    measure_folder: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    calls = Calls()
    monkeypatch.setattr(loommeasure, "run_block", calls)
    for step in ("quiet", "bar", "busy"):
        assert loommeasure.main([step, str(measure_folder)]) == 0
    by_block = {call["block"]: call for call in calls.calls}
    assert (by_block["quiet"]["cross_check"], by_block["quiet"]["busy"]) == (False, 0)
    assert (by_block["bar"]["cross_check"], by_block["bar"]["busy"]) == (False, 0)
    assert (by_block["busy"]["cross_check"], by_block["busy"]["busy"]) == (True, 8)
    assert len(by_block["quiet"]["items"]) == 20
    assert len(by_block["bar"]["items"]) == 12
    assert len(by_block["busy"]["items"]) == 56


def test_a_step_that_routes_needs_the_scripts_folder_and_a_kept_engine(
    measure_folder: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(loommeasure, "run_block", Calls())
    (measure_folder / "engine.sha256").unlink()
    with pytest.raises(SystemExit):
        loommeasure.main(["bar", str(measure_folder)])
    (measure_folder / "engine.sha256").write_text("abc\n")
    monkeypatch.setenv("PERFBOARD_ENGINE", "/x/build/Release/bin/perfboard-engine")
    with pytest.raises(SystemExit):
        loommeasure.main(["bar", str(measure_folder)])


def test_a_second_run_folder_with_runs_is_refused_because_the_held_out_rows_are_routed_once(
    measure_folder: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(loommeasure, "run_block", Calls())
    first = measure_folder.parent / "first"
    first.mkdir()
    (first / "runs.jsonl").write_text('{"board": "kit-dev-coldfire"}\n')
    with pytest.raises(SystemExit):
        loommeasure.main(["bar", str(measure_folder)])
    # An empty file (a run that stopped before any route) does not count.
    (first / "runs.jsonl").write_text("")
    assert loommeasure.main(["bar", str(measure_folder)]) == 0


def test_run_block_passes_the_switch_to_every_run_and_writes_a_row_for_a_run_that_hangs(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    import asyncio
    import contextlib

    seen: list[tuple[str, bool]] = []

    async def fake_run(
        board: Any, placement: Placement, repeat: int, fallback: Any, cross_check: bool
    ) -> dict[str, Any]:
        seen.append((placement.name, cross_check))
        if placement.seed == 1:
            await asyncio.sleep(10)
        return made_run("multichannel", placement, "x", repeat)

    async def fake_made(block: str, board: Any, engine_path: Path, extra: dict[str, Any]) -> dict[str, Any]:
        return {"block": block}

    monkeypatch.setattr(loommeasure, "one_run", fake_run)
    monkeypatch.setattr(loommeasure, "_made", fake_made)
    monkeypatch.setattr(loommeasure, "default_engine_binary", lambda: Path("/x/kept/a/perfboard-engine"))
    monkeypatch.setattr(loommeasure, "with_dangling_checked", lambda board, scratch: (board, []))
    monkeypatch.setattr(loommeasure, "BusyLoops", lambda count: contextlib.nullcontext())
    monkeypatch.setattr(loommeasure, "RUN_TIMEOUT_S", 0.05)
    items = [("multichannel", CONTROL, 1), ("multichannel", Placement(1), 1)]
    code = asyncio.run(loommeasure.run_block("busy", items, tmp_path, cross_check=True, busy=0))
    assert code == 1  # the hung run is a failed run
    assert seen == [("control", True), ("seed 1", True)]
    rows = loommeasure.read_runs(tmp_path)
    assert [row["block"] for row in rows] == ["busy", "busy"]
    assert rows[1]["failed"]["code"] == "TimeoutError"
