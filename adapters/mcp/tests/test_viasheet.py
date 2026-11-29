"""The via sheet (M7c-T3): the board reader, the trace and journal readers, items 1 to 7, gate GA's causes and
shares, the self-check, the held-out refusal, the VOID case, the make half with a fake engine and a fake
kicad-cli, and a trace with B438's new lines (each via's maker, the final vias and chains) and their check.
No engine. The inputs are tests/via_examples.py's tiny placement, worked out by hand there."""

from __future__ import annotations

import dataclasses
import json
import stat
import sys
from collections import Counter
from pathlib import Path
from typing import Any

import pytest
import via_examples as ex
from kicad_submodule import needs_kicad

from d1demo import routebar, viasheet
from d1demo.boardfile import (
    BoardFileError,
    Box,
    Pad,
    child,
    children,
    parse,
    read_board,
    read_board_file,
    words,
)
from d1demo.boards import BAR_BOARDS
from d1demo.countsheet import Placement, RefusedError
from d1demo.viacount import (
    FALLBACK,
    JOINED,
    LEFT,
    POUR_JOIN,
    REPAIR,
    ConnectionFacts,
    PlacementInput,
    Track,
    ViaSheetError,
    ViaSumError,
    _connection_facts,
    _most_per_pad,
    check_via_sum,
    connection_cause,
    connection_parts,
    count_placement,
    gate_ga,
    net_graph,
    read_drc,
    read_run_output,
    read_trace,
    session_copper,
    via_path,
    via_sum_mismatch,
)
from perfboard_mcp.engine import repo_root

MM = 1_000_000


def placement(board: str = "tinyboard", c3_vias: int = 2, with_fr: bool = True) -> PlacementInput:
    return PlacementInput(
        name=f"{board} control",
        board=board,
        trace=read_trace(ex.trace_text(c3_vias)),
        loom=read_run_output(ex.loom_output(), "loom"),
        loom_board=read_board(ex.board_text()),
        engineer_board=read_board(ex.engineer_text()),
        freerouting=read_run_output(ex.freerouting_output(), "fr") if with_fr else None,
        open_items=read_drc(ex.drc_text()) if with_fr else None,
    )


@pytest.fixture(scope="module")
def counted() -> dict[str, Any]:
    return count_placement(placement())


# --- the board reader ---


def test_an_s_expression_is_read_with_its_quoted_texts() -> None:
    assert parse('(a "b c" (d "e\\"f") g)') == ["a", "b c", ["d", 'e"f'], "g"]
    with pytest.raises(BoardFileError):
        parse("(a (b)")


def test_the_board_reader_gives_layers_pads_pours_and_routable_layers() -> None:
    board = read_board(ex.board_text())
    assert [layer.name for layer in board.copper] == ["F.Cu", "In1.Cu", "B.Cu"]
    assert board.routable == frozenset({"F.Cu", "B.Cu"})  # In1.Cu is a power plane: closed to tracks
    assert board.layer_by_user_name()["PWR"] == "In1.Cu"
    assert board.pour_nets == frozenset({"GND"})  # the keepout has no net
    pad = next(p for p in board.pads if p.name == "P2.1")
    assert (pad.net, pad.layers, pad.x, pad.y) == ("THRU", frozenset({"B.Cu"}), 30 * MM, 60 * MM)
    assert (pad.box.min_x, pad.box.max_y) == (29_500_000, 60_500_000)


def test_a_turned_part_and_our_pinned_kicads_transform_place_a_pad_as_kicad_does() -> None:
    """KiCad turns a point by RotatePoint (y down): a part at 90 degrees puts local (1, 0) at (0, -1). The
    pad's angle in the file is its angle on the board."""
    for place in ("(at 50 50 90)", "(transform (translate 50 50) (rotate 90) (scale 1 1))"):
        text = (
            '(kicad_pcb (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) (footprint "x" '
            + place
            + ' (property "Reference" "U1")'
            ' (pad "1" thru_hole rect (at 1 0 90) (size 2 1) (layers "*.Cu" "*.Mask") (net "A"))'
            ' (pad "" np_thru_hole circle (at 0 0) (size 1 1) (layers "*.Cu"))))'
        )
        (pad,) = read_board(text).pads  # the hole with no copper is left out
        assert (pad.x, pad.y, pad.layers) == (50 * MM, 49 * MM, frozenset({"F.Cu", "B.Cu"}))
        assert (pad.box.max_x - pad.box.min_x, pad.box.max_y - pad.box.min_y) == (1 * MM, 2 * MM)


def test_kicad_9s_net_numbers_are_read_through_its_net_table() -> None:
    board = read_board(ex.engineer_text())
    assert [via.net for via in board.vias] == ["GND", "GND", "GND", "SIG"]
    assert board.pads[0].net == "U5NET"
    with pytest.raises(BoardFileError, match="not a KiCad board"):
        read_board("(session x)")


# --- the outputs, the trace and the DRC ---


def test_a_run_output_gives_the_route_the_track_list_and_the_journal_header() -> None:
    loom = read_run_output(ex.loom_output(), "loom")
    assert (loom.router, loom.vias, loom.left, loom.tracks_sha256) == ("loom", 13, 1, ex.LOOM_HASH)
    assert sum(1 for t in loom.tracks if t.kind == "via") == 13
    assert (loom.engine_commit, loom.kicad_commit) == ("abc1234", "137344c0")
    fr = read_run_output(ex.freerouting_output(), "fr")
    assert (fr.router, fr.session_sha256, fr.tracks) == ("freerouting", ex.SESSION_HASH, ())
    with pytest.raises(ViaSheetError, match="no journal"):
        read_run_output(ex.loom_output().splitlines()[0], "x")


def test_a_session_gives_vias_and_length_per_net_and_layer_in_board_axes() -> None:
    copper = session_copper(ex.SESSION, read_board(ex.board_text()).layer_by_user_name())
    assert copper.nets["OTHER"].vias == 1 and copper.nets["THRU"].vias == 0
    assert copper.vias == (("OTHER", 20 * MM, 20 * MM),)  # "um 10": a unit is 100 nm; y turned over
    assert copper.nets["OTHER"].length_nm == {"F.Cu": 10 * MM}
    assert copper.nets["THRU"].length_nm == {"In1.Cu": 10 * MM}  # PWR is In1.Cu


def test_a_connections_last_kept_try_and_whether_its_stage_is_sure() -> None:
    trace = read_trace(ex.trace_text())
    finals = trace.finals
    assert (finals[0].trace_vias, finals[0].how, finals[0].stage_known) == (2, "first pass", True)
    assert (finals[1].trace_vias, finals[1].how, finals[1].stage_known) == (
        2,
        "passes",
        True,
    )  # the 6 not kept
    assert (finals[6].trace_vias, finals[6].how, finals[6].stage_known) == (2, "clean-up", True)
    assert (finals[7].trace_vias, finals[7].how) == (0, JOINED)
    assert (finals[8].trace_vias, finals[8].how) == (0, LEFT)  # kept with 1 via, then left
    assert trace.left == frozenset({8}) and trace.tracks_sha256 == ex.LOOM_HASH
    assert trace.connection_count == 10
    repair = "\n".join(
        [
            json.dumps({"ev": "stage", "name": "clean_up"}),
            ex.try_line(0, "A", ("U1.1", "U2.1"), "pass", "kept", 2),
            json.dumps({"ev": "stage", "name": "repair"}),
        ]
    )
    assert read_trace(repair).finals[0].how == REPAIR  # tries after the clean_up stage line
    assert finals[0].order < finals[9].order < finals[1].order  # the order each was first drawn


def test_a_take_out_of_its_net_or_a_second_kept_try_makes_the_stage_not_known() -> None:
    """UNDO: kept by the first pass, its net taken out by OTHER's pass, laid again: old and new copper
    together, and the trace's own count (0) is not the copper's (2)."""
    finals = read_trace(ex.trace_text()).finals
    assert (finals[9].trace_vias, finals[9].how, finals[9].stage_known) == (0, "drawn again at once", False)
    assert not finals[2].stage_known  # OTHER: kept twice
    one = "\n".join(
        [
            ex.try_line(0, "A", ("U1.1", "U2.1"), "first_pass", "kept", 2),
            ex.try_line(1, "B", ("U1.2", "U2.2"), "pass", "kept", 0, taken_out=["A"]),
            ex.try_line(2, "C", ("U1.3", "U2.3"), "first_pass", "kept", 1),
            ex.try_line(3, "C", ("U1.4", "U2.4"), "clean_up", "kept", 0),
        ]
    )
    finals = read_trace(one).finals
    assert [finals[c].stage_known for c in range(4)] == [False, True, False, True]


