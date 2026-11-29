"""DRC findings compared by their items (L1-T8b, BACKLOG B617; the L1 plan's exit check 2d and 2e).

The bar used to compare counts by type: 25 new clearance findings against 24 shipped ones read as "1 new",
though none of the 25 was one of the 24. Now a finding is known by the same key the engine's own
`kernel::FindingSet` uses (kernel/FindingSet.hpp, `KeyOf`): its type, every item it names (in the order the
report gives them: KiCad's ID order), and its layer. Not the nets, not the place, not the message.

What the report gives of an item (proto `Finding.items`, `ItemRef`): a part's refdes for anything that belongs
to a part (a pad too: BACKLOG B662), the KiCad ID of any other item (a track, a via, a pour, a drawing). A
record here writes the first as `R5` and the second as `uuid:<id>`.

What this key can not tell (the bar's table says so):
- two findings between the same two parts at different pads have one key (the report names a pad's part);
  the count per key still counts them, so one more is seen, but a swap of one for another is not;
- a track or via Loom drew has an ID the board as given does not have, so every finding that names one is
  "new" (that is the point), and nothing says which kind of item an ID is: a finding of a pour
  (starved_thermal) and a finding of a track look the same;
- items whose IDs the file shares or leaves at zero (BACKLOG B612) collapse into one key.
"""

from __future__ import annotations

from collections import Counter
from typing import Any

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from d1demo.bartable import ANY_SEVERITY_TYPES, COPPER_TYPES

# A finding as a record: {"type": "clearance", "layer": 0, "items": ["R5", "uuid:8f0c..."]}.
Record = dict[str, Any]
Key = tuple[str, tuple[str, ...], int]
UUID_PREFIX = "uuid:"


def item_name(item: pb.ItemRef) -> str:
    """An item as a record writes it: a part's refdes, or `uuid:` and the KiCad ID."""
    kind = item.WhichOneof("ref")
    if kind == "refdes":
        return str(item.refdes)
    if kind == "uuid":
        return UUID_PREFIX + str(item.uuid)
    return f"{kind}:{getattr(item, kind) if kind else ''}"


def counts_as_copper(finding: pb.Finding) -> bool:
    """Whether the bar counts this finding as a copper finding of M7b's check 4: of one of COPPER_TYPES, and
    an error, or of any severity for the types in ANY_SEVERITY_TYPES (bartable.py's rule)."""
    if finding.type not in COPPER_TYPES:
        return False
    return finding.type in ANY_SEVERITY_TYPES or finding.severity == pb.Finding.SEVERITY_ERROR


def drc_item_facts(finding: pb.Finding) -> list[dict[str, Any]]:
    """What the engine says of each item of a DRC finding (proto `DrcItem`, B723): its kind (the enum's name),
    its lock and whether its pour waits for a refill. Empty for an engine that sends none."""
    return [
        {
            "kind": pb.DrcItem.Kind.Name(item.kind),
            "locked": item.locked,
            "fill_pending": item.fill_pending,
        }
        for item in finding.drc_items
    ]


def copper_findings(report: pb.CheckReport) -> list[Record]:
    """The copper findings of a DRC report as records, in the report's order. A record keeps its items' kinds
    (`drc_items`) when the engine gave them: line 2e reads them (the key does not)."""
    records: list[Record] = []
    for finding in report.findings:
        if not counts_as_copper(finding):
            continue
        record: Record = {
            "type": finding.type,
            "layer": finding.layer,
            "items": [item_name(item) for item in finding.items],
        }
        if facts := drc_item_facts(finding):
            record["drc_items"] = facts
        records.append(record)
    return records


def key_of(record: Record) -> Key:
    """A record's key: its type, its items (in the report's order) and its layer."""
    return (str(record["type"]), tuple(record["items"]), int(record["layer"]))


def new_findings(before: list[Record], after: list[Record]) -> list[Record]:
    """The records of `after` that `before` does not hold: by key, and by count per key (three findings of one
    key after, two before: one is new). In `after`'s order, the later ones of a key being the new ones."""
    left = Counter(key_of(record) for record in before)
    fresh: list[Record] = []
    for record in after:
        key = key_of(record)
        if left[key] > 0:
            left[key] -= 1
        else:
            fresh.append(record)
    return fresh


def names_a_uuid_item(record: Record) -> bool:
    """Whether the finding names an item that is not a part's (a track, a via, a pour or a drawing)."""
    return any(str(item).startswith(UUID_PREFIX) for item in record["items"])


