"""DRC findings compared by their items (L1-T8b, BACKLOG B617). No engine."""

from __future__ import annotations

from launch_examples import finding
from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from d1demo.findingkeys import (
    APART_POUR,
    APART_TRACKS,
    COUNTED,
    apart_by_file,
    apart_by_kinds,
    by_type,
    copper_findings,
    counts_as_copper,
    key_of,
    mark_old_tracks,
    names_a_uuid_item,
    new_findings,
    old_track_kind,
    readings_disagree,
    said,
)


def proto_finding(
    kind: str, severity: pb.Finding.Severity.ValueType, *items: tuple[str, str], layer: int = 0
) -> pb.Finding:
    """A finding of the engine's report: each item is ("refdes", "R5") or ("uuid", "8f0c...")."""
    found = pb.Finding(type=kind, severity=severity, layer=layer)
    for ref, value in items:
        found.items.add(**{ref: value})
    return found


ERROR, WARNING = pb.Finding.SEVERITY_ERROR, pb.Finding.SEVERITY_WARNING


def test_the_same_count_of_findings_on_other_items_is_all_new() -> None:
    # B617: 24 clearance findings on the shipped board (tracks against pads), 25 after our placement (pads).
    before = [finding("clearance", "R1", f"uuid:old-{n}") for n in range(24)]
    after = [finding("clearance", f"R{n}", f"R{n + 100}") for n in range(25)]
    assert len(new_findings(before, after)) == 25
    # 24 after, on other items: the same count, and all 24 are new.
    assert len(new_findings(before, after[:24])) == 24


def test_findings_on_the_same_items_are_not_new() -> None:
    before = [finding("clearance", "R1", "R2"), finding("shorting_items", "U1", "uuid:a")]
    assert new_findings(before, list(reversed(before))) == []


def test_one_more_finding_of_one_key_is_one_new_finding() -> None:
    # Two pads of one part against one other part: the report names the parts, so the key is one.
    before = [finding("clearance", "R1", "R2")]
    after = [finding("clearance", "R1", "R2"), finding("clearance", "R1", "R2")]
    assert new_findings(before, after) == [finding("clearance", "R1", "R2")]


def test_the_layer_and_the_type_are_part_of_the_key() -> None:
    base = finding("clearance", "R1", "R2", layer=0)
    assert key_of(base) != key_of(finding("clearance", "R1", "R2", layer=31))
    assert key_of(base) != key_of(finding("hole_clearance", "R1", "R2", layer=0))
    assert new_findings([base], [finding("clearance", "R1", "R2", layer=31)]) != []


def test_findings_that_went_away_are_not_new() -> None:
    assert new_findings([finding("clearance", "R1", "R2")], []) == []


def test_a_finding_that_names_a_track_names_a_uuid_item() -> None:
    assert names_a_uuid_item(finding("clearance", "R1", "uuid:abc"))
    assert not names_a_uuid_item(finding("clearance", "R1", "R2"))


def test_the_report_gives_items_as_refdes_or_uuid() -> None:
    report = pb.CheckReport(
        findings=[proto_finding("clearance", ERROR, ("refdes", "R5"), ("uuid", "8f0c"), layer=31)]
    )
    assert copper_findings(report) == [finding("clearance", "R5", "uuid:8f0c", layer=31)]


def test_only_copper_findings_that_count_are_kept() -> None:
    report = pb.CheckReport(
        findings=[
            proto_finding("clearance", ERROR, ("refdes", "R1")),
            proto_finding("clearance", WARNING, ("refdes", "R2")),  # a warning of an error type: not counted
            proto_finding("track_dangling", WARNING, ("uuid", "t1")),  # any severity for the dangling types
            proto_finding("silk_overlap", ERROR, ("refdes", "R3")),  # not a copper type
        ]
    )
    kept = copper_findings(report)
    assert [record["type"] for record in kept] == ["clearance", "track_dangling"]
    assert counts_as_copper(report.findings[0]) and not counts_as_copper(report.findings[1])


def test_said_and_by_type() -> None:
    records = [finding("clearance", "a"), finding("clearance", "b"), finding("hole_clearance", "c")]
    assert by_type(records) == {"clearance": 2, "hole_clearance": 1}
    assert said(records) == "clearance 2, hole_clearance 1"
    assert said([]) == "none"


# --- old tracks (B780): L1-P1's rule by the item IDs of the board as given ---

LOCKS = {"t-open": False, "v-open": False, "t-locked": True}


def test_a_finding_with_an_old_unlocked_track_or_via_is_set_apart() -> None:
    assert old_track_kind(finding("clearance", "R1", "uuid:t-open"), LOCKS) == "unlocked"
    assert old_track_kind(finding("hole_clearance", "uuid:V-OPEN", "R2"), LOCKS) == "unlocked"  # any case


def test_one_locked_old_track_among_the_items_makes_the_finding_count() -> None:
    assert old_track_kind(finding("clearance", "R1", "uuid:t-locked"), LOCKS) == "locked"
    assert old_track_kind(finding("clearance", "uuid:t-open", "uuid:t-locked"), LOCKS) == "locked"


