"""The adapter's small rules (answers.py), no engine: units, layer names, limits, the route rule, undo."""

from __future__ import annotations

import math
import os
from collections.abc import Sequence
from pathlib import Path

import pytest
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import answers


def test_millimetres_are_written_as_the_views_write_them() -> None:
    assert answers.mm(141_605_000) == "141.605"
    assert answers.mm(90_000_000) == "90"
    assert answers.mm(-1_500_000) == "-1.5"
    assert answers.mm(-1) == "0"
    assert answers.to_nm(12.3456789) == 12_345_679


def test_layers_go_by_kicads_names_in_any_case_or_by_number() -> None:
    assert answers.layer_number("F.Cu") == 0
    assert answers.layer_number("b.cu") == 2
    assert answers.layer_number("In4.Cu") == 10
    assert answers.layer_number("F.Silkscreen") == answers.layer_number("F.SilkS") == 5
    assert answers.layer_number("Edge.Cuts") == 25
    assert answers.layer_number("31") == 31
    with pytest.raises(ValueError, match=r"F\.Cu, B\.Cu"):
        answers.layer_number("top")


def test_an_answer_is_cut_to_4_kb_with_a_note() -> None:
    assert answers.fit("short") == "short"
    cut = answers.fit("é" * 5000)
    assert len(cut.encode()) <= answers.MAX_ANSWER_BYTES
    assert cut.endswith("ask for fewer items)")


def test_limits_have_defaults_and_ceilings() -> None:
    assert answers.seconds_to_ms(0, answers.DEFAULT_ROUTE_S) == 600_000
    assert answers.seconds_to_ms(90, answers.DEFAULT_PLACE_S) == 90_000
    with pytest.raises(ValueError):
        answers.seconds_to_ms(answers.MAX_JOB_S + 1, answers.DEFAULT_PLACE_S)
    assert answers.picture_width(0) == 1200
    assert answers.picture_width(1568) == 1568
    with pytest.raises(ValueError):
        answers.picture_width(1569)


def test_auto_starts_from_an_empty_board_only_after_parts_moved() -> None:
    assert answers.existing_tracks("auto", parts_moved=True).used == "clear"
    kept = answers.existing_tracks("auto", parts_moved=False)
    assert (kept.clear, kept.rip_up, kept.used) == (False, False, "keep")
    assert answers.existing_tracks("keep", parts_moved=True).used == "keep"
    assert answers.existing_tracks("rip_up", parts_moved=False, router="freerouting").rip_up
    with pytest.raises(ValueError):
        answers.existing_tracks("delete", parts_moved=False)


def test_loom_keeps_or_clears_but_never_rips_up() -> None:
    """Loom is the default router (M7b-T16) and keeps or clears like Freerouting (M7b-T11); only `rip_up` is
    refused before the engine, with a hint naming Freerouting."""
    assert answers.existing_tracks("auto", parts_moved=False, router="loom").used == "keep"
    assert answers.existing_tracks("auto", parts_moved=True, router="loom").used == "clear"
    assert answers.existing_tracks("keep", parts_moved=True, router="loom").used == "keep"
    assert answers.existing_tracks("clear", parts_moved=False, router="loom").clear
    with pytest.raises(ValueError, match="router freerouting"):
        answers.existing_tracks("rip_up", parts_moved=False)
    assert answers.existing_tracks("rip_up", parts_moved=False, router="freerouting").rip_up


def test_undo_goes_back_by_changes_made_through_the_adapter() -> None:
    history = answers.History()
    history.changed(1)
    history.changed(2)
    history.changed(5)  # the engine's revisions need not be in steps of one
    assert history.target(1) == 2
    assert history.target(3) == 0
    history.undone(2)
    assert history.revisions == [0, 1]
    with pytest.raises(ValueError, match="steps must be 1 to 1"):
        history.target(2)
    with pytest.raises(ValueError, match="nothing to undo yet"):
        answers.History().target(1)


def test_boards_come_from_the_board_folder_only(tmp_path: Path) -> None:
    (tmp_path / "a").mkdir()
    (tmp_path / "a" / "one.kicad_pcb").write_text("")
    (tmp_path / "a" / "one-backups").mkdir()
    (tmp_path / "a" / "one-backups" / "old.kicad_pcb").write_text("")
    (tmp_path / "two.kicad_pcb").write_text("")
    assert answers.list_boards(tmp_path) == ["a/one.kicad_pcb", "two.kicad_pcb"]
    assert answers.boards_answer(tmp_path, limit=1).startswith(
        "2 boards in the folder you gave perfboard, the first"
    )
    assert ", the first 1 shown" in answers.boards_answer(tmp_path, limit=1)
    assert answers.board_path(tmp_path, "a/one.kicad_pcb") == (tmp_path / "a" / "one.kicad_pcb").resolve()
    with pytest.raises(ValueError, match="outside"):
        answers.board_path(tmp_path / "a", "../two.kicad_pcb")


def test_saved_copies_are_listed_apart_and_last_and_still_open(tmp_path: Path) -> None:
    """L1-T2: save_board's copies don't crowd the user's boards: one line, how many and the newest."""
    (tmp_path / "board.kicad_pcb").write_text("")
    for number in (1, 2):
        folder = tmp_path / answers.SAVED_FOLDER / f"board-{number}"
        folder.mkdir(parents=True)
        (folder / f"board-{number}.kicad_pcb").write_text("")
        os.utime(folder / f"board-{number}.kicad_pcb", ns=(number * 10**9, number * 10**9))
    assert answers.boards_answer(tmp_path).splitlines() == [
        "1 boards in the folder you gave perfboard (open one by this name):",
        "board.kicad_pcb",
        "and 2 copies save_board made, under perfboard-out/ "
        "(newest: perfboard-out/board-2/board-2.kicad_pcb)",
    ]
    saved = "perfboard-out/board-1/board-1.kicad_pcb"
    assert answers.board_path(tmp_path, saved) == (tmp_path / saved).resolve()
    with pytest.raises(ValueError, match="no board"):
        answers.board_path(tmp_path, "three.kicad_pcb")


def test_a_refused_change_says_why_op_by_op_within_4_kb() -> None:
    result = pb.ApplyResult(committed=False)
    for i in range(300):
        op = result.results.add(op_id=f"R{i}", status=pb.OpResult.STATUS_REJECTED)
        op.error.CopyFrom(pb.ErrorInfo(code="LOCKED", message=f"R{i} is locked", hint="unlock it first"))
    result.results.add(op_id="C1", status=pb.OpResult.STATUS_SKIPPED)
    code, text = answers.refusal(result)
    assert code == "LOCKED"  # no transaction error: the first refused op's
    assert text.startswith("nothing changed: 300 of 301 ops refused")
    assert "- R0: LOCKED: R0 is locked (hint: unlock it first)" in text
    assert text.endswith("... 290 more refused")
    assert len(text.encode()) <= answers.MAX_ANSWER_BYTES
    result.transaction_error.CopyFrom(pb.ErrorInfo(code="STALE_REVISION", message="the board moved on"))
    assert answers.refusal(result)[1].startswith("nothing changed: STALE_REVISION: the board moved on")