# What a finding's items say of the board's old tracks (the value of a record's "old_track").
UNLOCKED = "unlocked"  # an old track, arc or via names it, and none of those is locked: the route clears it
LOCKED = "locked"  # an old track, arc or via that is locked names it: it stays at a route
NO_TRACK = "none"  # no item is one of the board's old tracks, arcs or vias


def old_track_kind(record: Record, locks: dict[str, bool]) -> str:
    """L1-P1's rule (kicad/PlacedCopperCheck.cpp, `FindTracks`), by the item IDs of the board as given: one
    locked track, arc or via among the items makes the finding LOCKED; else one unlocked makes it UNLOCKED;
    else NO_TRACK. `locks` is `boardfile.track_locks` of the board as given (ID to locked)."""
    found = NO_TRACK
    for item in record["items"]:
        text = str(item)
        if not text.startswith(UUID_PREFIX):
            continue
        locked = locks.get(text[len(UUID_PREFIX) :].lower())
        if locked is None:
            continue
        if locked:
            return LOCKED
        found = UNLOCKED
    return found


def mark_old_tracks(records: list[Record], locks: dict[str, bool]) -> list[Record]:
    """The records with an "old_track" value each (the key does not read it)."""
    return [{**record, "old_track": old_track_kind(record, locks)} for record in records]


# --- the same rule by the engine's own item kinds (B723, B832) ---

_TRACK_KINDS = frozenset(
    pb.DrcItem.Kind.Name(kind)
    for kind in (pb.DrcItem.KIND_TRACK, pb.DrcItem.KIND_ARC_TRACK, pb.DrcItem.KIND_VIA)
)
_POUR_KINDS = frozenset(
    pb.DrcItem.Kind.Name(kind) for kind in (pb.DrcItem.KIND_ZONE, pb.DrcItem.KIND_TEARDROP)
)

# What line 2e does with a finding after a placement.
APART_TRACKS = "old tracks"  # set apart: an unlocked old track, arc or via names it; the route clears it
APART_POUR = "pour"  # set apart: a pour whose fill waits for a refill names it; the refill redraws it
COUNTED = "counted"  # judged: nothing sets it apart, or one locked track or via names it


def track_kind_by_kinds(record: Record) -> str | None:
    """The same answer as `old_track_kind`, from the item kinds the engine gave (`drc_items`): LOCKED when
    one track, arc track or via among the items is locked (`kicad/PlacedCopperCheck.cpp`, `FindTracks`:
    that stays at a route), else UNLOCKED when one is, else NO_TRACK. None for a record with no kinds."""
    items = record.get("drc_items")
    if not items:
        return None
    found = NO_TRACK
    for item in items:
        if item["kind"] in _TRACK_KINDS:
            if item["locked"]:
                return LOCKED
            found = UNLOCKED
    return found


def apart_by_kinds(record: Record) -> str | None:
    """Line 2e's reading of one finding by the engine's item kinds: APART_TRACKS when an old track or via
    names it and none of those is locked; else APART_POUR when a pour whose fill is pending names it; else
    COUNTED (also with one locked track or via). None for a record with no kinds (an older run)."""
    tracks = track_kind_by_kinds(record)
    if tracks is None:
        return None
    if tracks == LOCKED:
        return COUNTED
    if tracks == UNLOCKED:
        return APART_TRACKS
    pending = any(item["kind"] in _POUR_KINDS and item["fill_pending"] for item in record["drc_items"])
    return APART_POUR if pending else COUNTED


def apart_by_file(record: Record) -> str | None:
    """The reading of a run saved before the kinds existed: by the board file's IDs (`mark_old_tracks`).
    None for a record with no such mark."""
    marked = record.get("old_track")
    if marked is None:
        return None
    return APART_TRACKS if marked == UNLOCKED else COUNTED


def readings_disagree(record: Record) -> bool:
    """Whether the file's reading of the old tracks and the engine's kinds differ on this finding. A finding
    the file calls "none" is left out: the file cannot see a track that has no ID in it (KiCad 5.1's), which
    the kinds can. Only a track the file knows is compared."""
    marked, kinds = record.get("old_track"), track_kind_by_kinds(record)
    return marked in (UNLOCKED, LOCKED) and kinds is not None and marked != kinds


def by_type(records: list[Record]) -> dict[str, int]:
    """How many records of each type, sorted by type."""
    return dict(sorted(Counter(str(record["type"]) for record in records).items()))


def said(records: list[Record]) -> str:
    """The count by type in words: "clearance 3, hole_clearance 1"; "none" for no record."""
    found = by_type(records)
    return ", ".join(f"{kind} {count}" for kind, count in found.items()) or "none"
