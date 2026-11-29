"""L1-P1 (Q75): the bar's --place-only rows and table (d1demo.placegap): what the copper check did with one
placement, and the count of boards placed."""

from __future__ import annotations

from typing import Any

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from d1demo import placegap


def _done(outcome: pb.CopperCheck.Outcome.ValueType, committed: bool) -> pb.JobDone:
    done = pb.JobDone()
    done.apply_result.committed = committed
    check = done.placement_report.copper_check
    check.outcome, check.legal_seeds, check.seeds_checked, check.findings_total = outcome, 8, 2, 1
    finding = check.findings.add(type="clearance")
    finding.items.add(refdes="R2")
    finding.nets.append("")
    done.placement_report.search_ms = 1234.5
    return done


def test_a_row_and_the_table_say_what_the_check_did() -> None:
    later = placegap.copper_record(_done(pb.CopperCheck.OUTCOME_CLEAN_LATER, True))
    assert later["outcome"] == "clean later" and later["committed"]
    assert later["winner_named"] == ["R2 (clearance)"]
    refused = _done(pb.CopperCheck.OUTCOME_NONE_CLEAN, False)
    refused.apply_result.transaction_error.code = "PLACEMENT_NOT_LEGAL"
    rules = pb.JobDone()
    rules.placement_report.not_legal_reason = pb.PlacementReport.NOT_LEGAL_REASON_RULES
    assert placegap.copper_record(rules)["outcome"] == "refused: rules"
    rows: list[dict[str, Any]] = [
        {"board": "b", "copper": later, "place_s": 61.0},
        {"board": "a", "copper": placegap.copper_record(refused), "place_s": 70.2},
        {"board": "c", "failed": {"code": "UNAVAILABLE"}},
    ]
    table = placegap.place_table("x", {"gap_mm": 1.0}, rows)
    assert "| a | refused: copper | 8 / 2 | 1: R2 (clearance) |" in table
    assert table.index("| a |") < table.index("| b |") < table.index("| c | failed")
    assert table.endswith("Placed (clean first or clean later): 1 of 3 boards.\n")


def test_a_refused_row_keeps_the_answer_place_parts_gives_and_the_table_quotes_it() -> None:
    """L1-P2: the machine run quotes each refused board's answer as a user gets it."""
    refused = pb.JobDone(summary="not placed (PLACEMENT_NOT_LEGAL)")
    refused.apply_result.transaction_error.code = "PLACEMENT_NOT_LEGAL"
    report = refused.placement_report
    report.not_legal_reason = pb.PlacementReport.NOT_LEGAL_REASON_RULES
    report.movable = 2
    report.seeds.add()
    report.as_given.movable_breaking = report.as_given.too_close = 1
    job = pb.PlacementJob(time_budget_ms=60_000)
    answer = placegap.refusal_answer(refused, job)
    assert answer.startswith("PLACEMENT_NOT_LEGAL: not placed (PLACEMENT_NOT_LEGAL)\nnothing changed:")
    assert "packed tighter than our rule allows" in answer
    assert placegap.refusal_answer(_done(pb.CopperCheck.OUTCOME_CLEAN_FIRST, True), job) == ""
    rows: list[dict[str, Any]] = [
        {"board": "a", "copper": placegap.copper_record(refused), "place_s": 1.0, "answer": answer}
    ]
    table = placegap.place_table("x", {"gap_mm": 0.0}, rows)
    assert table.endswith(f"## a: the answer place_parts gives\n\n```\n{answer}\n```\n")
