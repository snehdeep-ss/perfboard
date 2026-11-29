"""The Loom A/B (M7b-T13): the ratio table, its checks, the request files and the engine labels. No engine."""

from __future__ import annotations

import json
from pathlib import Path
from typing import Any

import pytest

from d1demo.boards import BAR_BOARDS, GAP_NM
from d1demo.countsheet import Placement, RefusedError
from d1demo.loomab import (
    busy_names,
    engine_order,
    engine_path,
    median_and_spread,
    problems,
    ratio_table,
    ratios,
    ratios_md,
    read_output,
    request_lines,
)

CONTROL, SEED1 = Placement(), Placement(1)


def run(rnd: int, engine: str, step_s: float, placement: str = "control", **more: Any) -> dict[str, Any]:
    base: dict[str, Any] = {
        "round": rnd,
        "board": "multichannel",
        "placement": placement,
        "engine": engine,
        "step_s": step_s,
        "left": 0,
        "vias": 40,
        "tracks_sha256": f"hash-{engine}",
        "placement_hpwl_nm": None,
        "loom_fallback": False,
        "may_have_hit_time_limit": False,
    }
    return {**base, **more}


def test_ratio_is_the_engines_step_over_the_bases_in_the_same_round() -> None:
    runs = [run(1, "1.0", 10.0), run(1, "new", 5.0), run(2, "1.0", 20.0), run(2, "new", 8.0)]
    assert ratios(runs, "multichannel", "control", "1.0", "new", 3) == [0.5, 0.4, None]


def test_median_and_spread_skip_missing_rounds() -> None:
    median, spread = median_and_spread([0.5, None, 0.7, 0.6])
    assert median == pytest.approx(0.6) and spread == pytest.approx(0.2)
    assert median_and_spread([None, None]) == (None, None)


def test_table_has_ratios_and_never_seconds() -> None:
    runs = [run(r, e, s) for r, (b, n) in enumerate([(10.0, 5.0), (10.0, 6.0), (10.0, 7.0)], 1)
            for e, s in (("1.0", b), ("new", n))]  # fmt: skip
    table = ratio_table(runs, [("multichannel", CONTROL)], "1.0", ["new"], 3)
    assert "| multichannel | control | `new` | 0.500 | 0.600 | 0.700 | **0.600** | 0.200 |" in table
    made = {"busy_ok": False, "started_utc": "t", "engine_commit": "abc", "load_at_start": 0.1}
    text = ratios_md("x", made, [("multichannel", CONTROL)], runs, "1.0", ["new"], 3)
    assert "busy: not a result" not in text
    for step in {r["step_s"] for r in runs}:  # no run's seconds, however written
        for written in (str(step), f"{step:.1f}", f"{step:.3f}"):
            assert written not in text, written


def test_busy_run_is_marked() -> None:
    made = {"busy_ok": True, "started_utc": "t", "engine_commit": "abc", "load_at_start": 3.2}
    assert "busy: not a result" in ratios_md("x", made, [("multichannel", CONTROL)], [], "1.0", ["new"], 3)


def test_heavy_work_is_found_but_not_this_program() -> None:
    processes = [
        (10, "bash", "bash"),
        (11, "perfboard-engin", "build/Release/bin/perfboard-engine serve"),
        (12, "ninja", "ninja -C build/Release"),
        (13, "cc1plus", "cc1plus -quiet x.cpp"),
        (14, "ctest", "ctest"),
        (15, "clang-tidy", "clang-tidy x.cpp"),
        (16, "java", "java -jar freerouting.jar"),
        (17, "bash", "bash scripts/loom-count.sh sheet"),
        (18, "python", "python -m d1demo.countsheet --label x"),
        (19, "python", "python -m d1demo.loomab --label countsheet-like"),
        (20, "javac", "javac X.java"),
        (21, "ninja-helper", "ninja-helper"),
    ]
    assert busy_names(processes, me=19) == [
        "perfboard-engin (pid 11)",
        "ninja (pid 12)",
        "cc1plus (pid 13)",
        "ctest (pid 14)",
        "clang-tidy (pid 15)",
        "java (pid 16)",
        "loom-count (pid 17)",
        "countsheet (pid 18)",
    ]
    assert busy_names([(10, "bash", "bash")], me=1) == []