def test_a_full_undo_memory_says_how_to_go_on_in_the_tools_words() -> None:
    """L1-F2: JOURNAL_FULL (the engine's words) becomes the way on with save_board and open_board, the figures
    said once; "undo still works" only for the byte limit, not when the undo was refused, and never for the
    entry cap (where undo is refused too)."""
    result = pb.ApplyResult(committed=False)
    result.results.add(op_id="move", status=pb.OpResult.STATUS_SKIPPED)
    result.transaction_error.CopyFrom(
        pb.ErrorInfo(
            code="JOURNAL_FULL",
            message="the undo memory of this session is full: it holds 600.4 MB, its limit is 600.0 MB; "
            "nothing was changed",
            hint="save the board, then open the saved board again: ...",
        )
    )
    code, text = answers.refusal(result)
    assert code == "JOURNAL_FULL"
    assert text.startswith(
        "nothing changed: perfboard's undo memory for this board is full: it holds 600.4 MB, its limit is "
        "600.0 MB.\n"
    )
    assert text.count("undo memory") == 2  # the figures once, then the way on
    assert "save_board" in text and "open_board" in text and "perfboard-out/" in text
    assert "What is lost is the undo history" in text
    assert "The board file the user opened is unchanged." in text
    assert text.endswith(answers.JOURNAL_FULL_UNDO)
    assert "loom" not in text.lower() and "GetJournal" not in text
    result.transaction_error.message = (
        "the undo memory of this session is full, even for an undo: it holds 625.1 MB and this undo would "
        "add about 3.3 MB; the limit is 600.0 MB, and an undo may go up to 750.0 MB; nothing was changed"
    )
    _, undo_text = answers.refusal(result)
    assert undo_text.startswith(
        "nothing changed: perfboard's undo memory for this board is full, even for an undo"
    )
    assert answers.JOURNAL_FULL_UNDO not in undo_text
    assert undo_text.endswith("The board file the user opened is unchanged.")
    result.transaction_error.message = "the journal has reached its limit of 20000 entries"
    result.transaction_error.hint = "save the journal (GetJournal) and open a new session"
    _, cap_text = answers.refusal(result)
    assert cap_text.startswith(
        "nothing changed: perfboard's history for this board is full (the journal has reached its limit of "
        "20000 entries); undo is refused too"
    )
    assert answers.JOURNAL_FULL_UNDO not in cap_text
    assert "save_board" in cap_text and "GetJournal" not in cap_text


def test_a_change_warns_when_an_undo_is_not_exact() -> None:
    result = pb.ApplyResult(committed=True, new_revision=4, nets_not_restored=2)
    text = answers.change_summary(result, "undid 1 change(s)")
    assert text.startswith("revision 4: undid 1 change(s); unrouted 0")
    assert "warning: 2 nets KiCad changed could not be put back exactly" in text
    assert answers.names([f"R{i}" for i in range(20)]) == "20 parts"
    assert answers.names(["R1", "C2"]) == "R1, C2"


def test_drc_lists_errors_first_and_says_when_kicad_stopped_counting() -> None:
    report = pb.CheckReport(errors=2, warnings=1, capped_types=["clearance"])
    for kind, severity in (
        ("silk_overlap", pb.Finding.SEVERITY_WARNING),
        ("clearance", pb.Finding.SEVERITY_ERROR),
    ):
        finding = report.findings.add(type=kind, severity=severity, message=f"a {kind}")
        finding.location.x_nm = 1_500_000
    report.findings.add(type="clearance", severity=pb.Finding.SEVERITY_ERROR).items.add(refdes="R1")
    report.counts.add(type="clearance", errors=2)
    report.counts.add(type="silk_overlap", warnings=1)
    lines = answers.drc_summary(report, max_findings=1).splitlines()
    assert lines[0] == "DRC: 2 errors, 1 warnings"
    assert lines[1] == "- clearance: 2 or more (error)"
    assert lines[2] == "- silk_overlap: 1 (warning)"
    assert lines[4] == answers.all_track_errors_line({"clearance"})[0]  # B471
    assert lines[5].startswith("* clearance at (1.5, 0) mm on F.Cu (top copper): a clearance")
    assert lines[6] == "  ... at least 1 more clearance error"  # KiCad stopped counting: no exact number
    assert lines[7].startswith("* silk_overlap (warning) at (1.5, 0) mm on F.Cu (top copper): a silk_overlap")
    assert lines[8] == (
        "to see more: check_drc with a larger max_findings (how many of each type to list; one answer holds "
        "4 KB); a picture with drc marks rings the errors (not the warnings)"
    )


def test_drc_counts_come_from_the_engine_when_the_list_is_short() -> None:
    report = pb.CheckReport(errors=300)
    report.counts.add(type="shorting_items", errors=300)
    report.findings.add(type="shorting_items", severity=pb.Finding.SEVERITY_ERROR, message="a short")
    lines = answers.drc_summary(report, max_findings=1).splitlines()
    assert lines[1] == "- shorting_items: 300 (error)"
    assert lines[-2] == "  ... 299 more shorting_items errors"
    assert lines[-1].startswith("to see more: check_drc with a larger max_findings")


def test_drc_says_when_the_copper_fills_are_from_before_the_moves() -> None:
    report = pb.CheckReport()
    assert "copper fills" not in answers.drc_summary(report, max_findings=5)
    # M5-T9: the engine says how old the pours are.
    report.pours.CopyFrom(pb.PourAge(has_pours=True, stale=True, stale_since_revision=3))
    stale = answers.drc_summary(report, max_findings=5).splitlines()
    assert stale[1].startswith("note: the copper fills are from before your moves (stale since revision 3")
    assert stale[1].endswith("refill_zones refills them")


def test_a_refill_says_how_many_pours_how_long_and_how_old_they_were() -> None:
    """M5-T10: refill_zones' answer: the pours, the time, their age before, the copper counts before and
    after, and that only a full check_drc looks at the pours' findings."""
    result = pb.ApplyResult(new_revision=5, committed=True)
    result.metrics.CopyFrom(pb.DesignMetrics(unrouted_connections=38))
    result.pours.CopyFrom(pb.PourAge(has_pours=True, filled_at_revision=5))
    result.refill.CopyFrom(
        pb.RefillReport(
            revision=5,
            zones=37,
            zone_layers=40,
            zone_layers_changed=12,
            pours_before=pb.PourAge(has_pours=True, stale=True, stale_since_revision=2),
            metrics_before=pb.DesignMetrics(unrouted_connections=40),
            duration_us=820_000,
        )
    )
    lines = answers.refill_summary(result).splitlines()
    assert lines[0] == (
        "revision 5: refilled 37 copper pour(s) in 0.82 s: 12 pour layer(s) changed; they were stale since "
        "revision 2, now fresh"
    )
    assert lines[1].startswith("before: unrouted 40,")
    assert lines[2].startswith("after: unrouted 38,")
    assert "run check_drc with no parts" in lines[3]
    result.refill.zones = 0
    assert answers.refill_summary(result) == "revision 5: the board has no copper pour; nothing was filled"


def test_a_finding_names_its_parts_and_nets() -> None:
    """M5-T5 (B249): a solder mask bridge names the mask opening and both copper items; the opening has no
    part and no net, so only the copper shows."""
    report = pb.CheckReport(errors=1)
    report.counts.add(type="solder_mask_bridge", errors=1)
    bridge = report.findings.add(
        type="solder_mask_bridge",
        severity=pb.Finding.SEVERITY_ERROR,
        message="Front solder mask aperture bridges items with different nets",
    )
    bridge.items.add(uuid="aperture")
    bridge.items.add(refdes="U5")
    bridge.items.add(uuid="a-track")
    bridge.nets.extend(["", "VBUS", "GND"])
    lines = answers.drc_summary(report, max_findings=1).splitlines()
    assert lines[-1].startswith(
        "* solder_mask_bridge at (0, 0) mm on F.Cu (top copper) [U5 on VBUS, net GND]: Front solder mask"
    )
    older = pb.Finding(type="clearance")  # an engine before M5-T5 gives no nets
    older.items.add(refdes="R1")
    assert answers.finding_items(older) == "R1"
    many = pb.Finding(type="connection_width")  # such a finding can name many items
    for index in range(30):
        many.items.add(uuid=f"track-{index}")
        many.nets.append(f"N{index % 12}")
    assert answers.finding_items(many) == ", ".join(f"net N{i}" for i in range(8)) + " (+4 more)"