def test_only_a_check_that_a_repair_follows_can_touch_copper_unseen() -> None:
    """LoomThermal.cpp: no repair after the last round, or when no pad is starved. A repair's take-out comes
    right after its check, so a connection the repair itself draws is not touched by it."""
    kept = ex.try_line(4, "D", ("U1.5", "U2.5"), "first_pass", "kept", 1)
    check = json.dumps({"ev": "thermal_check", "round": 0, "starved": 2})
    repair = json.dumps({"ev": "stage", "name": "repair", "left": []})
    for lines, known in (
        ([kept, check], True),  # starved pads, but the last round: no repair
        ([kept, check, repair], False),
        ([check, kept, repair], True),  # drawn by the repair itself, after its take-out
    ):
        assert read_trace("\n".join(lines)).finals[4].stage_known is known


def test_a_kept_pass_that_a_put_back_may_have_undone_is_not_known() -> None:
    """PassesKeepingBest ends with PutBack(best) (RoutePasses.cpp): with connections still left after the
    passes (or a repair), a kept pass may have been undone, silently, as on a real board whose passes each
    left some."""
    for stage, left, known in (
        ("passes", [7], False),
        ("passes", [], True),  # all joined: the last pass was the best, nothing undone
        ("repair", [7], False),
        ("clean_up", [7], True),  # the clean-up puts nothing back
    ):
        lines = [
            ex.try_line(1, "B", ("U1.2", "U2.2"), "pass", "kept", 2, run=1),
            json.dumps({"ev": "stage", "name": stage, "left": left}),
        ]
        assert read_trace("\n".join(lines)).finals[1].stage_known is known, (stage, left)
    first = ex.try_line(0, "A", ("U1.1", "U2.1"), "first_pass", "kept", 1)
    undone = [first, json.dumps({"ev": "stage", "name": "passes", "left": [7]})]
    assert read_trace("\n".join(undone)).finals[0].stage_known  # the first pass is never put back
    finals = read_trace(ex.trace_text().replace('"left": []', '"left": [6]')).finals
    assert not finals[1].stage_known  # SIG, kept by a pass while REP was still left


def test_a_clean_up_try_and_a_fallback_draw_set_the_copper_too() -> None:
    text = "\n".join(
        [
            ex.try_line(0, "A", ("U1.1", "U2.1"), "first_pass", "kept", 3),
            ex.try_line(0, "A", ("U1.1", "U2.1"), "clean_up", "kept", 0),
            json.dumps({"ev": "stage", "name": "clean_up"}),
            json.dumps(
                {"ev": "draw", "c": 1, "net": "B", "from": "U1.2", "to": "U2.2", "vias": 2, "kept": True}
            ),
            json.dumps(
                {"ev": "draw", "c": 2, "net": "B", "from": "U1.3", "to": "U2.3", "vias": 5, "kept": False}
            ),
        ]
    )
    finals = read_trace(text).finals
    assert (finals[0].trace_vias, finals[0].how) == (0, "clean-up")
    assert (finals[1].trace_vias, finals[1].how) == (2, FALLBACK)
    assert finals[2].trace_vias == 0


def test_the_drc_report_names_the_open_pads_and_their_net() -> None:
    (item,) = read_drc(ex.drc_text())
    assert (item.net, item.pads) == ("OPEN", ("L1.1", "L2.1"))


# --- the self-check (gate GA's line 5) ---


def test_the_final_copper_gives_every_via_to_one_connection_and_the_sum_holds_per_net(
    counted: dict[str, Any],
) -> None:
    assert counted["unassigned"] == {} and counted["unread_vias"] == 0
    cross = counted["trace_against_copper"]
    assert (cross["joined"], cross["trace_equals_path"]) == (8, 7)  # UNDO: the trace says 0, the copper 2
    assert counted["trace_nets_differ"] == 1
    assert counted["stage_not_known"] == {"connections": 1, "vias": 2}


def test_a_trace_count_that_is_not_the_copper_changes_no_via_split() -> None:
    """CLEAN's try says 3 (as a re-draw over old copper can): the copper's 2 vias stand, and the cross-check
    says so."""
    found = count_placement(placement(c3_vias=3))
    assert found["trace_nets_differ"] == 2 and found["trace_against_copper"]["trace_equals_path"] == 6
    assert found["gate_ga"]["causes"]["c"] == 6


def test_a_via_on_no_connections_path_is_unassigned_and_the_check_guards_the_split() -> None:
    data = placement()
    extra = (
        *read_run_output(ex.loom_output(), "x").tracks,
        Track("via", "SIG", "F.Cu", 5 * MM, 5 * MM, 5 * MM, 5 * MM),
    )
    found = count_placement(dataclasses.replace(data, loom=dataclasses.replace(data.loom, tracks=extra)))
    assert found["unassigned"] == {"SIG": 1}
    assert found["void_reasons"] == ["1 vias on no connection's path (SIG)"]  # gate GA's line 5
    ga = gate_ga([found])
    assert ga["placements"] == [] and list(ga["void"]) == ["tinyboard control"] and ga["partial"]
    conns = [ConnectionFacts(0, "SIG", 1, "first pass", True, None)]
    with pytest.raises(
        ViaSumError,
        match="net SIG: 1 vias given to connections, 0 unassigned and 0 down to a pour, but the track "
        "list has 3",
    ):
        check_via_sum("tinyboard control", conns, {}, [t for t in extra if t.net == "SIG"])


def test_the_trace_counts_net_by_net_so_two_errors_cannot_cancel() -> None:
    text = ex.trace_text(c3_vias=3).replace(
        ex.try_line(5, "OPEN", ("L1.1", "L2.1"), "first_pass", "kept", 2),
        ex.try_line(5, "OPEN", ("L1.1", "L2.1"), "first_pass", "kept", 1),
    )
    nets = via_sum_mismatch(read_trace(text), read_run_output(ex.loom_output(), "x").tracks)
    assert [(n.net, n.from_trace, n.in_track_list) for n in nets] == [
        ("CLEAN", 3, 2),
        ("OPEN", 1, 2),
        ("UNDO", 0, 2),
    ]


# --- items 1 to 7 ---


def test_item_1_the_floor(counted: dict[str, Any]) -> None:
    floor = counted["item1_floor"]
    assert floor["routable_layers"] == ["B.Cu", "F.Cu"]
    assert (floor["connections_sharing_no_layer"], floor["on_nets"]) == (1, 1)  # THRU: F.Cu pad to B.Cu pad
    assert (floor["nets_needing_a_via"], floor["nets_needing_a_via_signal"]) == (1, 1)
    assert floor["pads_not_found"] == 0


def test_item_2_net_by_net(counted: dict[str, Any]) -> None:
    by_net = counted["item2_by_net"]
    rows = {r["net"]: r for r in by_net["rows"]}
    assert (rows["SIG"]["loom_vias"], rows["SIG"]["freerouting_vias"], rows["SIG"]["gap"]) == (2, 0, 2)
    assert rows["OTHER"]["gap"] == -1 and rows["GND"]["pour"] and not rows["SIG"]["pour"]
    assert rows["SIG"]["loom_mm"] == {"B.Cu": 10.0, "F.Cu": 10.0}
    assert by_net["top"][-1] == "OTHER"
    assert set(by_net["top"][:6]) == {"GND", "SIG", "CLEAN", "OPEN", "REP", "UNDO"}
    assert by_net["totals"]["loom_vias"] == {"pour": 2, "signal": 11}
    assert (counted["loom_vias"], counted["freerouting_vias"]) == (13, 1)


def test_item_3_like_for_like(counted: dict[str, Any]) -> None:
    like = counted["item3_like_for_like"]
    assert like["open_nets"] == ["OPEN"] and like["open_items"] == 1
    assert (like["loom_vias_on_open_nets"], like["freerouting_vias_on_open_nets"]) == (2, 0)
    assert (like["gap"], like["gap_without_open_nets"]) == (12, 10)
    assert (like["matched_to_a_loom_connection"], like["loom_vias_on_matched_connections"]) == (1, 2)


def test_item_4_by_stage(counted: dict[str, Any]) -> None:
    assert counted["item4_by_stage"] == {
        "first pass": {"connections": 4, "vias": 7},
        "passes": {"connections": 1, "vias": 2},
        "clean-up": {"connections": 1, "vias": 2},
        JOINED: {"connections": 1, "vias": 0},
        LEFT: {"connections": 1, "vias": 0},
        "stage not known": {"connections": 2, "vias": 2},  # OTHER (kept twice, 0 vias) and UNDO
    }


