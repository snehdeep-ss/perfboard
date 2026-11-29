"""L1-P1: what place_parts says about the copper check after the search. A clean placement says what was not
judged (the other DRC types; pours when the board has them) and never reads as "no copper fault"; a later seed
says why the best one was passed over; findings with old tracks are named with when they go; a refusal for
copper names the findings and the next steps, never "more seeds"."""

from __future__ import annotations

import pytest
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import answers


def _finding(kind: str, *parts: tuple[str, str]) -> pb.Finding:
    finding = pb.Finding(checker="drc", type=kind, message=f"({kind})")
    for refdes, net in parts:
        finding.items.append(pb.ItemRef(refdes=refdes) if refdes else pb.ItemRef(uuid="0f00ba12-aaaa"))
        finding.nets.append(net)
    return finding


def _placed(check: pb.CopperCheck) -> pb.JobDone:
    done = pb.JobDone(summary="placed 5 parts")
    done.apply_result.CopyFrom(pb.ApplyResult(committed=True, new_revision=1))
    report = pb.PlacementReport(legal=True, repeatable=True, parts=9, movable=5)
    report.copper_check.CopyFrom(check)
    done.placement_report.CopyFrom(report)
    return done


def _copper_line(check: pb.CopperCheck) -> str:
    lines = answers.placement_summary(_placed(check), 60, old_tracks=False).splitlines()
    return next((line for line in lines if line.startswith("copper:")), "")


def test_a_clean_winner_says_what_it_did_not_judge() -> None:
    check = pb.CopperCheck(outcome=pb.CopperCheck.OUTCOME_CLEAN_FIRST, legal_seeds=8, seeds_checked=1)
    line = _copper_line(check)
    assert line.startswith("copper: KiCad's clearance, short and hole-clearance checks of the moved parts")
    assert "found no new finding on the best placement by cost" in line
    assert "the other DRC types are not judged here: check_drc with no parts judges them" in line
    assert "pours" not in line  # this board has none
    assert "no copper fault" not in line and "clean" not in line  # the lead's addition 2
    check.has_pours = True
    assert "pours are not judged here; the route's refill and the full DRC judge them" in _copper_line(check)


def test_a_later_seed_says_why_the_best_was_passed_over_and_names_old_tracks() -> None:
    check = pb.CopperCheck(
        outcome=pb.CopperCheck.OUTCOME_CLEAN_LATER,
        legal_seeds=5,
        seeds_checked=2,
        committed=3,
        findings_total=2,
        old_track_total=1,
    )
    check.findings.extend(
        [
            _finding("shorting_items", ("R1", "SIG"), ("U1", "VDD")),
            _finding("clearance", ("R4", "GND"), ("", "")),
        ]
    )
    check.old_track_findings.append(_finding("clearance", ("C3", "VCC"), ("", "GND")))
    line = _copper_line(check)
    assert "the best placement by cost had 2 new findings" in line
    assert "R1 on SIG, U1 on VDD (shorting_items); R4 on GND (clearance)" in line
    assert "this is the next best with none apart from 1 with the board's old tracks" in line
    assert "(C3 on VCC, net GND (clearance))" in line
    assert "they go only at a route that clears the old tracks" in line
    assert "with keep they stay, and so do these findings" in line  # the lead's Q-a words
    assert "try 2 of 5 legal by cost" in line


def test_a_clean_winner_with_old_tracks_says_they_are_new_findings_that_do_not_stop_it() -> None:
    check = pb.CopperCheck(outcome=pb.CopperCheck.OUTCOME_CLEAN_FIRST, seeds_checked=1, old_track_total=1207)
    check.old_track_findings.append(_finding("clearance", ("U1", "SIG"), ("", "GND")))
    line = _copper_line(check)
    assert "found no new finding on the best placement by cost apart from 1207 with the board's old" in line
    assert "found no new finding on the best placement by cost;" not in line


@pytest.mark.parametrize("outcome", [pb.CopperCheck.OUTCOME_UNSPECIFIED, pb.CopperCheck.OUTCOME_NOT_RUN])
def test_no_copper_line_when_the_check_did_not_run(outcome: pb.CopperCheck.Outcome.ValueType) -> None:
    assert _copper_line(pb.CopperCheck(outcome=outcome)) == ""


def test_a_refusal_for_copper_names_the_findings_and_the_next_steps() -> None:
    refused = pb.JobDone(summary="not placed (PLACEMENT_NOT_LEGAL)")
    refused.apply_result.CopyFrom(
        pb.ApplyResult(
            transaction_error=pb.ErrorInfo(
                code="PLACEMENT_NOT_LEGAL",
                message="not legal: copper. each of the 8 legal tries puts copper too close",
                hint="nothing was changed",
            )
        )
    )
    report = refused.placement_report
    report.not_legal_reason = pb.PlacementReport.NOT_LEGAL_REASON_COPPER
    report.copper_check.outcome = pb.CopperCheck.OUTCOME_NONE_CLEAN
    report.copper_check.findings_total = 1
    report.copper_check.findings.append(_finding("hole_clearance", ("R5", ""), ("MH1", "")))
    code, text = answers.placement_refusal(refused, 60)
    assert code == "PLACEMENT_NOT_LEGAL"
    assert text.count("not legal: copper") == 1
    assert text.count("nothing changed") == 1  # said once (the review's item 9)
    assert "nothing was changed" not in text  # the engine's hint is not repeated
    assert "next: give the parts room (place_parts with gap_mm 1)" in text
    assert "route and check the board as placed (route_board, then check_drc)" in text
    assert "more moves or seeds" not in text
    _, with_gap = answers.placement_refusal(refused, 60, gap_nm=1_000_000)
    assert "gap_mm" not in with_gap  # the job kept 1 mm already