def test_a_finding_says_what_kind_of_item_each_is() -> None:
    """B723: with the engine's drc_items each item reads by its kind: a pour from a track, a reference text
    from its part, a locked track, a pour whose fill waits for a refill; the board edge, which has no part and
    no net, shows too."""
    finding = pb.Finding(
        type="unconnected_items", severity=pb.Finding.SEVERITY_ERROR, message="Missing connection"
    )
    finding.items.add(refdes="IC3")
    finding.items.add(uuid="zone-1")
    finding.items.add(uuid="track-1")
    finding.items.add(refdes="IC5")
    finding.items.add(uuid="edge-1")
    finding.items.add(refdes="R3")
    finding.nets.extend(["GND", "GND", "+12V", "", "", ""])
    finding.drc_items.add(kind=pb.DrcItem.KIND_PAD, description="Pad 4 [GND] of IC3 on B.Cu")
    finding.drc_items.add(
        kind=pb.DrcItem.KIND_ZONE, description="Zone [GND] on F.Cu and B.Cu, priority 1", fill_pending=True
    )
    finding.drc_items.add(kind=pb.DrcItem.KIND_TRACK, locked=True)
    finding.drc_items.add(kind=pb.DrcItem.KIND_REFERENCE_TEXT, description="Reference field of IC5")
    finding.drc_items.add(kind=pb.DrcItem.KIND_BOARD_EDGE, description="Segment on Edge.Cuts")
    finding.drc_items.add(kind=pb.DrcItem.KIND_FOOTPRINT, description="Footprint R3")
    assert answers.finding_items(finding) == (
        "pad of IC3 [GND], zone [GND] (old fill), locked track [+12V], reference text of IC5, board edge, R3"
    )
    assert answers.finding_items(finding, with_ids=True).startswith(
        "pad of IC3 [GND], zone [GND] (old fill) (item zone-1), locked track [+12V] (item track-1)"
    )
    report = pb.CheckReport(errors=1)
    report.counts.add(type="unconnected_items", errors=1)
    report.findings.append(finding)
    assert "[pad of IC3 [GND], zone [GND] (old fill), locked track [+12V]," in answers.drc_summary(report, 1)


def test_a_locked_part_says_locked_like_other_locked_items() -> None:
    """B848: a part named for itself says its lock as a track or a pad does."""
    finding = pb.Finding(type="courtyards_overlap", severity=pb.Finding.SEVERITY_ERROR)
    finding.items.add(refdes="U5")
    finding.items.add(refdes="U6")
    finding.items.add(refdes="U7")
    finding.nets.extend(["", "", "GND"])
    finding.drc_items.add(kind=pb.DrcItem.KIND_FOOTPRINT, locked=True)
    finding.drc_items.add(kind=pb.DrcItem.KIND_FOOTPRINT)
    finding.drc_items.add(kind=pb.DrcItem.KIND_PAD, locked=True)
    assert answers.finding_items(finding) == "locked U5, U6, locked pad of U7 [GND]"


def test_findings_the_board_excludes_are_counted_apart() -> None:
    report = pb.CheckReport(errors=1)
    report.counts.add(type="clearance", errors=1)
    report.excluded_counts.add(type="courtyards_overlap", errors=2)
    report.excluded_counts.add(type="via_dangling", warnings=3)
    lines = answers.drc_summary(report, max_findings=0).splitlines()
    assert lines[0] == "DRC: 1 errors, 0 warnings"
    assert lines[3] == (
        "excluded by the board's own project (the designer's choice, not counted above): "
        "courtyards_overlap 2, via_dangling 3"
    )


def test_parts_not_checked_against_their_library_are_named_by_library() -> None:
    report = pb.CheckReport(warnings=1)
    report.counts.add(type="lib_footprint_mismatch", warnings=1)
    report.libraries_not_checked.add(
        library="easyeda2kicad", reason="not in the project's library table", parts=196
    )
    report.libraries_not_checked.add(
        library="TestPoint", reason="not in the project's library table", parts=5
    )
    lines = answers.drc_summary(report, max_findings=0).splitlines()
    assert lines[1] == "- lib_footprint_mismatch: 1 (warning)"
    assert lines[2] == (
        "parts not compared with their footprint library (not findings, not counted above): "
        "easyeda2kicad 196 (not in the project's library table), "
        "TestPoint 5 (not in the project's library table)"
    )


def test_a_scoped_drc_says_plainly_what_it_did_not_check() -> None:
    """M5-T8b: a check of some parts says so first, then what it left out by reason (the rare reasons in
    full), the pours, and that 0 errors there is not a clean board: before any finding, so a cut keeps it."""
    report = pb.CheckReport(scope=pb.CHECK_SCOPE_ITEMS, pour_findings_not_checked=True)
    report.scope_parts.extend(["U5"])
    report.checked_types.extend(["clearance", "courtyards_overlap"])
    for index in range(15):
        report.types_not_checked.add(
            type=f"type_{index:02}", reason=pb.NOT_CHECKED_REASON_FULL_DRC_ONLY, why="..."
        )
    report.types_not_checked.add(type="isolated_copper", reason=pb.NOT_CHECKED_REASON_PENDING_REFILL)
    report.types_not_checked.add(type="copper_edge_clearance", reason=pb.NOT_CHECKED_REASON_BOARD_EDGE)
    report.types_not_checked.add(type="silk_overlap", reason=pb.NOT_CHECKED_REASON_BOARD_EDGE)
    lines = answers.drc_summary(report, max_findings=5).splitlines()
    assert lines[0] == (
        "DRC of U5 only (a quick check of these parts, NOT the whole board): 0 errors, 0 warnings"
    )
    assert lines[1].startswith("NOT checked here (18 of 20 types;")
    assert lines[2].startswith("- 15 types, only a full DRC checks them: type_00, type_01")
    assert lines[2].endswith("(+3 more)")
    assert lines[3] == "- 1 type, about copper pour fills: a full DRC checks them: isolated_copper"
    assert lines[4] == (
        "- 2 types, a part here carries a board edge, whose findings reach far parts: "
        "copper_edge_clearance, silk_overlap"
    )
    assert lines[5] == "- findings with copper pours (zone fills): a full DRC checks them"
    assert lines[6].startswith("so 0 errors here is not a clean board")


def test_a_scoped_drc_that_checked_nothing_says_so_and_names_the_boards_own_turned_off_types() -> None:
    report = pb.CheckReport(scope=pb.CHECK_SCOPE_ITEMS, pour_findings_not_checked=True)
    report.scope_parts.extend(["R1"])
    report.types_not_checked.add(type="clearance", reason=pb.NOT_CHECKED_REASON_FROM_TO_RULE)
    report.disabled_rules.extend(["footprint_filters_mismatch"])
    lines = answers.drc_summary(report, max_findings=5).splitlines()
    assert lines[0].endswith(
        "NOT the whole board): nothing was checked on this board: run check_drc with no parts"
    )
    assert lines[1].startswith("NOT checked here (2 of 2 types;")
    assert "- 1 type the board itself turns off: footprint_filters_mismatch" in lines


