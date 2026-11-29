"""L1-P2 (B618): a placement refused by the search's own rules says, in the adapter's words, whether the
movable parts broke the same rules before this job (the session's head when the job started), each part's
rule and the other part, and next steps the tools can take. It offers more seeds only when they kept the rules
before the job (exit check 15b), never says which parts have room (it does not know), and fits one answer with
its next steps."""

from __future__ import annotations

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import answers

Break = pb.PartRuleBreak


def _refused(
    given: pb.PlacementAsGiven, breaks: list[pb.PartRuleBreak], movable: int = 80, seeds: int = 8
) -> pb.JobDone:
    """A job refused by the rules, the engine's own hint still the old one."""
    done = pb.JobDone(
        summary=f"not placed (PLACEMENT_NOT_LEGAL): wire 1304.8 -> 1308.3 mm, 0 of {seeds} seeds legal"
    )
    done.apply_result.transaction_error.CopyFrom(
        pb.ErrorInfo(
            code="PLACEMENT_NOT_LEGAL",
            message="no seed of 8 placed every part legally",
            hint="give the job more moves or seeds, fewer rules, or more room; nothing was changed",
        )
    )
    report = done.placement_report
    report.not_legal_reason = pb.PlacementReport.NOT_LEGAL_REASON_RULES
    report.movable = movable
    report.repeatable = True
    report.search_ms = 2200
    report.seeds.extend(pb.SeedResult() for _ in range(seeds))
    report.as_given.CopyFrom(given)
    report.rule_breaks.extend(breaks)
    report.illegal_parts.extend(dict.fromkeys(b.part for b in breaks if not b.fixed))
    report.illegal_fixed_parts.extend(dict.fromkeys(b.part for b in breaks if b.fixed))
    return done


def _no_more_seeds(text: str) -> None:
    assert "more seeds" not in text
    assert "more moves" not in text
    assert "seeds 16" not in text


def _honest(text: str) -> None:
    """What no refusal may say: which parts have room (unknown), or "as you gave it" (it is the head before
    the job, not the file), or the code twice on the reason's line."""
    assert "have room" not in text and "has room" not in text
    assert "as you gave" not in text and "where you put" not in text
    assert "nothing changed: PLACEMENT_NOT_LEGAL" not in text
    assert len(text.encode()) <= answers.MAX_ANSWER_BYTES


def test_a_board_packed_tighter_than_the_rule_says_so_and_offers_no_more_seeds() -> None:
    done = _refused(
        pb.PlacementAsGiven(movable_breaking=70, too_close=69, overlap=69, off_board=2),
        [
            Break(part="C14", rule=Break.RULE_OVERLAP, others=["J2"], others_total=1, as_given=True),
            Break(part="U1", rule=Break.RULE_OVERLAP, others=["J1", "C3"], others_total=2, as_given=True),
            Break(part="U1", rule=Break.RULE_OFF_BOARD, as_given=False),
            Break(
                part="J2", rule=Break.RULE_OVERLAP, others=["C14"], others_total=1, as_given=True, fixed=True
            ),
            Break(
                part="J9", rule=Break.RULE_OVERLAP, others=["U1"], others_total=1, as_given=False, fixed=True
            ),
        ],
    )
    code, text = answers.placement_refusal(done, 60)
    assert code == "PLACEMENT_NOT_LEGAL"
    assert (
        "nothing changed: no seed of 8 placed every part legally. This board is packed tighter than our rule "
        "allows (no two parts' courtyards may meet): 70 of the 80 parts it moves already broke a rule before "
        "this job (69 too close to another part, 2 off the board; a part can break more than one), so a "
        "longer search or other seeds are not likely to help." in text
    )
    assert "\n- C14: overlaps J2 (before this job too)\n" in text
    assert "\n- U1: overlaps J1, C3 (before this job too); off the board (new)\n" in text
    assert "J2:" not in text  # a fixed part is named in its own line, not as a part to place
    assert "fixed parts that broke a rule before this job too (left as they are): J2" in text
    assert "fixed parts a moved part now meets: J9" in text
    assert (
        "next: keep the board as placed and tell the user it was not placed (route_board routes it as it is, "
        "then check_drc); try moving fewer parts (place_parts with movable naming only some, leaving out the "
        "parts above); it may still be refused" in text
    )
    assert "packed too tight for perfboard's experimental placement" in text
    assert text.count("nothing changed") == 1
    _no_more_seeds(text)
    _honest(text)