def test_a_finding_of_parts_or_of_an_item_the_board_does_not_have_is_no_track() -> None:
    assert old_track_kind(finding("clearance", "R1", "R2"), LOCKS) == "none"
    assert old_track_kind(finding("clearance", "R1", "uuid:a-pour"), LOCKS) == "none"


def test_marking_leaves_the_key_as_it_was() -> None:
    before = finding("clearance", "R1", "uuid:t-open")
    [after] = mark_old_tracks([before], LOCKS)
    assert after["old_track"] == "unlocked" and key_of(after) == key_of(before)


# --- the engine's item kinds and locks (L1-T8c, B723, B832) ---


def proto_with_kinds(kind: str, *items: tuple[str, str, int, bool, bool]) -> pb.Finding:
    """A finding whose items carry `DrcItem`s: each is (ref, value, kind, locked, fill_pending)."""
    found = pb.Finding(type=kind, severity=ERROR)
    for ref, value, item_kind, locked, pending in items:
        found.items.add(**{ref: value})
        found.drc_items.add(kind=item_kind, locked=locked, fill_pending=pending)
    return found


def test_a_record_keeps_its_items_kinds_locks_and_fill_flags() -> None:
    found = proto_with_kinds(
        "clearance",
        ("refdes", "R1", pb.DrcItem.KIND_PAD, False, False),
        ("uuid", "t1", pb.DrcItem.KIND_TRACK, True, False),
        ("uuid", "z1", pb.DrcItem.KIND_ZONE, False, True),
    )
    (record,) = copper_findings(pb.CheckReport(findings=[found]))
    assert record["drc_items"] == [
        {"kind": "KIND_PAD", "locked": False, "fill_pending": False},
        {"kind": "KIND_TRACK", "locked": True, "fill_pending": False},
        {"kind": "KIND_ZONE", "locked": False, "fill_pending": True},
    ]
    assert key_of(record) == ("clearance", ("R1", "uuid:t1", "uuid:z1"), 0)  # the key does not read them


def test_a_finding_from_an_engine_with_no_kinds_has_no_such_field() -> None:
    (record,) = copper_findings(
        pb.CheckReport(findings=[proto_finding("clearance", ERROR, ("refdes", "R1"))])
    )
    assert "drc_items" not in record and apart_by_kinds(record) is None


def test_the_kinds_rule_is_the_placement_checks_rule() -> None:
    def read(*items: tuple[int, bool, bool]) -> str | None:
        found = proto_with_kinds(
            "clearance",
            *(("uuid", f"i{n}", kind, locked, pending) for n, (kind, locked, pending) in enumerate(items)),
        )
        return apart_by_kinds(copper_findings(pb.CheckReport(findings=[found]))[0])

    unlocked_track = (pb.DrcItem.KIND_TRACK, False, False)
    assert read(unlocked_track) == APART_TRACKS
    assert read((pb.DrcItem.KIND_ARC_TRACK, False, False)) == APART_TRACKS
    assert read((pb.DrcItem.KIND_VIA, False, False)) == APART_TRACKS
    assert read((pb.DrcItem.KIND_VIA, True, False)) == COUNTED
    assert read(unlocked_track, (pb.DrcItem.KIND_VIA, True, False)) == COUNTED  # one locked among them
    assert read((pb.DrcItem.KIND_ZONE, False, True)) == APART_POUR
    assert read((pb.DrcItem.KIND_TEARDROP, False, True)) == APART_POUR
    assert read((pb.DrcItem.KIND_ZONE, False, False)) == COUNTED
    assert read((pb.DrcItem.KIND_PAD, False, True)) == COUNTED  # a pad is not a pour, whatever its flag
    assert read((pb.DrcItem.KIND_ZONE, False, True), (pb.DrcItem.KIND_TRACK, True, False)) == COUNTED
    assert read((pb.DrcItem.KIND_ZONE, False, True), unlocked_track) == APART_TRACKS


def test_the_file_reading_stays_for_a_record_made_before_the_kinds() -> None:
    marked = mark_old_tracks([finding("clearance", "R1", "uuid:t1")], {"t1": False})[0]
    assert apart_by_file(marked) == APART_TRACKS and apart_by_kinds(marked) is None
    assert apart_by_file(finding("clearance", "R1", "uuid:t1")) is None
    locked = mark_old_tracks([finding("clearance", "R1", "uuid:t1")], {"t1": True})[0]
    assert apart_by_file(locked) == COUNTED


def test_the_two_readings_differ_only_on_a_track_the_file_knows() -> None:
    kinds = [{"kind": "KIND_TRACK", "locked": False, "fill_pending": False}]
    base = {**finding("clearance", "R1", "uuid:t1"), "drc_items": kinds}
    assert not readings_disagree({**base, "old_track": "unlocked"})
    assert readings_disagree({**base, "old_track": "locked"})
    assert not readings_disagree({**base, "old_track": "none"})  # no ID in the file: it can not see the track
    assert not readings_disagree(base)