def test_a_full_drc_names_the_schematic_types_no_drc_checks() -> None:
    report = pb.CheckReport(scope=pb.CHECK_SCOPE_FULL)
    report.types_not_checked.add(type="net_conflict", reason=pb.NOT_CHECKED_REASON_NEEDS_SCHEMATIC)
    lines = answers.drc_summary(report, max_findings=5).splitlines()
    assert lines[1] == (
        "not checked (1 type that compares the board with its schematic; perfboard reads no schematic, and a "
        "folder perfboard saves holds none, so KiCad can't run them there either): net_conflict"
    )


def test_each_reason_a_type_is_not_checked_has_words() -> None:
    for reason in (
        pb.NOT_CHECKED_REASON_FULL_DRC_ONLY,
        pb.NOT_CHECKED_REASON_PENDING_REFILL,
        pb.NOT_CHECKED_REASON_BOARD_EDGE,
        pb.NOT_CHECKED_REASON_FROM_TO_RULE,
        pb.NOT_CHECKED_REASON_RULES_UNREADABLE,
        pb.NOT_CHECKED_REASON_NEEDS_SCHEMATIC,
    ):
        report = pb.CheckReport(scope=pb.CHECK_SCOPE_REGION)
        report.checked_types.append("courtyards_overlap")
        report.types_not_checked.add(type="clearance", reason=reason)
        text = answers.drc_summary(report, max_findings=0)
        assert "NOT the whole board" in text
        assert "not checked: clearance" not in text  # every reason has its own words
        assert ": clearance" in text


def test_a_full_drc_lists_no_types_not_checked_and_shows_estimated_overlaps() -> None:
    report = pb.CheckReport(scope=pb.CHECK_SCOPE_FULL, estimated_count=1, warnings=0)
    overlap = report.estimated_findings.add(
        type="estimated_courtyards_overlap", severity=pb.Finding.SEVERITY_WARNING, value=3.75
    )
    overlap.items.add(refdes="C1")
    overlap.items.add(refdes="C2")
    lines = answers.drc_summary(report, max_findings=5).splitlines()
    assert lines[0] == "DRC: 0 errors, 0 warnings"
    assert not any("NOT checked" in line for line in lines)
    assert lines[1] == (
        "estimated, not KiCad rules (a part with no courtyard of its own; warnings, not counted above): "
        "1 courtyard overlaps: C1 / C2 (3.75 mm²)"
    )


def _drc_report(kinds: Sequence[tuple[str, int, int]], item: str = "R1") -> pb.CheckReport:
    """A made-up full DRC report: each (type, errors, warnings), every finding on its own place."""
    report = pb.CheckReport(scope=pb.CHECK_SCOPE_FULL)
    for kind, errors, warnings in kinds:
        report.counts.add(type=kind, errors=errors, warnings=warnings)
        for severity, many in ((pb.Finding.SEVERITY_ERROR, errors), (pb.Finding.SEVERITY_WARNING, warnings)):
            for index in range(many):
                finding = report.findings.add(
                    type=kind, severity=severity, message=f"{kind} message {index}", layer=2
                )
                finding.location.x_nm = 1_000_000 * (index + 1)
                finding.items.add(refdes=item)
                finding.nets.append("GND")
        report.errors += errors
        report.warnings += warnings
    return report


def _whole_lines(text: str, report: pb.CheckReport) -> None:
    """Under the cap, never cut: every finding line is one finding's whole line."""
    assert len(text.encode()) <= answers.MAX_ANSWER_BYTES
    assert "cut to 4 KB" not in text
    whole = {answers.drc_finding_line(finding, ids) for finding in report.findings for ids in (False, True)}
    for line in text.splitlines():
        if line.startswith("* "):
            assert line in whole, line


def test_drc_warnings_come_with_their_places_layers_and_items() -> None:
    """B720: the board after the demo's route (L1-D1): 8 warnings, no error. Each one is listed with its
    place, its layer and what it names, as the report gives them; an item that is no part (a pour, a track:
    the report doesn't say which) is named by its net only, never guessed."""
    report = pb.CheckReport(scope=pb.CHECK_SCOPE_FULL, warnings=8)
    for kind, many in (("silk_over_copper", 4), ("connection_width", 2)):
        report.counts.add(type=kind, warnings=many)
    report.counts.add(type="nonmirrored_text_on_back_layer", warnings=1)
    report.counts.add(type="silk_edge_clearance", warnings=1)
    for index, part in enumerate(("IC5", "IC4", "IC2", "IC3")):
        silk = report.findings.add(
            type="silk_over_copper",
            severity=pb.Finding.SEVERITY_WARNING,
            message="Silkscreen clipped by solder mask",
            layer=5,
        )
        silk.location.x_nm, silk.location.y_nm = 98_359_000 + index * 22_000_000, 84_100_000
        silk.items.add(refdes=part)
        silk.nets.append("")
    for _ in range(2):
        narrow = report.findings.add(
            type="connection_width",
            severity=pb.Finding.SEVERITY_WARNING,
            message="Copper connection too narrow (board setup constraints minimum connection width "
            "0.3000 mm; actual 0.2517 mm)",
            layer=2,
        )
        narrow.location.x_nm, narrow.location.y_nm = 199_460_000, 154_660_000
        narrow.items.add(uuid="a-zone")
        narrow.nets.append("GND")
    back = report.findings.add(
        type="nonmirrored_text_on_back_layer",
        severity=pb.Finding.SEVERITY_WARNING,
        message="Non-Mirrored text",
    )
    back.layer = 7
    back.items.add(refdes="R3")
    back.nets.append("")
    edge = report.findings.add(
        type="silk_edge_clearance",
        severity=pb.Finding.SEVERITY_WARNING,
        message="Silkscreen clipped by board edge",
    )
    edge.layer = -1
    edge.items.add(uuid="an-edge")
    edge.items.add(refdes="J9")
    edge.nets.extend(["", ""])
    text = answers.drc_summary(report, max_findings=15)
    _whole_lines(text, report)
    lines = text.splitlines()
    assert lines[:5] == [
        "DRC: 0 errors, 8 warnings",
        "- silk_over_copper: 4 (warning)",
        "- connection_width: 2 (warning)",
        "- nonmirrored_text_on_back_layer: 1 (warning)",
        "- silk_edge_clearance: 1 (warning)",
    ]
    assert lines[5] == (
        "* silk_over_copper (warning) at (98.359, 84.1) mm on F.Silkscreen (top silkscreen) [IC5]: "
        "Silkscreen clipped by solder mask"
    )
    assert lines[9] == (
        "* connection_width (warning) at (199.46, 154.66) mm on B.Cu (bottom copper) [net GND]: Copper "
        "connection too narrow (board setup constraints minimum connection width 0.3000 mm; actual 0.2517 mm)"
    )
    assert lines[11].startswith("* nonmirrored_text_on_back_layer (warning) at (0, 0) mm on B.Silkscreen")
    assert lines[12] == (
        "* silk_edge_clearance (warning) at (0, 0) mm [J9]: Silkscreen clipped by board edge"
    )  # not about one layer
    assert len(lines) == 13  # every one listed: no "more", no hint