def test_a_gap_is_part_of_the_rule_and_parts_new_here_can_be_fixed() -> None:
    done = _refused(
        pb.PlacementAsGiven(movable_breaking=3, too_close=3, overlap=1, gap=2),
        [
            Break(part="C1", rule=Break.RULE_OVERLAP, others=["J1"], others_total=1, as_given=True),
            Break(part="R4", rule=Break.RULE_GAP, others=["R5"], others_total=1, as_given=False),
        ],
    )
    _, text = answers.placement_refusal(done, 60, gap_nm=1_000_000)
    assert "(no two parts' courtyards may meet, and 1 mm between parts): 3 of the 80" in text
    assert "\n- R4: closer than the gap to R5 (new)\n" in text
    assert (
        "R4 broke none of those rules before this job: naming them in fixed keeps them where they were"
        in text
    )
    assert "next: a smaller gap (place_parts with a smaller gap_mm); keep the board as placed" in text
    _, no_gap = answers.placement_refusal(done, 60)
    assert "smaller gap" not in no_gap
    _no_more_seeds(text)
    _honest(text)


def test_another_rule_broken_before_the_job_is_named_and_offers_no_more_seeds() -> None:
    done = _refused(
        pb.PlacementAsGiven(movable_breaking=16, area=16),
        [Break(part="R3", rule=Break.RULE_AREA, others=["ch1"], others_total=1, as_given=True)],
    )
    _, text = answers.placement_refusal(done, 60)
    assert (
        "16 of the 80 parts it moves already broke a rule before this job (16 outside their placement areas; "
        "a part can break more than one)" in text
    )
    assert "packed" not in text  # no courtyard was too close before the job
    assert "\n- R3: outside its placement area ch1 (before this job too)\n" in text
    assert "already breaks perfboard's placement rules as it is" in text
    _no_more_seeds(text)
    _honest(text)


def test_a_board_that_kept_the_rules_before_the_job_offers_twice_the_seeds() -> None:
    breaks = [Break(part="R3", rule=Break.RULE_OVERLAP, others=["R4"], others_total=1, as_given=False)]
    _, text = answers.placement_refusal(_refused(pb.PlacementAsGiven(), breaks), 60, gap_nm=500_000)
    assert "though before this job all 80 parts the job moves kept these rules" in text
    assert "next: more seeds (place_parts with seeds 16), a smaller gap_mm, fewer parts to move" in text
    assert "keep the board as placed and tell the user it was not placed" in text
    assert "packed" not in text
    _honest(text)
    _, more = answers.placement_refusal(_refused(pb.PlacementAsGiven(), breaks, seeds=200), 60)
    assert "seeds 256" in more  # twice the job's, at most the engine's limit
    _, most = answers.placement_refusal(_refused(pb.PlacementAsGiven(), breaks, seeds=256), 60)
    assert "more seeds" not in most


def test_a_long_refusal_fits_one_answer_and_keeps_its_next_steps() -> None:
    rules = [r for r in Break.Rule.values() if r != Break.RULE_UNSPECIFIED]
    names = [f"PART{i:04d}" for i in range(8)]
    breaks = [
        Break(part=f"LONGNAME{p:03d}", rule=rule, others=names, others_total=40, as_given=p % 2 == 0)
        for p in range(100)
        for rule in rules
    ]
    breaks += [
        Break(part=f"FIXED{p:03d}", rule=Break.RULE_OVERLAP, others=names, others_total=8, fixed=True)
        for p in range(100)
    ]
    done = _refused(
        pb.PlacementAsGiven(movable_breaking=100, too_close=100, overlap=100), breaks, movable=150
    )
    _, text = answers.placement_refusal(done, 60)
    _honest(text)
    assert "\nnext: " in text
    assert text.endswith("search 2.2 s of the 60 s limit")
    assert "- and " in text and " more" in text  # the parts not given a line are counted
    assert "cut to 4 KB" not in text


def test_every_rule_has_words_and_long_lists_are_cut() -> None:
    rules = [r for r in Break.Rule.values() if r != Break.RULE_UNSPECIFIED]
    breaks = [Break(part=f"R{i}", rule=rule, others=["X"], others_total=11) for i, rule in enumerate(rules)]
    breaks += [Break(part=f"C{i}", rule=Break.RULE_OVERLAP, others=["J1"], others_total=1) for i in range(20)]
    lines, new_here = answers.part_rule_lines(_refused(pb.PlacementAsGiven(), breaks).placement_report)
    assert "breaks a rule" not in "\n".join(lines)  # each rule has its own words
    assert lines[0] == "- R0: overlaps X (+10 more) (new)"
    assert len(lines) == answers.MAX_PART_LINES + 1
    assert lines[-1].startswith(f"- and {len(breaks) - answers.MAX_PART_LINES} more: ")
    assert len(new_here) == len(breaks)
