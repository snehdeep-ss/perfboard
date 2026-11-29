"""The bar's public table and its readings of the engine's new fields (L1-T8c, BACKLOG B828, B829, B832, B834,
B836): the public table has no internal name and the same rows as the lead's table, a saved run's board that
the set no longer has is left out (B947), the page check reads the public table, the as-shipped run is
analysed, and the placed row keeps its items' kinds. No engine."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
from typing import Any

import pytest
from launch_examples import aio, hung, refused, run, shipped, with_cli
from perfboard.engine.v2 import perfboard_engine_pb2 as pb
from test_launchboards import DEMO, FACTS, FakeEngine

from d1demo import barlines, launchboards, publictable
from d1demo.launchboards import LaunchBoard

ENG, OURS = "engineer's", "ours"
REFUSED = LaunchBoard("refused", Path("refused.kicad_pcb"), "test", "none", None, "a made-up board")
MADE = {"started_utc": "x", "machine": "m", "checkout_head": "h", "machine_use": "alone", "jobs": 1}
BASELINE: dict[str, int | None] = {
    f"{board}/{placement}": 2 for board in ("demo", "refused") for placement in (ENG, OURS)
}
RULES = (
    "no seed of 8 placed every part legally; the best leaves 6 breaking a rule (overlap); before this job, "
    "70 of the 80 parts it moves already broke one"
)


def rows() -> list[dict[str, Any]]:
    return [shipped(), *(with_cli(run(p, n)) for p in (ENG, OURS) for n in (1, 2))]


def two_boards(extra: list[dict[str, Any]] | None = None) -> list[dict[str, Any]]:
    """The summaries of a demo board (routed rows) and a board whose placement of ours was refused."""
    demo = launchboards.board_summary(DEMO, FACTS, [*rows(), *(extra or [])], BASELINE)
    other = [{**row, "board": "refused"} for row in [shipped(), *(with_cli(run(ENG, n)) for n in (1, 2))]]
    other += [{**refused(n, RULES), "board": "refused"} for n in (1, 2)]
    return [demo, launchboards.board_summary(REFUSED, FACTS, other, BASELINE)]


def lead_text(summaries: list[dict[str, Any]], page: Path = Path("/nonexistent/limits.md")) -> str:
    return launchboards.table_text("t", MADE, summaries, None, page)


# --- the public table and the lead's hold the same rows ---


def test_the_public_table_and_the_lead_s_hold_every_row() -> None:
    public = launchboards.public_table_text(two_boards())
    lead = lead_text(two_boards())
    # Two rows of each board in each of the two tables.
    for text in (public, lead):
        assert text.count("| demo |") == 4 and text.count("| refused |") == 4
    assert "### refused" in lead and "### refused" not in public


def test_the_bar_writes_the_public_table_as_table_md_and_the_lead_s_beside_it(tmp_path: Path) -> None:
    summaries = two_boards()
    launchboards.write_table(tmp_path, "t", MADE, summaries, None)
    assert (tmp_path / "table.md").read_text() == launchboards.public_table_text(summaries)
    internal = (tmp_path / "table-internal.md").read_text()
    assert (
        "Counts for gate LG" in internal and "Counts for gate LG" not in (tmp_path / "table.md").read_text()
    )


def test_a_saved_runs_board_that_the_set_no_longer_has_is_left_out(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """B947: a saved run may hold a board dropped from the set since; its table is made without it."""
    board = {"origin": "KiCad demo", "licence": "l", "reason": "r", "file_version": 20241229,
             "generator_version": "9.0", "zones": {"GND": ["F.Cu"]}}  # fmt: skip
    made = {**MADE, "label": "old", "boards": [{"board": "multichannel"}, {"board": "gone"}]}
    (tmp_path / "made.json").write_text(json.dumps(made))
    for key in ("multichannel", "gone"):
        (tmp_path / f"{key}.json").write_text(json.dumps({**board, "file": f"{key}.kicad_pcb"}))
    saved = [{**row, "board": key} for key in ("multichannel", "gone") for row in rows()]
    (tmp_path / "runs.jsonl").write_text("".join(json.dumps(row) + "\n" for row in saved))
    saved_made, summaries = launchboards.summaries_from_folder(tmp_path, None)
    assert [summary["board"] for summary in summaries] == ["multichannel"]
    public = launchboards.public_table_text(summaries)
    assert "| gone |" not in public and "left out" not in public
    # The lead's table and stderr say what was left out; the public table does not.
    said = "left out (not in today's set): gone"
    assert said in launchboards.table_text("old", saved_made, summaries, None, Path("/nonexistent/limits.md"))
    assert launchboards.main(["--from-folder", str(tmp_path), "--public"]) == 0
    captured = capsys.readouterr()
    assert said in captured.err and "left out" not in captured.out
    assert launchboards.main(["--from-folder", str(tmp_path)]) == 0
    captured = capsys.readouterr()
    assert said in captured.err and said in captured.out


def test_line_g_compares_the_page_with_the_public_table(tmp_path: Path) -> None:
    summaries = two_boards()
    page = tmp_path / "limits.md"
    public = launchboards.public_table_text(summaries)
    page.write_text("# Limits\n\n" + public)
    assert (
        "tables, " in barlines.check_page(public, page).note
        and barlines.check_page(public, page).status == "pass"
    )
    assert "2g** (the limits page's tables equal these two tables, cell for cell): pass" in lead_text(
        summaries, page
    )
    # A page with one row more than the public table is not equal to it.
    tables = barlines.tables_of_run(public)
    assert len(tables) == 2
    with_one_more = "\n\n".join(
        "\n".join(
            [
                head,
                "|---" * head.count("|") + "|",
                *("| " + " | ".join(row) + " |" for row in [*body, body[0]]),
            ]
        )
        for head, body in tables.items()
    )
    page.write_text(with_one_more)
    assert barlines.check_page(public, page).status == "MISS"


# --- no internal name in a public table ---


def test_the_public_table_and_key_hold_no_internal_name() -> None:
    hung_row = [hung(ENG, 1), hung(ENG, 2)]
    summaries = two_boards()
    summaries.append(
        launchboards.board_summary(
            LaunchBoard("other", Path("o.kicad_pcb"), "t", "n", None, "r"),
            FACTS,
            [{**r, "board": "other"} for r in (shipped(), *hung_row, refused(1, RULES), refused(2, RULES))],
            {},
        )
    )
    public = launchboards.public_table_text(summaries)
    assert publictable.internal_names(public) == []
    assert "perfboard's in-house router" in public and "not built" not in public
    assert launchboards.problems_of([], summaries) == [
        p for p in launchboards.problems_of([], summaries) if "internal name" not in p
    ]


@pytest.mark.parametrize(
    "planted",
    [
        "not built yet (L1-P1)",
        "M5-T18",
        "made before L1-T8b",
        "B829",
        "exit check 2e",
        "line 2e",
        "Loom drew it",
        "kernel::FindingSet",
        "bartable.py",
        "launch_first_run.json",
        "scripts/launch-boards.sh",
        "Q75 a",
        "PLACEMENT_NOT_LEGAL",
        "OUTCOME_CLEAN_LATER",
        "the T8 note",
        "milestone M5",
        "M8b2",
        "run t8b2",
        "l1t8-r1",
        "/home/somebody/x",
        "/Users/somebody",
        "PlacedCopperCheck",
        "FindTracks",
    ],
)
def test_the_scan_finds_each_kind_of_internal_name(planted: str) -> None:
    assert publictable.internal_names(f"| a cell: {planted} |"), planted


@pytest.mark.parametrize(
    "plain",
    [
        "set apart: 3 with old tracks the route clears, 0 with pours the refill redraws",
        "R31 with U5 (clearance)",
        "KiCad 9.0: would write",
        "same bytes twice; listed: return path 2, power loops 1, too thin 0",
        "perfboard's in-house router, 600 s",
    ],
)
def test_the_scan_leaves_plain_words_alone(plain: str) -> None:
    assert publictable.internal_names(plain) == []


def test_a_planted_name_in_a_public_cell_fails_the_test_and_the_bar() -> None:
    summaries = two_boards()
    summaries[0]["placements"][ENG]["lines"]["a"]["note"] = "not built yet (L1-P1)"
    public = launchboards.public_table_text(summaries)
    assert any(hit.endswith("L1-P1") for hit in publictable.internal_names(public))
    problems = launchboards.problems_of([], summaries)
    assert any("public table holds internal names" in problem and "L1-P1" in problem for problem in problems)
    # The lead's table may hold what it likes: only the public one is scanned.
    assert "L1-P1" in lead_text(summaries)


def test_a_planted_name_in_the_key_is_found(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(publictable, "_LINES_END", publictable._LINES_END + " See B828.")
    assert publictable.internal_names(launchboards.public_table_text(two_boards()))


# --- Analyze on the board as shipped (B834) ---


def test_the_as_shipped_run_is_analysed_and_the_engineers_cell_shows_it() -> None:
    engine = FakeEngine()
    record = aio(launchboards.shipped_row(engine, Path("demo.kicad_pcb")))  # type: ignore[arg-type]
    (request,) = engine.analyzed
    assert request.full and "analyze" in record["steps_ms"]
    assert record["physics"]["reports"] and engine.calls == ["analyze"]
    summary = launchboards.board_summary(
        DEMO, FACTS, [shipped(physics=record["physics"]), *rows()[1:]], BASELINE
    )
    note = summary["placements"][ENG]["physics"]["note"]
    assert "as shipped: return path 2" in note


def test_an_analyze_error_on_the_board_as_shipped_is_kept_and_misses() -> None:
    record = aio(launchboards.shipped_row(FakeEngine(analyze_error="INTERNAL"), Path("demo.kicad_pcb")))  # type: ignore[arg-type]
    assert record["physics"] == {"error": "INTERNAL: it broke"}
    summary = launchboards.board_summary(
        DEMO, FACTS, [shipped(physics=record["physics"]), *rows()[1:]], BASELINE
    )
    assert summary["placements"][ENG]["physics"]["status"] == "MISS"


# --- the placed row keeps its items' kinds (B832) ---


class KindsEngine(FakeEngine):
    """An engine that sends `drc_items`: the placed board's short names an old unlocked track."""

    async def run_drc(self, branch: pb.BranchRef) -> pb.CheckReport:
        report = await super().run_drc(branch)
        for found in report.findings:
            if found.type == "shorting_items":
                found.items[1].uuid = "track-1"
                found.drc_items.add(kind=pb.DrcItem.KIND_PAD)
                found.drc_items.add(kind=pb.DrcItem.KIND_TRACK, locked=False)
        return report