def test_two_findings_that_read_the_same_name_their_items_ids() -> None:
    """B471: multichannel as it ships (L1-D2, turn 1): C38's GND pad is too close to two track segments of
    net IN- that meet near its corner (both gaps 0.2296 mm, one place). KiCad reports one finding per pair, so
    two findings; named by net only, the two lines read the same, as if one were printed twice. Now each names
    its track's ID; a finding whose line is unique keeps the short form."""
    report = pb.CheckReport(scope=pb.CHECK_SCOPE_FULL, errors=3)
    report.counts.add(type="clearance", errors=3)
    message = "Clearance violation (board minimum clearance 0.3000 mm; actual 0.2296 mm)"
    for track in ("514ea747-a87c-4c1b-b13f-9bc09cdb41c3", "5d5e3e33-529d-4437-a2f8-7a6e454e480d"):
        finding = report.findings.add(
            type="clearance", severity=pb.Finding.SEVERITY_ERROR, message=message, layer=2
        )
        finding.location.x_nm, finding.location.y_nm = 105_500_000, 114_875_000
        finding.items.add(uuid=track)
        finding.items.add(refdes="C38")
        finding.nets.extend(["Net-(IC5B-IN-)", "GND"])
    alone = report.findings.add(
        type="clearance", severity=pb.Finding.SEVERITY_ERROR, message=message, layer=2
    )
    alone.items.add(uuid="d71ff7ac-0000")
    alone.items.add(refdes="RV14")
    alone.nets.extend(["Net-(IC5B-IN-)", "Net-(C35-Pad1)"])
    text = answers.drc_summary(report, max_findings=5)
    _whole_lines(text, report)
    listed = [line for line in text.splitlines() if line.startswith("* ")]
    start = "* clearance at (105.5, 114.875) mm on B.Cu (bottom copper) [net Net-(IC5B-IN-) (item "
    assert listed[:2] == [
        f"{start}514ea747), C38 on GND]: {message}",
        f"{start}5d5e3e33), C38 on GND]: {message}",
    ]
    assert listed[2] == (
        "* clearance at (0, 0) mm on B.Cu (bottom copper) "
        f"[net Net-(IC5B-IN-), RV14 on Net-(C35-Pad1)]: {message}"
    )
    # IDs only where they tell lines apart: the same item twice keeps the short form.
    assert answers.same_text_indexes(["a", "a", "b"], ["a 1", "a 2", "b"]) == {0, 1}
    assert answers.same_text_indexes(["a", "a"], ["a 1", "a 1"]) == set()


def test_drc_says_once_why_kicads_default_may_show_fewer_track_findings() -> None:
    """B471: the engine lists every finding of each track; KiCad's default stops at a track's first (on
    multichannel as it ships: 24 clearance errors here, 12 in KiCad 9.0.9). The answer says so once, naming
    the types it touches that the report counts; never on a board without them."""
    line = (
        "(clearance, solder_mask_bridge: perfboard lists every finding for each track, as KiCad does with "
        '"Report all errors for each track" ticked (kicad-cli pcb drc --all-track-errors); KiCad\'s default '
        "stops at the first finding of each track, so it may show fewer)"
    )
    report = _drc_report([("clearance", 24, 0), ("solder_mask_bridge", 1, 0), ("silk_over_copper", 0, 4)])
    text = answers.drc_summary(report, max_findings=2)
    assert text.count("perfboard lists every finding for each track") == 1
    lines = text.splitlines()
    assert lines[1:5] == [
        "- clearance: 24 (error)",
        "- solder_mask_bridge: 1 (error)",
        "- silk_over_copper: 4 (warning)",
        line,
    ]
    unlisted = answers.drc_summary(report, max_findings=0).splitlines()
    assert unlisted.count(line) == 1  # also when no finding is listed: the counts decide
    scoped = _drc_report([("hole_clearance", 2, 0)])  # a quick check of one part asks KiCad the same way
    scoped.scope = pb.CHECK_SCOPE_ITEMS
    scoped.scope_parts.append("R1")
    scoped.checked_types.append("hole_clearance")
    scoped_text = answers.drc_summary(scoped, max_findings=5)
    assert scoped_text.startswith("DRC of R1 only")
    assert scoped_text.count("(hole_clearance: perfboard lists every finding for each track") == 1
    warned = answers.drc_summary(_drc_report([("copper_edge_clearance", 0, 3)]), max_findings=5)
    assert warned.count("(copper_edge_clearance: perfboard lists every finding for each track") == 1
    clean = answers.drc_summary(_drc_report([("silk_over_copper", 0, 4)]), max_findings=5)
    assert "each track" not in clean
    assert "each track" not in answers.drc_summary(pb.CheckReport(scope=pb.CHECK_SCOPE_FULL), max_findings=5)
    kicad_types = {
        "clearance",
        "copper_edge_clearance",
        "hole_clearance",
        "shorting_items",
        "solder_mask_bridge",
        "tracks_crossing",
    }
    assert kicad_types == answers.TRACK_LIMITED_TYPES


def test_drc_lists_the_first_of_every_kind_errors_first_within_4_kb() -> None:
    """B720: many kinds: the first of each kind before the second of any, errors' kinds before warnings';
    every kind says how many more; whole lines only."""
    kinds = [(f"error_kind_{i:02}", 5, 0) for i in range(12)] + [
        (f"warning_kind_{i:02}", 0, 5) for i in range(8)
    ]
    report = _drc_report(kinds)
    text = answers.drc_summary(report, max_findings=15)
    _whole_lines(text, report)
    listed = [line.split(" ")[1] for line in text.splitlines() if line.startswith("* ")]
    assert set(listed) == {kind for kind, _, _ in kinds}  # the first of each one
    errors_end = max(i for i, kind in enumerate(listed) if kind.startswith("error"))
    assert all(kind.startswith("error") for kind in listed[: errors_end + 1])
    assert all(kind.startswith("warning") for kind in listed[errors_end + 1 :])
    for kind, errors, warnings in kinds:
        shown = listed.count(kind)
        more = errors + warnings - shown
        level = "error" if errors else "warning"
        if more:
            assert f"  ... {more} more {kind} {level}{'s' if more > 1 else ''}" in text
    assert text.splitlines()[-1].startswith("to see more: the answer is full (4 KB): check_drc with parts")


def test_drc_one_kind_of_200_leaves_room_for_the_others() -> None:
    """B720: 200 clearance errors (the engine sends max_findings of them) never push out the one warning."""
    report = _drc_report([("clearance", 200, 0), ("connection_width", 0, 1)])
    del report.findings[1000:]  # as the engine keeps max_findings_per_type
    text = answers.drc_summary(report, max_findings=1000)
    _whole_lines(text, report)
    assert "* connection_width (warning) at (1, 0) mm on B.Cu (bottom copper) [R1 on GND]" in text
    shown = text.count("* clearance at")
    assert 10 < shown < 200
    assert f"  ... {200 - shown} more clearance errors" in text
    few = answers.drc_summary(report, max_findings=3)
    assert few.count("* clearance at") == 3 and "  ... 197 more clearance errors" in few
    assert "to see more: check_drc with a larger max_findings" in few


def test_drc_long_item_names_never_break_the_cap_or_a_line() -> None:
    report = _drc_report([("clearance", 40, 0), ("silk_overlap", 0, 40)], item="R" * 700)
    finding = report.findings[0]
    for index in range(10):
        finding.items.add(refdes=f"U{index}" + "x" * 100)
        finding.nets.append("N" * 100)
    text = answers.drc_summary(report, max_findings=40)
    _whole_lines(text, report)
    for line in text.splitlines():
        if line.startswith("* "):
            assert len(line.encode()) <= answers.MAX_FINDING_LINE
            assert "names too long to list" in line
    assert "silk_overlap (warning)" in text