def test_engine_order_turns_each_round() -> None:
    assert engine_order("base", ["a", "b"], 1) == ["base", "a", "b"]
    assert engine_order("base", ["a", "b"], 2) == ["a", "b", "base"]
    assert engine_order("base", ["a", "b"], 3) == ["b", "base", "a"]
    assert engine_order("base", ["a", "b"], 4) == ["base", "a", "b"]
    assert engine_order("base", ["a"], 2) == ["a", "base"]


def test_rounds_with_other_hashes_or_counts_are_flagged() -> None:
    runs = [run(1, "new", 5.0), run(2, "new", 5.0, tracks_sha256="other", vias=41), run(3, "1.0", 9.0)]
    said = " ".join(problems(runs))
    assert "multichannel control new: the rounds gave different track lists" in said
    assert "different left or vias counts" in said
    assert problems([run(1, "1.0", 9.0), run(2, "1.0", 9.0)]) == []


def test_failed_fallback_clock_and_placement_are_flagged() -> None:
    runs = [
        run(1, "a", 1.0, "seed 1", placement_hpwl_nm=5),
        run(1, "b", 1.0, "seed 1", placement_hpwl_nm=6, loom_fallback=True, may_have_hit_time_limit=True),
        {"round": 1, "board": "multichannel", "placement": "control", "engine": "a", "failed": "no route"},
    ]
    said = " ".join(problems(runs))
    assert "the fallback was on" in said and "a clock limit may have fired" in said
    assert "not given the same placement" in said and "round 1 failed (no route)" in said


def test_output_is_read_as_a_record() -> None:
    route = {
        "route": {
            "committed": True,
            "metrics": {"unrouted_connections": 0, "via_count": 42},
            "report": {"router": {"tracks_sha256": "ab", "loom_fallback": False}},
        },
        "timing": {"ms": 12345.6},
    }
    placed = {"optimize_placement": {"committed": True, "report": {"after": {"hpwl_nm": 7}}}}
    record = read_output("noise\n" + json.dumps(placed) + "\n" + json.dumps(route) + "\n")
    assert record["step_s"] == 12.346 and record["left"] == 0 and record["vias"] == 42
    assert record["tracks_sha256"] == "ab" and record["placement_hpwl_nm"] == 7
    assert "failed" in read_output("")
    assert "failed" in read_output(json.dumps({"optimize_placement": {"committed": False}}))


def test_requests_for_the_engineers_placement_and_for_a_seed() -> None:
    board = BAR_BOARDS["multichannel"]
    file, lines = request_lines(board, CONTROL)
    assert file == board.reference and [next(iter(line)) for line in lines] == ["route"]
    file, lines = request_lines(board, Placement(3))
    assert file == board.start and [next(iter(line)) for line in lines] == ["optimize_placement", "route"]
    assert lines[0]["optimize_placement"]["seed"] == 3
    assert lines[0]["optimize_placement"]["gap_nm"] == GAP_NM
    assert "loom_fallback" not in lines[1]["route"]  # Loom 1.0 does not know it
    heap = request_lines(BAR_BOARDS["one-air-max"], SEED1)[1]
    assert [next(iter(line)) for line in heap] == ["apply", "optimize_placement", "route"]


def test_engine_labels(tmp_path: Path) -> None:
    kept = tmp_path / "kept" / "1.0"
    kept.mkdir(parents=True)
    (kept / "perfboard-engine").write_text("")
    assert engine_path("1.0", tmp_path) == (kept / "perfboard-engine").resolve()
    for bad in ("../x", "/etc", ".hidden", "nope"):
        with pytest.raises(RefusedError):
            engine_path(bad, tmp_path)
    outside = tmp_path / "elsewhere"
    outside.mkdir()
    (outside / "perfboard-engine").write_text("")
    release = tmp_path / "release"
    (release / "kept").mkdir(parents=True)
    (release / "kept" / "link").symlink_to(outside)
    with pytest.raises(RefusedError, match="outside"):
        engine_path("link", release)