def test_a_placed_row_keeps_the_kind_and_lock_of_each_item_when_the_engine_gives_them() -> None:
    fake: Any = KindsEngine()
    record = aio(launchboards.routed_row(fake, Path("demo.kicad_pcb"), OURS, "9.0", None))
    (placed,) = record["placed_copper_findings"]
    assert placed["drc_items"] == [
        {"kind": "KIND_PAD", "locked": False, "fill_pending": False},
        {"kind": "KIND_TRACK", "locked": False, "fill_pending": False},
    ]
    assert record["item_kinds_known"] is True
    verdict = barlines.line_e([record, {**record, "repeat": 2}], OURS, shipped())
    assert verdict == barlines.Verdict("pass", barlines_apart(1, 0))


def barlines_apart(tracks: int, pours: int) -> str:
    return f"set apart: {tracks} with old tracks the route clears, {pours} with pours the refill redraws"


def test_an_engine_with_no_kinds_leaves_the_flag_false_and_the_row_not_judged() -> None:
    fake: Any = FakeEngine()
    record = aio(launchboards.routed_row(fake, Path("demo.kicad_pcb"), OURS, "9.0", None))
    assert record["item_kinds_known"] is False and "drc_items" not in record["placed_copper_findings"][0]
    assert barlines.line_e([record, record], OURS, shipped()).status == barlines.NOT_YET