def test_drc_lists_findings_with_counts_and_scope_lines_kept() -> None:
    """Nothing today's answer has is lost: a scoped check keeps its NOT-checked lines first, then the pours'
    age, then the counts, then the findings."""
    report = _drc_report([("clearance", 3, 0), ("silk_overlap", 0, 2)])
    report.scope = pb.CHECK_SCOPE_ITEMS
    report.scope_parts.append("R1")
    report.checked_types.append("clearance")
    report.types_not_checked.add(type="isolated_copper", reason=pb.NOT_CHECKED_REASON_PENDING_REFILL)
    report.pour_findings_not_checked = True
    report.pours.CopyFrom(pb.PourAge(has_pours=True, stale=True, stale_since_revision=2))
    lines = answers.drc_summary(report, max_findings=15).splitlines()
    assert lines[0].startswith("DRC of R1 only")
    assert lines[1].startswith("NOT checked here")
    assert lines[4].startswith("so 0 errors here is not a clean board")
    assert lines[5].startswith("note: the copper fills are from before your moves")
    assert lines[6:8] == ["- clearance: 3 (error)", "- silk_overlap: 2 (warning)"]
    assert lines[8].startswith("(clearance: perfboard lists every finding for each track")  # B471
    assert [line.split(" ")[1] for line in lines[9:]] == ["clearance"] * 3 + ["silk_overlap"] * 2


def test_drc_a_capped_kind_says_at_least_how_many_more() -> None:
    """A type KiCad stopped counting (capped_types) has no exact total: "at least N more"."""
    report = _drc_report([("clearance", 3, 0)])
    report.counts[0].errors = 499
    report.errors = 499
    report.capped_types.append("clearance")
    lines = answers.drc_summary(report, max_findings=2).splitlines()
    assert "- clearance: 499 or more (error)" in lines
    assert "  ... at least 497 more clearance errors" in lines
    report.capped_types.pop()
    assert "  ... 497 more clearance errors" in answers.drc_summary(report, max_findings=2)


def test_drc_60_kinds_stay_whole_and_under_4_kb() -> None:
    """Many kinds: a kind with none shown gets no "more" line (its count line says how many); the answer
    stays under the cap and no line is cut."""
    kinds = [(f"error_kind_{i:02}", 3, 0) for i in range(40)] + [
        (f"warning_kind_{i:02}", 0, 3) for i in range(20)
    ]
    report = _drc_report(kinds)
    text = answers.drc_summary(report, max_findings=15)
    _whole_lines(text, report)
    shown = {line.split(" ")[1] for line in text.splitlines() if line.startswith("* ")}
    assert shown  # some room is left after the 60 count lines
    for kind, _, _ in kinds:
        if kind not in shown:
            assert f" more {kind} " not in text
    for line in text.splitlines():
        assert line.startswith(("DRC:", "- ", "* ", "  ... ", "to see more: ")), line


def test_drc_info_findings_are_not_called_warnings() -> None:
    report = pb.CheckReport()
    report.findings.add(type="some_note", severity=pb.Finding.SEVERITY_INFO, message="a note", layer=-1)
    text = answers.drc_summary(report, max_findings=5)
    assert text.splitlines()[-1] == "* some_note (info) at (0, 0) mm: a note"


def test_drc_keeps_no_room_for_a_hint_that_does_not_come() -> None:
    """When every finding fits only without the hint's room, all are listed and no hint comes."""
    report = _drc_report([("clearance", 60, 0)])
    head = answers.drc_summary(report, max_findings=0).splitlines()[:3]  # with B471's line
    room = answers.MAX_ANSWER_BYTES - len("\n".join(head).encode()) - 1
    sizes = [len(answers.drc_finding_line(f).encode()) + 1 for f in report.findings]
    count = 0
    while sum(sizes[: count + 1]) <= room:
        count += 1
    del report.findings[count:]
    report.counts[0].errors = report.errors = count
    hint = "to see more: the answer is full (4 KB): check_drc with parts lists the findings"
    assert room - sum(sizes[:count]) < len(hint)  # the hint's room would push the last one out
    text = answers.drc_summary(report, max_findings=100)
    assert text.count("* clearance at") == count and "to see more" not in text


def test_drc_layers_have_plain_words() -> None:
    assert answers.layer_words(0) == "F.Cu (top copper)"
    assert answers.layer_words(4) == "In1.Cu (inner copper 1)"
    assert answers.layer_words(25) == "Edge.Cuts (the board edge)"
    assert answers.layer_words(-1) == ""
    assert answers.layer_words(99) == "layer 99"


def test_the_plain_tools_are_never_pointed_at_tools_they_lack() -> None:
    report = pb.CheckReport(errors=3)
    for _ in range(3):
        report.findings.add(type="clearance", severity=pb.Finding.SEVERITY_ERROR)
    report.pours.CopyFrom(pb.PourAge(has_pours=True, stale=True, stale_since_revision=1))
    plain = answers.drc_summary(report, max_findings=1, full_tools=False)
    assert "route_board" not in plain and "picture" not in plain
    assert plain.endswith(
        "  ... 2 more clearance errors\nto see more: check_drc with a larger max_findings (how many of each "
        "type to list; one answer holds 4 KB)"
    )


def test_patterns_name_parts_and_a_pattern_that_finds_none_names_the_closest() -> None:
    parts = ["C1", "J1", "J5", "J10", "RV1", "RV12", "R34"]
    assert answers.matching_parts("RV*", parts) == ["RV1", "RV12"]
    assert answers.matching_parts("J?", parts) == ["J1", "J5"]
    with pytest.raises(ValueError, match=r"no part matches 'RX\*'; closest names: .*R34"):
        answers.matching_parts("RX*", parts)
    assert answers.is_pattern("R*") and not answers.is_pattern("net:GND")


def test_a_long_part_list_comes_in_the_short_form_and_says_what_it_left_out() -> None:
    def view(count: int) -> dict[str, object]:
        footprints = [{"ref": f"R{i}", "at": [100.125, 50.5], "rot": 90, "bot": True} for i in range(count)]
        footprints[0] = {"ref": "R0", "name": "R0@1a2b3c4d", "at": [1, 2]}
        return {"footprints": footprints, "more": 3}

    whole = answers.short_parts("100 footprints in the region", view(100))
    assert len(whole.encode()) <= answers.MAX_ANSWER_BYTES
    summary, body = whole.split("\n", 1)
    assert summary.startswith("100 footprints in the region; short form to fit 4 KB")
    assert summary.endswith("3 more past max_items: ask with a larger max_items or region_mm")
    assert body.startswith(f'{{"columns":"{answers.SHORT_COLUMNS}","parts":[["R0@1a2b3c4d",1,2,0,"T"],')
    assert '["R1",100.125,50.5,90,"B"]' in body
    assert body.endswith('"more":3}')
    cut = answers.short_parts("400 footprints in the region", view(400))
    assert len(cut.encode()) <= answers.MAX_ANSWER_BYTES
    shown = int(cut.split("the first ", 1)[1].split(" ", 1)[0])
    assert 100 < shown < 400
    assert cut.endswith(f'"more":{400 - shown + 3}}}')
    assert "ask with region_mm, names or a pattern (RV*) for the rest" in cut