def test_item_5_by_shape_with_the_hops_over_stand_in(counted: dict[str, Any]) -> None:
    shape = counted["item5_by_shape"]
    # GND's c7 walks R1.2's down and up to C1.2, then the track to C3.2: its path has 2 vias (shared).
    assert shape["connections_by_vias"] == {"0": 1, "1": 1, "2": 7, "3 or more": 0, "no path": 1}
    assert shape["down_and_up"] == 7
    assert shape["down_and_up_by_hops"] == {"0": 6, "1": 1, "2": 0, "3 or more": 0, "not read": 0}
    assert (shape["via_pairs_read"], shape["via_pairs_hopping_nothing"]) == (7, 6)


def test_item_6_by_place_near_the_fine_pitch_chips() -> None:
    near = count_placement(placement("one-air-max"))["item6_by_place"]
    assert near["parts"] == ["U5", "U6", "U8", "U4"]
    assert near["loom"] == (1, 12)  # the via at (15, 20) is 2.5 mm from U5's pad box
    assert near["freerouting"] == (0, 1) and near["engineer"] == (1, 3)
    assert count_placement(placement())["item6_by_place"] is None  # no chips named for this board


def test_item_7_the_engineers_board(counted: dict[str, Any]) -> None:
    rows = {r["net"]: r for r in counted["item2_by_net"]["rows"]}
    assert (rows["GND"]["engineer_vias"], rows["SIG"]["engineer_vias"]) == (3, 1)
    assert counted["engineer_vias"] == 4


# --- gate GA ---


def test_each_cause_of_gate_ga_gets_the_excess_worked_out_by_hand(counted: dict[str, Any]) -> None:
    causes = counted["gate_ga"]["causes"]
    assert causes == {
        "a": 2,
        "e": 2,
        "c": 6,  # CLEAN; REP, drawn by the clean-up; UNDO, whose stage is not known: (c) by shape first
        "b": 2,
        "d": 1,
        "other": 0,
        "stage not known": 0,
        "unassigned": 0,
        "unread": 0,
    }
    assert counted["gate_ga"]["excess"] == 13 and counted["gate_ga"]["gap"] == 12


@pytest.mark.parametrize(
    ("facts", "cause"),
    [
        (ConnectionFacts(0, "n", 2, "first pass", True, [0]), "c"),  # down and up over nothing
        (ConnectionFacts(0, "n", 3, "first pass", False, None), "c"),  # 3 vias where 1 would do
        (ConnectionFacts(0, "n", 2, "passes", True, [2]), "b"),
        (ConnectionFacts(0, "n", 2, "drawn again at once", True, [1]), "b"),
        (ConnectionFacts(0, "n", 2, "first pass", True, [1]), "d"),
        (ConnectionFacts(0, "n", 1, "first pass", False, None), "d"),
        (ConnectionFacts(0, "n", 1, "passes", False, None), "other"),
        (ConnectionFacts(0, "n", 2, REPAIR, True, [0]), "c"),  # (c) by shape, whatever drew it
        (ConnectionFacts(0, "n", 2, "clean-up", True, [0]), "c"),
        (ConnectionFacts(0, "n", 3, FALLBACK, False, None), "c"),
        (ConnectionFacts(0, "n", 2, REPAIR, True, [1]), "other"),
        (ConnectionFacts(0, "n", 2, "clean-up", True, [3]), "other"),
        (ConnectionFacts(0, "n", 1, FALLBACK, False, None), "other"),
        # The stage not known: (c) by shape still; else the bucket.
        (ConnectionFacts(0, "n", 2, "passes", True, [0], stage_known=False), "c"),
        (ConnectionFacts(0, "n", 2, "passes", True, [1], stage_known=False), "stage not known"),
        (ConnectionFacts(0, "n", 1, "first pass", False, None, stage_known=False), "stage not known"),
        (ConnectionFacts(0, "n", 2, "first pass", True, None), "unread"),
        (ConnectionFacts(0, "n", 1, "first pass", None, None), "unread"),
    ],
)
def test_a_signal_connections_cause_follows_the_plans_order(facts: ConnectionFacts, cause: str) -> None:
    assert connection_cause(facts) == cause


def test_a_power_net_freerouting_left_open_stays_under_a_and_is_shown_apart() -> None:
    drc = read_drc(ex.drc_text().replace("OPEN", "GND"))
    data = dataclasses.replace(placement(), open_items=drc)
    ga = count_placement(data)["gate_ga"]
    assert ga["causes"]["a"] == 2 and ga["a_on_nets_freerouting_left_open"] == 2
    assert ga["causes"]["e"] == 0  # OPEN is not open now: its excess is shared by its connection (cause c)
    assert ga["causes"]["c"] == 8


def test_the_shares_and_what_decision_lines_3_and_4_say(counted: dict[str, Any]) -> None:
    ga = gate_ga([counted, {"name": "x seed 1"}])
    assert ga["placements"] == ["tinyboard control"] and ga["left_out"] == ["x seed 1"]
    assert ga["shares"]["a"] == round(2 / 13, 4) and ga["shares"]["d"] == round(1 / 13, 4)
    assert ga["line3"]["a"].startswith("10 % to 30 %") and ga["line3"]["d"].startswith("under 10 %")
    assert ga["line3"]["e"].startswith("never a code task")
    assert ga["line3"]["c"].startswith("30 % or more")  # 6 of 13
    assert not ga["line4_stopped"]  # (a) to (d) hold 11 of 13
    assert ga["partial"] and (ga["rows_used"], ga["rows_needed"]) == (1, 2)
    thin = {**dict.fromkeys(counted["gate_ga"]["causes"], 0), "a": 2, "b": 2, "c": 2, "d": 1, "e": 6}
    assert gate_ga([{"name": "t", "gate_ga": {**counted["gate_ga"], "causes": thin}}])["line4_stopped"]
    big = {
        "name": "big",
        "gate_ga": {**counted["gate_ga"], "causes": {**counted["gate_ga"]["causes"], "b": 20}},
    }
    assert gate_ga([big])["line3"]["b"].startswith("30 % or more")
    spread = {
        **counted["gate_ga"],
        "causes": {**dict.fromkeys(counted["gate_ga"]["causes"], 0), "a": 5, "b": 2, "c": 2, "d": 1, "e": 2},
    }
    assert not gate_ga([{"name": "s", "gate_ga": spread}])["line4_stopped"]  # 10 of 12, (a) 41.7 %


# --- the held-out rows, the make half and the folder ---


def test_a_held_out_row_is_refused_before_anything_starts(capsys: pytest.CaptureFixture[str]) -> None:
    code = viasheet.main(["make", "--label", "never-made", "--boards", "one-air-max", "--placements", "1,4"])
    assert code == 2
    assert "one-air-max seed 4 is held out" in capsys.readouterr().err
    assert not (viasheet.OUT_DIR / "never-made").exists()


def test_the_requests_name_freerouting_and_end_with_a_journal_line() -> None:
    board_file, lines = viasheet.run_requests("one-air-max", Placement(2), "freerouting")
    assert board_file == BAR_BOARDS["one-air-max"].start
    assert lines[-1] == {"journal": {}}
    assert lines[-2]["route"]["router"] == "freerouting" and lines[-2]["route"]["clear_existing"]
    assert lines[-3]["optimize_placement"]["seed"] == 2
    _, loom = viasheet.run_requests("one-air-max", Placement(), "loom")
    assert [list(line) for line in loom] == [["route"], ["journal"]] and loom[0]["route"]["router"] == "loom"


def test_a_kept_engine_saves_its_copy_under_its_own_build_folder(tmp_path: Path) -> None:
    kept = tmp_path / "build" / "Release" / "kept" / "x" / "perfboard-engine"
    inside = tmp_path / "build" / "Release" / "loom-vias" / "a"
    outside = tmp_path / "build" / "loom-vias" / "a"
    assert viasheet.copy_place(kept, inside, "l") == inside
    assert (
        viasheet.copy_place(kept, outside, "l")
        == tmp_path / "build" / "Release" / "loom-vias-copies" / "l" / "a"
    )