# --- riders ---


def test_made_json_does_not_hold_the_machines_home_path(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(
        launchboards, "provenance", lambda: {"machine": "m", "engine_dirty": 0, "demo_dirty": 0}
    )
    monkeypatch.setattr(launchboards, "_git_head", lambda: "abc")
    monkeypatch.setenv("HOME", "/home/somebody")
    args = argparse.Namespace(label="l", machine="alone", image="", jobs=1)
    made = launchboards._made(args)
    assert "home" not in made and "/home/somebody" not in json.dumps(made)


def test_public_goes_with_from_folder() -> None:
    with pytest.raises(SystemExit):
        launchboards.main(["--public"])


@pytest.mark.parametrize(
    "board_content",
    [
        "R31 with U5 (clearance); U12, R5, C10, D3, L1, T1, M1, Q12, B12 and J3",
        "starved_thermal 3, hole_clearance 2, copper_edge_clearance 1, drill_out_of_range 16",
        "KiCad 9.0: written; KiCad's DRC; Freerouting",
        "net LOOM and part LOOM1 on a board",
    ],
)
def test_the_scan_leaves_what_a_board_may_carry_alone(board_content: str) -> None:
    assert publictable.internal_names(board_content) == []


def test_an_engine_code_never_reaches_a_public_cell() -> None:
    errored = {"error": "INTERNAL: it broke", "reports": []}
    good = [with_cli(run(ENG, n)) for n in (1, 2)]
    summary = launchboards.board_summary(DEMO, FACTS, [shipped(physics=errored), *good], BASELINE)
    other = [
        {**run(ENG, n), "failed": {"code": "ROUTER_TIMEOUT", "message": "x", "after_s": 3.0}} for n in (1, 2)
    ]
    failed = launchboards.board_summary(
        LaunchBoard("other", Path("o.kicad_pcb"), "t", "n", None, "r"),
        FACTS,
        [{**r, "board": "other"} for r in (shipped(), *other)],
        {},
    )
    public = launchboards.public_table_text([summary, failed])
    assert publictable.internal_names(public) == []
    assert "internal: it broke" in public and "failed: router timeout" in public


def test_a_cell_is_cut_at_a_word_end() -> None:
    cut = barlines._short(
        "not legal: copper. all 2 legal tries put copper too close by KiCad's own checks", 50
    )
    assert cut == "not legal: copper. all 2 legal tries put..." and "'" not in cut


# --- the keys say what the table's run did ---


def test_the_key_says_the_engine_reports_the_kinds_when_the_run_saved_them() -> None:
    kinds = {**run(OURS, 1), "item_kinds_known": True}
    summary = launchboards.board_summary(DEMO, FACTS, [shipped(), kinds, {**kinds, "repeat": 2}], BASELINE)
    public = launchboards.public_table_text([summary])
    assert "The engine reports each item's kind and lock, read from KiCad's board" in public
    assert "KiCad reports each item's kind" not in public
    assert "no pour is set apart" not in public


def test_a_table_from_a_run_with_no_kinds_says_the_old_tracks_were_told_by_the_files_ids() -> None:
    summary = launchboards.board_summary(DEMO, FACTS, rows(), BASELINE)  # old_tracks_known only
    public = launchboards.public_table_text([summary])
    assert "told by the IDs in the board file" in public
    assert "The engine reports each item's kind" not in public


def test_the_key_says_a_fresh_pour_counts_and_the_board_as_shipped_is_analysed_once() -> None:
    public = launchboards.public_table_text(two_boards())
    assert "a finding on a pour whose fill is fresh" in public
    assert "analysed once, so its answer is not compared between two processes" in public
    for jargon in ("the bar", "the decoupling view", "the first run"):
        assert jargon not in public.replace("our first measured run", "")