def placement(
    search_ms: float = 0.0, fixed: Sequence[pb.FixedPart] = (), illegal_fixed_parts: Sequence[str] = ()
) -> pb.JobDone:
    done = pb.JobDone(summary="placed 3 parts")
    done.apply_result.CopyFrom(pb.ApplyResult(committed=True, new_revision=1))
    done.apply_result.metrics.routed_length_nm = 210_998_000
    report = pb.PlacementReport(legal=True, repeatable=True, parts=30, movable=3, search_ms=search_ms)
    report.fixed.extend(fixed)
    report.illegal_fixed_parts.extend(illegal_fixed_parts)
    done.placement_report.CopyFrom(report)
    return done


def test_a_placement_says_its_time_and_names_what_it_kept_and_what_breaks_a_rule() -> None:
    fixed = [pb.FixedPart(part=f"J{i}", reason="a connector") for i in range(25)]
    fixed.append(pb.FixedPart(part="P4", reason="in the job's fixed list"))
    done = placement(search_ms=3508, fixed=fixed, illegal_fixed_parts=["P4"])
    lines = answers.placement_summary(done, 120, old_tracks=False).splitlines()
    assert "search 3.5 s of the 120 s limit" in lines
    kept = next(line for line in lines if "kept in place" in line)
    assert kept.startswith("3 of 30 parts could move; kept in place: a connector (25): J0, J1,")
    assert kept.endswith("J19 (+5 more); in the job's fixed list (1)")  # 20 names in all
    assert "fixed parts already breaking a rule (left as they are): P4" in lines
    assert not any("tracks were made" in line for line in lines)
    slow = placement(search_ms=120_000)
    slow.placement_report.repeatable = False
    assert "120 s limit: stopped by the limit, so not repeatable" in answers.placement_summary(
        slow, 120, False
    )


def test_a_placement_keeps_its_gap_and_tells_parts_only_closer_than_it_from_the_rest() -> None:
    assert answers.gap_to_nm(answers.DEFAULT_GAP_MM) == 0  # none by default (D1c decision 9)
    assert answers.gap_to_nm(1) == 1_000_000 and answers.gap_to_nm(10) == 10_000_000
    for bad in (-0.001, 10.001, math.nan):
        with pytest.raises(ValueError, match="gap_mm must be 0"):
            answers.gap_to_nm(bad)
    done = placement(illegal_fixed_parts=["J1", "P4", "U2"])
    report = done.placement_report
    report.gap_only_parts.extend(["J1", "U2"])
    report.before.overlap_pairs, report.before.gap_pairs = 7, 5
    report.after.overlap_pairs, report.after.gap_pairs = 2, 2
    lines = answers.placement_summary(done, 60, old_tracks=False, gap_nm=1_000_000).splitlines()
    assert (
        "courtyard overlaps 2 -> 0; 1 mm between parts: pairs closer than that 5 -> 2; parts outside 0 -> 0"
        in lines[2]
    )
    assert "fixed parts already breaking a rule (left as they are): P4" in lines
    assert "fixed parts already closer than the gap (left as they are): J1, U2" in lines
    assert "between parts" not in answers.placement_summary(placement(), 60, old_tracks=False)
    refused = placement(illegal_fixed_parts=["J1"])
    refused.apply_result.CopyFrom(
        pb.ApplyResult(
            transaction_error=pb.ErrorInfo(code="PLACEMENT_NOT_LEGAL", message="no seed", hint="more")
        )
    )
    refused.placement_report.illegal_parts.extend(["R1", "R2"])
    refused.placement_report.gap_only_parts.extend(["R2", "J1"])
    code, text = answers.placement_refusal(refused, 60)
    assert code == "PLACEMENT_NOT_LEGAL"
    assert (
        "\nbreaking a rule: R1\ncloser than the gap: R2\nfixed parts already closer than the gap: J1\n"
        in text
    )


def test_a_placement_on_a_routed_board_says_the_next_route_starts_empty() -> None:
    text = answers.placement_summary(placement(), 60, old_tracks=True)
    assert text.endswith(
        "the board's 210.998 mm of tracks were made for the old places: route_board (auto) now starts from "
        "an empty board"
    )


def test_a_route_says_what_it_did_to_the_board_copper() -> None:
    done = pb.JobDone(summary="routed")
    done.apply_result.CopyFrom(pb.ApplyResult(committed=True, new_revision=4))
    done.route_report.CopyFrom(pb.RouteReport(created_items=958, removed_items=959, session_items_skipped=2))
    text = answers.route_summary(
        done, answers.existing_tracks("rip_up", parts_moved=False, router="freerouting"), []
    )
    assert text.startswith("routed with Freerouting in 0.0 s: ")
    loom = pb.JobDone(summary="routed")
    loom.apply_result.CopyFrom(pb.ApplyResult(committed=True, new_revision=4))
    loom.route_report.CopyFrom(
        pb.RouteReport(
            router="loom 0.2",
            router_ms=6612.0,
            rules_left_to_drc=["no_vias_inside_u1"],
            nets_not_tried=["GND", "VCC"],
        )
    )
    drawn = answers.route_summary(loom, answers.existing_tracks("auto", False, "loom"), [])
    assert drawn.startswith("routed with perfboard's in-house router in 6.6 s: ")
    assert (
        "board rules the router can't read (they name a place), left to check_drc: no_vias_inside_u1" in drawn
    )
    assert (
        "nets the board's layer rules or the job's layers leave no way, not tried: GND, VCC"
        in drawn.splitlines()
    )
    assert "time limit" not in drawn  # M7-T12b: said only when a limit may have fired
    assert "passes short" not in drawn  # M7-T12g: said only when it happened
    loom.route_report.may_have_hit_time_limit = True
    fired = answers.route_summary(loom, answers.existing_tracks("auto", False, "loom"), [])
    assert (
        "a call into KiCad's router ran as long as its time limit: the same job may give another route"
        in fired.splitlines()
    )
    loom.route_report.rip_up_cut_short = True
    cut = answers.route_summary(loom, answers.existing_tracks("auto", False, "loom"), [])
    assert (
        "the time budget cut the router's passes short: the best drawing so far was taken in; "
        "a larger budget may route more" in cut.splitlines()
    )
    assert (
        "tracks and vias: 958 added, 959 of the board's own replaced, 2 of Freerouting's items KiCad could "
        "not use" in text.splitlines()
    )


def test_a_loom_route_says_loom_s_own_numbers_in_one_line() -> None:
    """M7b-T9: what each stage drew (the fallback only when it tried), what its plan did not draw (not tried
    too), pointed to KiCad's count as what is left (L1-R1, B419), the paths its own check threw away; the
    cross-check when the engine ran it. Freerouting's route has no such line."""
    loom = pb.JobDone(summary="routed")
    loom.apply_result.CopyFrom(pb.ApplyResult(committed=True, new_revision=1))
    counts = pb.LoomCounts(drawn_first_pass=474, drawn_in_passes=17)
    loom.route_report.CopyFrom(pb.RouteReport(router="loom 2.0", loom=counts))

    def lines() -> list[str]:
        return answers.route_summary(loom, answers.existing_tracks("auto", False, "loom"), []).splitlines()

    assert (
        "the router's own count: first pass 474, passes 17; its plan did not draw 0 (KiCad's count above is "
        "what is left); its own check threw away 0 paths" in lines()
    )
    loom.route_report.loom.CopyFrom(
        pb.LoomCounts(
            drawn_first_pass=474,
            drawn_in_passes=17,
            drawn_fallback=1,
            fallback_tries=3,
            failed=2,
            not_tried=5,
            own_check_refused=4,
            no_access=8,
        )
    )
    line = (
        "the router's own count: first pass 474, passes 17, fallback 1 (3 tries); its plan did not draw 7 (2 "
        "tried, 5 not tried; KiCad's count above is what is left); its own check threw away 4 paths; no way "
        "to a pad for 8"
    )
    assert line in lines()
    loom.route_report.loom.cross_check.CopyFrom(pb.LoomCrossCheck(pieces=812, differences=6))
    assert line + "; cross-check 6 of 812 pieces differ" in lines()
    loom.route_report.loom.cross_check.CopyFrom(pb.LoomCrossCheck(error="KiCad | stopped\nthere"))
    assert line + "; cross-check could not run: KiCad / stopped there" in lines()
    freerouting = pb.JobDone(summary="routed")
    freerouting.route_report.CopyFrom(pb.RouteReport(router="freerouting 2.5.0"))
    text = answers.route_summary(freerouting, answers.existing_tracks("auto", False, "freerouting"), [])
    assert "own count" not in text