FAKE_ENGINE = """#!{python}
import pathlib, shutil, sys
examples = pathlib.Path({examples!r})
args = sys.argv[1:]
requests = pathlib.Path(args[2]).read_text()
if "--loom-trace" in args:
    pathlib.Path(args[args.index("--loom-trace") + 1]).write_text((examples / "trace.jsonl").read_text())
if "--save-copy" in args:
    pathlib.Path(args[args.index("--save-copy") + 1]).write_text((examples / "board.kicad_pcb").read_text())
name = "freerouting.out" if "freerouting" in requests else "loom.out"
sys.stdout.write((examples / name).read_text())
"""
FAKE_CLI = """#!{python}
import pathlib, sys
args = sys.argv[1:]
pathlib.Path(args[args.index("-o") + 1]).write_text(pathlib.Path({drc!r}).read_text())
"""


def _program(path: Path, text: str) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    path.chmod(path.stat().st_mode | stat.S_IXUSR)
    return path


@pytest.fixture
def tiny(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> dict[str, Path]:
    """A board "tinyboard" whose engineer's file is via_examples', a fake engine and kicad-cli that write
    via_examples' outputs, and the sheets' folder in tmp_path."""
    examples = tmp_path / "examples"
    examples.mkdir()
    (examples / "trace.jsonl").write_text(ex.trace_text())
    (examples / "board.kicad_pcb").write_text(ex.board_text())
    (examples / "loom.out").write_text(ex.loom_output())
    (examples / "freerouting.out").write_text(ex.freerouting_output())
    (examples / "drc.json").write_text(ex.drc_text())
    (examples / "engineer.kicad_pcb").write_text(ex.engineer_text())
    board = dataclasses.replace(
        BAR_BOARDS["multichannel"],
        key="tinyboard",
        reference=examples / "engineer.kicad_pcb",
        start=examples / "engineer.kicad_pcb",
    )
    monkeypatch.setitem(BAR_BOARDS, "tinyboard", board)
    monkeypatch.setattr(viasheet, "OUT_DIR", tmp_path / "out")
    engine = _program(
        tmp_path / "build" / "Release" / "kept" / "t" / "perfboard-engine",
        FAKE_ENGINE.format(python=sys.executable, examples=str(examples)),
    )
    _program(tmp_path / "build" / "Release" / "tools" / viasheet.FREEROUTING_PROGRAM, "#!/bin/sh\n")
    cli = _program(
        tmp_path / "cli" / "kicad-cli", FAKE_CLI.format(python=sys.executable, drc=str(examples / "drc.json"))
    )
    return {"engine": engine, "cli": cli, "out": tmp_path / "out", "build": tmp_path / "build"}


def test_make_routes_each_placement_four_times_then_reads_the_folder(
    tiny: dict[str, Path], capsys: pytest.CaptureFixture[str]
) -> None:
    args = ["make", "--label", "t1", "--boards", "tinyboard", "--placements", "control"]
    code = viasheet.main(
        [*args, "--engine", str(tiny["engine"]), "--kicad-cli", str(tiny["cli"]), "--jobs", "2"]
    )
    assert code == 0, capsys.readouterr().err
    folder = tiny["out"] / "t1"
    runs = [json.loads(line) for line in (folder / "runs.jsonl").read_text().splitlines()]
    assert sorted(r["run"] for r in runs) == ["freerouting", "loom-1", "loom-2", "loom-3"]
    sub = folder / "tinyboard-control"
    assert (sub / "loom-1.trace.jsonl").exists() and not (sub / "loom-3.trace.jsonl").exists()
    assert (sub / "loom-1.kicad_pcb").exists() and (sub / "freerouting.drc.json").exists()
    assert not list((tiny["build"] / "Release" / "loom-vias-copies").rglob("*.kicad_pcb"))  # moved in
    requests = (sub / "requests-freerouting.jsonl").read_text()
    assert '"router": "freerouting"' in requests and requests.rstrip().endswith('{"journal": {}}')
    sheet = (folder / "sheet.md").read_text()
    for item in ("**1. The floor**", "**2. Net by net**", "**3. Like for like:**", "**4. By stage**"):
        assert item in sheet
    assert "**5. By shape:**" in sheet and "**6. By place:**" in sheet and "**7. the engineer's" in sheet
    assert "## Gate GA: the shares" in sheet and "| 15.4 % |" in sheet
    assert "**VOID:" not in sheet and "VOID (line 5)" not in sheet and "partial:" not in sheet
    assert "Hops over is a stand-in" in sheet and "B433" in sheet
    data = json.loads((folder / "sheet.json").read_text())
    assert data["gate_ga"]["excess"] == 13
    assert "loom-vias" not in capsys.readouterr().err


def test_make_refuses_an_existing_label_without_add_and_add_runs_only_what_is_missing(
    tiny: dict[str, Path], capsys: pytest.CaptureFixture[str]
) -> None:
    base = ["make", "--label", "t2", "--boards", "tinyboard", "--placements", "control"]
    base += ["--engine", str(tiny["engine"]), "--kicad-cli", str(tiny["cli"])]
    assert viasheet.main([*base, "--no-freerouting"]) == 0
    runs = (tiny["out"] / "t2" / "runs.jsonl").read_text().splitlines()
    assert len(runs) == 3  # Loom only
    assert (
        "Left out (no Freerouting run or DRC): tinyboard control"
        in (tiny["out"] / "t2" / "sheet.md").read_text()
    )
    with pytest.raises(SystemExit):
        viasheet.main(base)
    assert "--add" in capsys.readouterr().err
    assert viasheet.main([*base, "--add"]) == 0
    runs = (tiny["out"] / "t2" / "runs.jsonl").read_text().splitlines()
    assert [json.loads(line)["run"] for line in runs][3:] == ["freerouting"]


def test_the_three_loom_runs_must_give_one_track_list_or_the_sheet_is_void(
    tiny: dict[str, Path], capsys: pytest.CaptureFixture[str]
) -> None:
    base = ["make", "--label", "t3", "--boards", "tinyboard", "--placements", "control", "--no-freerouting"]
    assert viasheet.main([*base, "--engine", str(tiny["engine"])]) == 0
    sub = tiny["out"] / "t3" / "tinyboard-control"
    (sub / "loom-3.out").write_text(ex.loom_output("c" * 64))
    capsys.readouterr()
    assert viasheet.main(["read", "--folder", str(tiny["out"] / "t3")]) == 1
    sheet = (tiny["out"] / "t3" / "sheet.md").read_text()
    assert (
        "**VOID: tinyboard control: the three Loom runs gave track lists aaaaaaaa / aaaaaaaa / cccccccc"
        in sheet
    )


def test_a_trace_that_misses_the_copper_still_gives_a_sheet_and_says_so(
    tiny: dict[str, Path], capsys: pytest.CaptureFixture[str]
) -> None:
    base = ["make", "--label", "t4", "--boards", "tinyboard", "--placements", "control", "--no-freerouting"]
    assert viasheet.main([*base, "--engine", str(tiny["engine"])]) == 0
    folder = tiny["out"] / "t4"
    (folder / "tinyboard-control" / "loom-1.trace.jsonl").write_text(ex.trace_text(c3_vias=3))
    (folder / "tinyboard-control" / "loom-2.trace.jsonl").write_text(ex.trace_text(c3_vias=3))
    assert viasheet.main(["read", "--folder", str(folder)]) == 0
    sheet = (folder / "sheet.md").read_text()
    assert "Trace equals copper on 6 of 8 joined connections" in sheet
    assert "the trace's own count misses the track list on 2 nets" in sheet


def test_a_saved_freerouting_run_is_taken_and_replayed_for_its_copy(tiny: dict[str, Path]) -> None:
    saved = tiny["out"].parent / "saved"
    saved.mkdir()
    (saved / "tinyboard-control.out").write_text(ex.freerouting_output())
    base = ["make", "--label", "t5", "--boards", "tinyboard", "--placements", "control"]
    base += [
        "--engine",
        str(tiny["engine"]),
        "--kicad-cli",
        str(tiny["cli"]),
        "--freerouting-from",
        str(saved),
    ]
    assert viasheet.main(base) == 0
    sub = tiny["out"] / "t5" / "tinyboard-control"
    assert (sub / "freerouting.kicad_pcb").exists() and (sub / "freerouting.drc.json").exists()
    runs = [json.loads(line) for line in (tiny["out"] / "t5" / "runs.jsonl").read_text().splitlines()]
    (fr,) = [r for r in runs if r["run"] == "freerouting"]
    assert fr["taken_from"].endswith("tinyboard-control.out") and fr["session_sha256"] == ex.SESSION_HASH


# --- the two saved Freerouting runs of 2026-11-11, when build/ has them ---

SAVED_RUNS = repo_root() / "build" / "m7-investigation-2026-11-11" / "fr"
ONE_AIR_MAX = BAR_BOARDS["one-air-max"].reference


@pytest.mark.skipif(
    not (SAVED_RUNS / "oam1.out").exists() or not ONE_AIR_MAX.exists(), reason="build/ has no saved runs"
)
@pytest.mark.parametrize(
    ("name", "vias", "session"),
    [("oam0.out", 130, "b97fd70e"), ("oam1.out", 247, "2253819a")],
)
def test_the_two_saved_freerouting_runs_read_as_their_saved_rows(name: str, vias: int, session: str) -> None:
    run = read_run_output((SAVED_RUNS / name).read_text(), name)
    copper = session_copper(run.session, read_board_file(ONE_AIR_MAX).layer_by_user_name())
    assert run.session_sha256.startswith(session) and run.vias == vias
    assert sum(net.vias for net in copper.nets.values()) == vias == len(copper.vias)
    assert set().union(*(net.length_nm for net in copper.nets.values())) <= {"F.Cu", "B.Cu"}


# --- the reviewer's points (M7c-T3) ---


def test_the_route_bar_refuses_loom_on_a_held_out_seed_but_not_freerouting(
    monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    with pytest.raises(SystemExit):
        routebar.main(["one-air-max", "--router", "loom", "--runs", "5"])
    assert "one-air-max seed 4 is held out" in capsys.readouterr().err
    asked: list[int] = []

    async def fake_bar(board: Any, runs: int, *args: Any, **kwargs: Any) -> Path:
        asked.append(runs)
        raise SystemExit(0)

    monkeypatch.setattr(routebar, "run_bar", fake_bar)
    for argv in (["one-air-max", "--runs", "5"], ["one-air-max", "--router", "loom", "--runs", "3"]):
        with pytest.raises(SystemExit):
            routebar.main(argv)
    assert asked == [5, 3]


def test_a_through_hole_pad_in_the_drc_report_gives_its_net() -> None:
    text = json.dumps(
        {
            "unconnected_items": [
                {
                    "items": [
                        {"description": "PTH pad [GND] of J1"},
                        {"description": "Pad 2 [GND] of U1 on F.Cu"},
                    ]
                }
            ]
        }
    )
    (item,) = read_drc(text)
    assert (item.net, item.pads) == ("GND", ("U1.2",))


def test_the_route_lines_vias_are_the_track_lists_plus_the_boards_locked_vias(tiny: dict[str, Path]) -> None:
    base = ["make", "--label", "t6", "--boards", "tinyboard", "--placements", "control", "--no-freerouting"]
    assert viasheet.main([*base, "--engine", str(tiny["engine"])]) == 0
    folder = tiny["out"] / "t6"
    assert (
        "Vias: the route line 13 = the track list 13 + the board's own locked vias 0."
        in (folder / "sheet.md").read_text()
    )
    copy = folder / "tinyboard-control" / "loom-1.kicad_pcb"
    copy.write_text(
        copy.read_text().rstrip()[:-1]
        + ' (via (at 1 1) (size 1) (layers "F.Cu" "B.Cu") (locked yes) (net "GND")))\n'
    )
    assert viasheet.main(["read", "--folder", str(folder)]) == 0
    sheet = (folder / "sheet.md").read_text()
    assert "the route line says 13 vias, the track list has 13 and the board's own locked vias are 1" in sheet


def test_the_sheet_keeps_its_placements_order_whatever_order_the_runs_ended_in(tiny: dict[str, Path]) -> None:
    base = ["make", "--label", "t7", "--boards", "tinyboard", "--placements", "control,1", "--no-freerouting"]
    assert viasheet.main([*base, "--engine", str(tiny["engine"])]) == 0
    folder = tiny["out"] / "t7"
    first = (folder / "sheet.md").read_text()
    assert first.index("## tinyboard control") < first.index("## tinyboard seed 1")
    runs = (folder / "runs.jsonl").read_text().splitlines()
    (folder / "runs.jsonl").write_text("\n".join(reversed(runs)) + "\n")
    assert viasheet.main(["read", "--folder", str(folder)]) == 0
    assert (folder / "sheet.md").read_text() == first


def test_a_track_list_other_than_the_measured_runs_voids_the_sheet(tiny: dict[str, Path]) -> None:
    base = ["make", "--label", "t8", "--boards", "tinyboard", "--placements", "control", "--no-freerouting"]
    assert viasheet.main([*base, "--engine", str(tiny["engine"])]) == 0
    folder = tiny["out"] / "t8"
    assert "not compared with the measured run (no --expect-sheet)" in (folder / "sheet.md").read_text()
    made = json.loads((folder / "made.json").read_text())
    made["expected"]["tinyboard control"]["expected_tracks_sha256"] = "d" * 64
    (folder / "made.json").write_text(json.dumps(made))
    assert viasheet.main(["read", "--folder", str(folder)]) == 1
    sheet = (folder / "sheet.md").read_text()
    assert (
        "**VOID: tinyboard control: Loom's track list `aaaaaaaa` is not the measured run's `dddddddd`"
        in sheet
    )


def test_saved_freerouting_runs_are_named_per_placement(tiny: dict[str, Path]) -> None:
    saved = tiny["out"].parent / "saved"
    saved.mkdir()
    (saved / "oam0.out").write_text(ex.freerouting_output())
    base = ["make", "--label", "t9", "--boards", "tinyboard", "--placements", "control"]
    base += ["--engine", str(tiny["engine"]), "--kicad-cli", str(tiny["cli"])]
    with pytest.raises(SystemExit):  # a name that is no planned placement
        viasheet.main([*base, "--freerouting-file", f"tinyboard-seed1={saved / 'oam0.out'}"])
    assert viasheet.main([*base, "--freerouting-file", f"tinyboard-control={saved / 'oam0.out'}"]) == 0
    runs = [json.loads(line) for line in (tiny["out"] / "t9" / "runs.jsonl").read_text().splitlines()]
    (fr,) = [r for r in runs if r["run"] == "freerouting"]
    assert fr["taken_from"].endswith("oam0.out")
    planned = [("tinyboard", Placement()), ("tinyboard", Placement(1))]
    with pytest.raises(RefusedError, match="no saved Freerouting run for tinyboard-seed1"):
        viasheet.freerouting_sources(planned, None, [f"tinyboard-control={saved / 'oam0.out'}"])


def test_what_the_runs_need_is_checked_before_any_route(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(viasheet, "repo_root", lambda: tmp_path)
    engine = tmp_path / "build" / "Release" / "kept" / "x" / "perfboard-engine"
    cli = tmp_path / "build" / "Release" / "kicad" / "kicad-cli"
    missing = viasheet.missing_tools(engine, cli, "run")
    assert "Freerouting is not at" in missing[0]
    assert str(tmp_path / "build" / "Release" / "tools") in missing[0]
    assert "no kicad-cli at" in missing[1] and "pcbnew_kiface" in missing[1]
    assert viasheet.missing_tools(engine, cli, "skip") == []
    _program(cli, "#!/bin/sh\n")
    (gone,) = viasheet.missing_tools(engine, cli, "take")  # taken runs need no Freerouting
    assert "_pcbnew.kiface beside kicad-cli" in gone
    _program(tmp_path / "build" / "Release" / viasheet.KIFACE, "")
    _program(engine.parents[2] / "tools" / viasheet.FREEROUTING_PROGRAM, "#!/bin/sh\n")
    assert viasheet.missing_tools(engine, cli, "run") == []


@pytest.mark.skipif(
    not (SAVED_RUNS / "oam0.out").exists() or not ONE_AIR_MAX.exists(), reason="build/ has no saved runs"
)
def test_the_sessions_copper_lands_on_the_board() -> None:
    """Freerouting's session (y turned over, "um 10"): every via lies inside the board's box, and nearly every
    wire end of the engineer's placement (oam0) lies on a pad of its net, or on another wire end or via of its
    net."""
    board = read_board_file(ONE_AIR_MAX)
    run = read_run_output((SAVED_RUNS / "oam0.out").read_text(), "oam0")
    ends, vias = session_ends(run.session)
    xs = [p.x for p in board.pads]
    ys = [p.y for p in board.pads]
    assert all(min(xs) - MM <= x <= max(xs) + MM and min(ys) - MM <= y <= max(ys) + MM for _, x, y in vias)
    pads: dict[str, list[Any]] = {}
    for pad in board.pads:
        pads.setdefault(pad.net, []).append(pad)
    points: dict[str, Counter[tuple[int, int]]] = {}
    for net, x, y in ends + vias:
        points.setdefault(net, Counter())[(x, y)] += 1
    landed = 0
    for net, x, y in ends:
        on_pad = any(p.box.holds(x, y) for p in pads.get(net, []))
        landed += on_pad or points[net][(x, y)] > 1
    share = landed / len(ends)
    print(f"session wire ends that land: {landed} of {len(ends)} ({100 * share:.2f} %)")
    assert share > 0.99


def session_ends(session: str) -> tuple[list[tuple[str, int, int]], list[tuple[str, int, int]]]:
    """Every wire's two ends and every via of a session, in board nm (y turned over, "um 10")."""
    tree = parse(session)
    network = child(child(tree, "routes"), "network_out")
    ends, vias = [], []
    for net in children(network, "net"):
        name = words(net)[0]
        for via in children(net, "via"):
            texts = words(via)
            vias.append((name, round(float(texts[1]) * 100), round(-float(texts[2]) * 100)))
        for wire in children(net, "wire"):
            for path in children(wire, "path"):
                values = [float(v) * 100 for v in words(path)[2:]]
                for x, y in ((values[0], values[1]), (values[-2], values[-1])):
                    ends.append((name, round(x), round(-y)))
    return ends, vias


T4_FOLDER = repo_root() / "build" / "loom-vias" / "m7c-t4"


def test_the_sheet_names_what_it_left_out() -> None:
    """B947: a saved folder's placement of a board not in today's set is named on the sheet, never silent."""
    result = viasheet.FolderRead({}, [], [], [], [], ["gone control"])
    ga = gate_ga([])
    assert "left out (not in today's set): gone control" in viasheet.sheet_md("x", result, ga)
    assert "left out (not" not in viasheet.sheet_md("x", viasheet.FolderRead({}, [], [], [], []), ga)


@pytest.mark.skipif(not (T4_FOLDER / "runs.jsonl").exists(), reason="build/ has no M7c-T4 run folder")
@needs_kicad
def test_the_real_placements_of_m7c_t4_split_their_vias_net_by_net() -> None:
    """The first real run (cloud, 2026-11-17): the read half's split holds per net on One-Air-Max's four
    placements (check_via_sum runs inside), and every via lies on a connection's path: none unassigned, no
    drawn connection without a path (One-Air-Max seed 2's Net-(U8-OSCI) was one of the reader's gaps: a track
    running straight over a pad). The folder holds a fifth placement, of a board no longer used since 2026-11
    (BACKLOG B947): the reader leaves it out."""
    result = viasheet.read_folder(T4_FOLDER)
    assert not result.void and not result.waiting
    assert len(result.left_out) == 1 and result.left_out[0].endswith(" control")
    assert [p["name"] for p in result.placements] == [
        "one-air-max control",
        "one-air-max seed 1",
        "one-air-max seed 2",
        "one-air-max seed 3",
    ]
    for p in result.placements:
        given = sum(r["loom_vias"] for r in p["item2_by_net"]["rows"])
        assert given == p["loom_vias"] == p["runs"]["track_list_vias"]
        assert p["unassigned"] == {} and p["no_path"] == [] and p["void_reasons"] == []


# --- the copper walk (net_graph, via_path) ---


def seg(x0: float, y0: float, x1: float, y1: float, layer: str = "F.Cu") -> Track:
    return Track(
        "segment", "N", layer, round(x0 * MM), round(y0 * MM), round(x1 * MM), round(y1 * MM), 0, 250_000
    )


def via_at(x: float, y: float, end_layer: str = "B.Cu") -> Track:
    point = (round(x * MM), round(y * MM))
    return Track("via", "N", "F.Cu", *point, *point, 0.0, 600_000, end_layer)


def pad_at(name: str, x: float, y: float, layers: tuple[str, ...] = ("F.Cu",)) -> Pad:
    half = MM // 2
    cx, cy = round(x * MM), round(y * MM)
    return Pad(name, "1", "N", frozenset(layers), cx, cy, Box(cx - half, cy - half, cx + half, cy + half))


COPPER = ["F.Cu", "In1.Cu", "B.Cu"]


def walk(tracks: list[Track], pads: list[Pad], reverse: bool = False) -> list[int] | None:
    steps = via_path(net_graph(tracks, pads, COPPER), [0], [1], tracks, reverse)
    return None if steps is None else [step.track for step in steps]


def test_a_track_that_ends_on_another_tracks_middle_joins_it() -> None:
    """The engine joins by overlap (RouteCopper::PutIn, CopperOverlaps), not only at ends: a real board's
    net had a track ending 17.7 um off another's centre line."""
    pads = [pad_at("A", 0, 0), pad_at("B", 10, 5)]
    near = 17_700 / MM
    tracks = [seg(0, 0, 10, 0), seg(5, near, 10, 5)]  # the second starts on the first's middle
    assert walk(tracks, pads) == []
    apart = [seg(0, 0, 10, 0), seg(5, 0.3, 10, 5)]  # 0.3 mm off: the copper (0.25 mm wide) does not meet
    assert walk(apart, pads) is None


def test_a_track_that_runs_straight_over_a_pad_joins_it() -> None:
    """One-Air-Max seed 2's Net-(U8-OSCI): a track crosses pad X1.2 with both ends outside its box."""
    pads = [pad_at("A", 0, 0), pad_at("B", 5, 0)]
    assert walk([seg(-2, 0, 2, 0), seg(3, 0, 7, 0)], pads) is None  # ends on no pad, and the two don't meet
    assert walk([seg(-2, 0, 7, 0)], pads) == []
    assert walk([seg(-2, 0, 7, 0, "B.Cu")], pads) is None  # the pads are on F.Cu only


def test_a_via_is_on_its_own_layers_only() -> None:
    pads = [pad_at("A", 0, 0), pad_at("B", 10, 0, ("B.Cu",))]
    down = [seg(0, 0, 5, 0), via_at(5, 0), seg(5, 0, 10, 0, "B.Cu")]
    assert walk(down, pads) == [1]
    blind = [seg(0, 0, 5, 0), via_at(5, 0, "In1.Cu"), seg(5, 0, 10, 0, "B.Cu")]
    assert walk(blind, pads) is None  # F.Cu to In1.Cu: it does not reach B.Cu


def test_of_two_chains_as_short_the_walk_takes_one_fixed_way() -> None:
    """A loop: A to B down and up through vias 1 and 2 (y 2), or through vias 4 and 5 (y -2). Both have as
    many steps; the walk takes the lowest numbers, the same every run; reversed, the other."""
    pads = [pad_at("A", 0, 0), pad_at("B", 10, 0)]
    tracks = [
        seg(0, 0, 2, 2),
        via_at(2, 2),
        via_at(8, 2),
        seg(0, 0, 2, -2),
        via_at(2, -2),
        via_at(8, -2),
        seg(2, 2, 8, 2, "B.Cu"),
        seg(2, -2, 8, -2, "B.Cu"),
        seg(8, 2, 10, 0),
        seg(8, -2, 10, 0),
    ]
    assert walk(tracks, pads) == [1, 2]
    assert [walk(tracks, pads) for _ in range(3)] == [[1, 2]] * 3
    assert walk(tracks, pads, reverse=True) == [4, 5]


def test_a_via_on_two_connections_paths_goes_to_the_first_drawn(counted: dict[str, Any]) -> None:
    """GND: c0 (R1.2 to C1.2) and c7 (R1.2 to C3.2, joined by other copper) both walk over c0's two vias;
    c0 was drawn first, so c7 gets none, though its path has 2."""
    data = placement()
    found = {f.c: f for f in _facts(data)}
    assert (found[0].vias, found[0].path_vias) == (2, 2)
    assert (found[7].vias, found[7].path_vias) == (0, 2)
    assert counted["loop_choice"] == 0 and counted["no_path"] == []


def _facts(data: PlacementInput) -> list[ConnectionFacts]:
    return _connection_facts(data)[0]


def test_a_partial_gate_says_so_and_decides_nothing(counted: dict[str, Any]) -> None:
    ga = gate_ga([counted, {"name": "x seed 1"}])
    lines = "\n".join(viasheet._ga_lines(ga))
    assert "**partial: 1 of the 2 rows the gate needs; no decision line applies yet.**" in lines
    assert "Decision line 3 would say (on these rows alone)" in lines
    assert "No single cause (line 4): not decided (partial); on these rows alone: no." in lines
    whole = "\n".join(viasheet._ga_lines(gate_ga([counted])))
    assert "partial" not in whole and "| Decision line 3 says |" in whole


# --- the new lines (B438, B433): each via's maker, the final vias and chains ---


def new_placement(text: str | None = None) -> PlacementInput:
    trace = read_trace(ex.new_trace_text() if text is None else text)
    return dataclasses.replace(placement(), trace=trace)


def test_an_older_trace_has_no_new_lines_and_reads_as_before(counted: dict[str, Any]) -> None:
    assert read_trace(ex.trace_text()).final is None
    assert counted["new_lines"] is None and counted["void_reasons"] == []


def test_the_new_lines_name_the_stage_that_drew_every_via() -> None:
    """UNDO's stage was not known (drawn twice); its two vias are the first pass's: the lay-again wrote none.
    OTHER (kept twice, no via) is known too: it carries nothing to explain. LEFTNET's via #999 was taken
    out, so it has no final line and no part in the count."""
    final = read_trace(ex.new_trace_text()).final
    assert final is not None and len(final.vias) == 13 and set(final.makers) == set(final.vias)
    assert final.makers[126].how == "first pass" and final.makers[106].how == "passes"
    assert final.makers[121].how == "clean-up" and final.planned_total == 3
    found = count_placement(new_placement())
    assert found["void_reasons"] == [] and found["stage_not_known"] == {"connections": 0, "vias": 0}
    assert found["item4_by_stage"] == {
        "first pass": {"connections": 5, "vias": 9},  # GND, CLEAN, THRU, OPEN, UNDO
        "passes": {"connections": 2, "vias": 2},  # SIG, and OTHER with none
        "clean-up": {"connections": 1, "vias": 2},
        JOINED: {"connections": 1, "vias": 0},
        LEFT: {"connections": 1, "vias": 0},
    }
    assert found["gate_ga"]["causes"] == count_placement(placement())["gate_ga"]["causes"]  # by hand above
    assert found["new_lines"] == {
        "final_vias": 13,
        "with_a_maker": 13,
        "walk_differs": 0,
        "walk_differs_vias": 0,
        "planned_vias": 3,
        "planned_vias_by_connection": 3,
        "connections": 10,
    }


def test_the_last_line_that_names_a_via_number_made_it() -> None:
    """A number comes back only after a put back took its piece away (a silent PutBack(best) too): the
    latest line wins. A kept fallback draw that puts a via back on its own spot keeps its maker."""
    first = ex.try_line(0, "A", ("U1.1", "U2.1"), "first_pass", "kept", 1)
    later = ex.try_line(1, "A", ("U1.2", "U2.2"), "pass", "kept", 1, run=1)
    draw = {"ev": "draw", "c": 2, "net": "A", "from": "U1.3", "to": "U2.3", "vias": 1, "kept": True}
    lines = [
        first.replace('"taken_out_nets": []', '"taken_out_nets": [], "new_vias": [5, 6]'),
        json.dumps({"ev": "stage", "name": "first_pass", "left": [1, 2]}),
        later.replace('"taken_out_nets": []', '"taken_out_nets": [], "new_vias": [6]'),
        json.dumps({"ev": "stage", "name": "passes", "left": [2]}),
        json.dumps({"ev": "stage", "name": "clean_up", "left": [2]}),
        json.dumps(draw | {"new_vias": [8], "same_vias": [5, 7]}),
        json.dumps({"ev": "stage", "name": "fallback", "left": []}),
        *[
            json.dumps({"ev": "final_via", "id": v, "net": "A", "x_nm": v, "y_nm": 0, "made_for": -1})
            for v in (6, 7, 8)
        ],
    ]
    for c in range(3):
        ends = {"from": f"U1.{c + 1}", "to": f"U2.{c + 1}"}
        final = {"ev": "final", "c": c, "net": "A", **ends, "state": "joined"}
        lines.append(json.dumps(final | {"chain_vias": [], "planned_vias": 0}))
    makers = read_trace("\n".join(lines)).final
    assert makers is not None
    assert {v: (m.how, m.c) for v, m in makers.makers.items()} == {
        6: ("passes", 1),
        7: ("first pass", 0),  # #5 went out and came back as #7
        8: (FALLBACK, 2),
    }


def test_a_via_no_line_drew_voids_the_placement_and_says_which() -> None:
    text = ex.new_trace_text().replace('"new_vias": [133]', '"new_vias": []')
    found = count_placement(new_placement(text))
    assert found["void_reasons"] == [
        "1 final vias that no trace line drew, so their stage is not known (THRU #133)"
    ]
    assert found["stage_not_known"] == {"connections": 1, "vias": 1}


def _with_a_join(
    chain_has_it: bool,
    *,
    kept_unjoined: bool = False,
    join_line: bool = True,
    pour_mark: bool = True,
) -> str:
    """The made-up trace with THRU's one via turned into a power or ground join's via (B711): a `pour_join`
    line first made it (`join_line`), its `final_via` line says `"pour": true` (`pour_mark`), and no try
    wrote it. `kept_unjoined`: the fill check found it not joined and kept it (a `pour_unjoined` line)."""
    out = []
    for text in ex.new_trace_text().splitlines():
        line = json.loads(text)
        if line["ev"] == "route":
            join = {"ev": "pour_join", "pad": "P1.1", "net": "THRU", "end": "via", "placed": True}
            if join_line:
                out.append(json.dumps(join | {"new_vias": [133]}))
            if join_line and kept_unjoined:
                kept = {"ev": "pour_unjoined", "pad": "P1.1", "via": 133, "then": "via_kept_unjoined"}
                out.append(json.dumps(kept))
        if line["ev"] == "try" and line["new_vias"] == [133] and join_line:
            line["new_vias"] = []
        if line["ev"] == "final_via" and line["id"] == 133 and pour_mark:
            line["pour"] = True
        if line["ev"] == "final" and line["c"] == 4 and not chain_has_it:
            line["chain_vias"], line["chain_came_on"] = [], []
        out.append(json.dumps(line))
    return "\n".join(out) + "\n"


@pytest.mark.parametrize("chain_has_it", [True, False])
def test_a_join_via_is_counted_apart_and_voids_nothing(chain_has_it: bool) -> None:
    """A join's via is made by a `pour_join` line, belongs to no connection and is on no connection's path
    unless a chain happens to run over it: before B711 it was "no trace line drew it" or "on no connection's
    path". Now it is down to a pour: counted apart, and the sum per net still holds."""
    found = count_placement(new_placement(_with_a_join(chain_has_it)))
    assert found["void_reasons"] == [] and found["unassigned"] == {}
    assert found["pour_vias"] == 1 and found["pour_vias_by_net"] == {"THRU": 1}
    assert found["pour_vias_kept_unjoined"] == 0 and found["pour_vias_per_pad_max"] == 1
    assert found["loom_vias"] == count_placement(new_placement())["loom_vias"]  # still in the route's vias
    thru = next(f for f in _facts(new_placement(_with_a_join(chain_has_it))) if f.net == "THRU")
    assert thru.vias == 0  # not one of the connection's vias


@pytest.mark.parametrize("chain_has_it", [True, False])
def test_a_join_via_the_fill_check_kept_unjoined_is_not_down_to_a_pour(chain_has_it: bool) -> None:
    """The fill check kept the via as routing (`pour_unjoined`, `via_kept_unjoined`): it stands, in no
    connection's count, but it is not "down to a pour". It has its own count; the per-net sum still holds."""
    data = new_placement(_with_a_join(chain_has_it, kept_unjoined=True))
    found = count_placement(data)
    assert found["void_reasons"] == [] and found["unassigned"] == {}
    assert found["pour_vias"] == 0 and found["pour_vias_by_net"] == {}
    assert found["pour_vias_kept_unjoined"] == 1 and found["pour_vias_kept_unjoined_by_net"] == {"THRU": 1}
    assert found["pour_vias_per_pad_max"] == 1
    assert next(f for f in _facts(data) if f.net == "THRU").vias == 0


def test_the_other_unjoined_ends_of_a_join_do_not_keep_a_via() -> None:
    """A `pour_unjoined` line whose `then` is not `via_kept_unjoined` (the via was taken out) names no
    standing via as kept: only the line's own word counts."""
    text = _with_a_join(True, kept_unjoined=True).replace("via_kept_unjoined", "taken_out")
    found = count_placement(new_placement(text))
    assert found["pour_vias"] == 1 and found["pour_vias_kept_unjoined"] == 0


def _two_joins(first: list[int], second: list[int]) -> PlacementInput:
    """A made-up trace with two `pour_join` lines of one pad name ("U1.EP": a footprint can repeat a pad
    number, and two parts can share a reference) that made the given vias, all standing, each `"pour"`."""
    ids = first + second
    lines = [
        json.dumps({"ev": "pour_join", "pad": "U1.EP", "end": "via", "placed": True, "new_vias": first}),
        json.dumps({"ev": "pour_join", "pad": "U1.EP", "end": "via", "placed": True, "new_vias": second}),
        json.dumps({"ev": "stage", "name": "pour_joins", "left": []}),
        *[
            json.dumps(
                {"ev": "final_via", "id": v, "net": "A", "x_nm": v, "y_nm": 0, "made_for": -1, "pour": True}
            )
            for v in ids
        ],
        json.dumps({"ev": "final", "c": 0, "net": "A", "from": "U1.1", "to": "U2.1", "state": "joined"}),
    ]
    return dataclasses.replace(placement(), trace=read_trace("\n".join(lines)))


def test_two_pads_with_one_name_are_two_pads_for_the_most_vias_one_pad_got() -> None:
    assert _most_per_pad(_two_joins([6], [7])) == 1  # two pads, one via each, though the names are equal
    assert _most_per_pad(_two_joins([6, 7], [8])) == 2  # one pad did get two
    assert _most_per_pad(placement()) == 0  # an older trace


def test_the_most_vias_one_pad_got_counts_only_vias_that_stand() -> None:
    data = _two_joins([6, 7], [8])
    final = data.trace.final
    assert final is not None
    standing = dataclasses.replace(final, vias={k: v for k, v in final.vias.items() if k != 7})
    gone = dataclasses.replace(data, trace=dataclasses.replace(data.trace, final=standing))
    assert _most_per_pad(gone) == 1


def test_the_self_check_wants_the_pour_mark_and_the_join_line_to_agree() -> None:
    """A via marked `"pour": true` that no `pour_join` line made, and a via a `pour_join` line made that
    stands without the mark, each void the placement and are named."""
    no_join_line = count_placement(new_placement(_with_a_join(True, join_line=False)))
    assert no_join_line["void_reasons"] == [
        "1 final vias where the `pour` mark and the `pour_join` line that made it disagree (THRU #133)"
    ]
    no_mark = count_placement(new_placement(_with_a_join(True, pour_mark=False)))
    assert no_mark["void_reasons"] == no_join_line["void_reasons"]
    assert count_placement(new_placement(_with_a_join(True)))["void_reasons"] == []


def test_the_sheets_words_on_the_join_vias() -> None:
    """With none, no words; with joined vias and kept ones, both counts by net (net, then count: as the
    unassigned list) and the most one pad got."""
    assert viasheet._pour_words(count_placement(new_placement())) == ""
    one = viasheet._pour_words(count_placement(new_placement(_with_a_join(True))))
    assert one == (
        "; vias down to a pour (a join's, a fill joins it; counted apart, in no connection's count) "
        "1 (THRU 1)"
        "; join vias kept though no fill joins them (counted apart too) 0, at most 1 for one pad"
    )
    kept = viasheet._pour_words(count_placement(new_placement(_with_a_join(True, kept_unjoined=True))))
    assert "down to a pour (a join's, a fill joins it; counted apart, in no connection's count) 0;" in kept
    assert "kept though no fill joins them (counted apart too) 1 (THRU 1), at most 1 for one pad" in kept


def test_a_trace_with_no_joins_counts_no_vias_down_to_a_pour(counted: dict[str, Any]) -> None:
    assert counted["pour_vias"] == 0 and counted["pour_vias_per_pad_max"] == 0
    found = count_placement(new_placement())
    assert found["pour_vias"] == 0 and found["pour_vias_by_net"] == {}


def test_a_join_line_makes_its_vias_and_is_one_pad() -> None:
    lines = [
        json.dumps({"ev": "pour_join", "pad": "U1.1", "end": "via", "placed": True, "new_vias": [6, 7]}),
        json.dumps({"ev": "stage", "name": "pour_joins", "left": []}),
        *[
            json.dumps(
                {"ev": "final_via", "id": v, "net": "A", "x_nm": v, "y_nm": 0, "made_for": -1, "pour": True}
            )
            for v in (6, 7)
        ],
        json.dumps({"ev": "final", "c": 0, "net": "A", "from": "U1.1", "to": "U2.1", "state": "joined"}),
    ]
    final = read_trace("\n".join(lines)).final
    assert final is not None and final.join_vias == ((6, 7),)
    assert {v: (m.how, m.c) for v, m in final.makers.items()} == {6: (POUR_JOIN, -1), 7: (POUR_JOIN, -1)}
    assert all(via.is_pour for via in final.vias.values())


def test_final_lines_that_are_not_the_track_list_void_the_placement() -> None:
    lines = ex.new_trace_text().splitlines()
    dropped = [
        line
        for line in lines
        if '"id": 133' not in line
        and '"c": 7, "net": "GND", "from": "R1.2", "to": "C3.2", "state"' not in line
    ]
    found = count_placement(new_placement("\n".join(dropped)))
    assert found["void_reasons"] == [
        "1 vias on no connection's path (THRU)",  # its chain can't be read without its final_via line
        "1 drawn connections with no path and no known fact: c7 (GND)",  # no final line: not joined
        "1 vias of the track list have no final_via line",
        "1 connections whose final chain names a via not in the final copper ([4])",
        "the final lines name 9 connections, the route line 10",
    ]


def test_with_the_new_lines_one_connection_can_hold_two_causes() -> None:
    facts = ConnectionFacts(0, "n", 2, "several stages", True, [1], 2, via_hows=("first pass", "passes"))
    assert connection_parts(facts) == {"d": 1, "b": 1}
    assert connection_parts(dataclasses.replace(facts, hops=[0])) == {"c": 2}  # (c) by shape takes all
    unknown = dataclasses.replace(facts, via_hows=("first pass", "stage not known"))
    assert connection_parts(unknown) == {"d": 1, "stage not known": 1}


def test_the_engines_chain_gives_the_path_where_the_walk_would_differ() -> None:
    """CLEAN: the final line says its chain holds only its first via (made up: as a loop could make the
    engine's walk differ from the tool's). The path is the engine's; the other via goes unassigned, and the
    sheet says the walk differs."""
    text = ex.new_trace_text().replace('"chain_vias": [111, 113]', '"chain_vias": [111]')
    found = count_placement(new_placement(text))
    assert (found["new_lines"]["walk_differs"], found["new_lines"]["walk_differs_vias"]) == (1, 1)
    assert found["unassigned"] == {"CLEAN": 1}


def test_the_hops_are_read_along_the_engines_chain_and_never_guessed() -> None:
    """SIG's pair hops over OTHER's F.Cu track (b). If the engine's chain came to its first via along B.Cu,
    the straight line between the vias is read on B.Cu, where nothing is crossed: (c), whatever the walk says.
    A chain with no `chain_came_on` has no hops: SIG and the other pairs on a shared layer are "unread"."""
    sig = '"c": 1, "net": "SIG", "from": "R2.1", "to": "C2.1", "state": "joined", "chain_vias": [106, 108], '
    on_back = ex.new_trace_text().replace(
        sig + '"chain_came_on": ["F.Cu", "B.Cu"]', sig + '"chain_came_on": ["B.Cu", "F.Cu"]'
    )
    facts = {f.c: f for f in _facts(new_placement(on_back))}
    assert (facts[1].hops, facts[1].cause) == ([0], "c")
    assert {f.c: f.cause for f in _facts(new_placement())}[1] == "b"
    lines = [json.loads(line) for line in ex.new_trace_text().splitlines()]
    bare = "\n".join(json.dumps({k: v for k, v in line.items() if k != "chain_came_on"}) for line in lines)
    found = {f.c: f for f in _facts(new_placement(bare))}
    assert found[1].hops is None and found[1].cause == "unread"
    assert found[4].cause == "d"  # THRU: one via, no hops needed


def test_the_sheet_says_what_the_new_lines_gave() -> None:
    new = "\n".join(viasheet._shape_lines(count_placement(new_placement())))
    assert "the plan's vias: 3" in new and "13 of 13 final vias have the line that drew them" in new
    old = "\n".join(viasheet._shape_lines(count_placement(placement())))
    assert "no `final` lines" in old and "planned vias: not in this trace" in old