def _checked_change() -> pb.ApplyResult:
    """A move whose quick DRC (M5-T9) found one new overlap and fixed one clearance, with pours stale."""
    result = pb.ApplyResult(committed=True, new_revision=5)
    result.check.checked = True
    result.check.has_base = True
    result.check.base_revision = 2
    result.check.new_count = 1
    result.check.resolved_count = 1
    result.check.report.scope = pb.CHECK_SCOPE_EDIT
    result.check.report.pour_findings_not_checked = True
    for kind in ("solder_mask_bridge", "copper_sliver"):
        result.check.report.types_not_checked.add(type=kind, reason=pb.NOT_CHECKED_REASON_FULL_DRC_ONLY)
    result.check.report.types_not_checked.add(
        type="starved_thermal", reason=pb.NOT_CHECKED_REASON_PENDING_REFILL
    )
    result.new_findings.add(
        type="courtyards_overlap", message="Courtyards overlap", items=[pb.ItemRef(refdes="C1")], nets=[""]
    )
    result.resolved_findings.add(
        type="clearance", message="Clearance violation", items=[pb.ItemRef(refdes="R2")]
    )
    result.check.unconnected_changes.add(net="GND", before=3, after=4)
    result.check.new_excluded_findings.add(type="courtyards_overlap")
    result.pours.CopyFrom(pb.PourAge(has_pours=True, stale=True, stale_since_revision=4))
    return result


def test_a_checked_change_says_what_it_made_new_and_fixed_and_what_it_did_not_check() -> None:
    lines = answers.change_summary(_checked_change(), "moved C1").splitlines()
    assert (
        lines[1] == "quick DRC of this change: 1 new, 1 fixed, 0 changed (against the full DRC of revision 2)"
    )
    assert lines[2].startswith(
        "NOT checked by this quick check: 2 types (only a full DRC checks them); 1 type"
    )
    assert "findings with copper pours" in lines[2]
    assert lines[2].endswith("Run check_drc with no parts before you finish")
    assert "+ new courtyards_overlap [C1]: Courtyards overlap" in lines
    assert "- fixed clearance [R2]: Clearance violation" in lines
    assert "unconnected items by net: GND 3 -> 4" in lines
    assert any(line.startswith("findings the board's own project excludes") for line in lines)
    assert lines[-1].startswith("note: copper pours are stale since revision 4")


def test_a_change_names_the_ids_of_new_findings_that_read_the_same() -> None:
    """B471: a change's "+ new" list as check_drc's: two new findings about one pad and two track segments of
    one net read the same, so each names its track's ID; a unique line keeps the short form."""
    result = _checked_change()
    result.check.new_count = 3
    message = "Clearance violation (board minimum clearance 0.3000 mm; actual 0.2296 mm)"
    for track in ("514ea747-a87c", "5d5e3e33-529d"):
        result.new_findings.add(
            type="clearance",
            message=message,
            items=[pb.ItemRef(uuid=track), pb.ItemRef(refdes="C38")],
            nets=["IN-", "GND"],
        )
    lines = answers.change_summary(result, "moved C38").splitlines()
    assert "+ new courtyards_overlap [C1]: Courtyards overlap" in lines
    assert f"+ new clearance [net IN- (item 514ea747), C38 on GND]: {message}" in lines
    assert f"+ new clearance [net IN- (item 5d5e3e33), C38 on GND]: {message}" in lines


def test_a_change_with_no_full_drc_yet_says_new_is_not_known() -> None:
    result = _checked_change()
    result.check.has_base = False
    text = answers.change_summary(result, "moved C1", full_tools=False)
    assert "new or fixed isn't known" in text
    assert "NOT checked by this quick check" in text
    assert "route_board" not in text


def test_a_change_not_checked_says_why_and_a_fresh_board_says_nothing_of_pours() -> None:
    result = pb.ApplyResult(committed=True, new_revision=3)
    result.check.why_not_checked = "the undo went back over a route"
    result.pours.CopyFrom(pb.PourAge(has_pours=True, stale=False))
    lines = answers.change_summary(result, "undid 1 change(s)").splitlines()
    assert lines[1] == "not checked: the undo went back over a route"
    assert len(lines) == 2


def test_a_change_with_hundreds_of_new_findings_stays_short_and_keeps_what_it_did_not_check() -> None:
    result = _checked_change()
    del result.new_findings[:]
    for index in range(100):  # the engine sends at most 100, and the exact count
        result.new_findings.add(
            type="silk_overlap",
            message=f"Silkscreen clearance {index} " + "x" * 80,
            items=[pb.ItemRef(refdes="U1")],
        )
    result.check.new_count = 300
    text = answers.change_summary(result, "moved U1")
    lines = text.splitlines()
    assert lines[1].startswith("quick DRC of this change: 300 new")
    assert lines[2].startswith("NOT checked by this quick check")
    assert sum(1 for line in lines if line.startswith("+ new")) == 8
    assert "  ... 292 more" in lines
    assert len(text.encode()) <= answers.MAX_ANSWER_BYTES


def test_a_quick_check_that_left_nothing_out_says_so() -> None:
    report = pb.CheckReport(scope=pb.CHECK_SCOPE_EDIT)
    assert answers._not_checked_note(report).startswith("the quick check looked at every type here")


def test_the_save_folder_is_named_from_the_folder_the_user_gave() -> None:
    """B721, B725: never "boards/", never "your project folder" (it reads as the KiCad project's folder):
    at the top of the folder the user gave, next to the board's own folder, or next to a board at the top."""
    assert answers.in_project_folder("perfboard-out/m-1/", "perfboard-demo/m.kicad_pcb") == (
        "perfboard-out/m-1/, a new folder at the top of the folder you gave perfboard, next to "
        "perfboard-demo/ (not inside it)"
    )
    assert answers.in_project_folder("perfboard-out/mixer-1/", "mixer.kicad_pcb") == (
        "perfboard-out/mixer-1/, a new folder at the top of the folder you gave perfboard, next to "
        "mixer.kicad_pcb"
    )
    assert answers.in_project_folder("perfboard-out/report-1.zip", "", "file") == (
        "perfboard-out/report-1.zip, a new file in perfboard-out/ at the top of the folder you gave perfboard"
    )
    saved = answers.save_summary(1, "a/b.kicad_pcb", "perfboard-out/b-1", [])
    first = saved.splitlines()[0]
    assert first.split(" into ", 1)[1].split("/" + answers.NEW_FOLDER_WORDS, 1)[0] == "perfboard-out/b-1"
