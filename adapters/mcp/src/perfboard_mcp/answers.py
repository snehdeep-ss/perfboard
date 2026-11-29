"""What the tools say back, and the small rules behind them (D1-T16). Pure functions: no engine, no MCP.

Units at the tool edge: millimetres and degrees, as the AI views (docs/design/ai-views.md); the engine works
in nanometres and tenths of a degree. Every text answer stays under MAX_ANSWER_BYTES (exit check 18): views
are asked for fewer items until they fit, and `fit` cuts anything else with a note.
"""

from __future__ import annotations

import difflib
import fnmatch
import json
import re
from collections import Counter
from collections.abc import Sequence
from dataclasses import dataclass, field
from enum import IntEnum
from pathlib import Path
from typing import Any

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import publicname

MAX_ANSWER_BYTES = 4096
# Where save_board puts its copies, at the top of the folder the user gave perfboard (L1-T2).
SAVED_FOLDER = "perfboard-out"
NM_PER_MM = 1_000_000
# How many part names an answer lists before it only counts them.
MAX_NAMES = 20
# The short form of the part list (the user's answer to D1-T16b Q3): one row per part.
SHORT_COLUMNS = "part, x_mm, y_mm, rot_deg, side (T top, B bottom)"

# Pictures (the user's answer to D1-T16 Q3): 1,200 px by default; Claude shrinks anything over 1,568.
DEFAULT_PICTURE_PX = 1200
MAX_PICTURE_PX = 1568

# Room between parts for tracks and vias (D1c-T5): none by default, as in D1 (the user, D1c decision 9:
# on the whole multichannel board 1 mm routed 1 connection fewer and left a seed not legal). The AI may ask
# for it: with 1 mm One-Air-Max routed 1 connection more than the engineer's placement (D1c-T3). The engine
# takes 0 to 10 mm.
DEFAULT_GAP_MM = 0.0
MAX_GAP_MM = 10.0

# Time limits (Q5): the AI may ask for up to 30 minutes.
DEFAULT_PLACE_S = 60
DEFAULT_ROUTE_S = 600
MAX_JOB_S = 1800

# KiCad's layer numbers (third_party/kicad/include/layer_ids.h), by KiCad's standard names and their long
# forms. A board may rename its layers (ecc83's "top_cu"); the standard names always work.
_LAYERS: dict[str, int] = {
    "f.cu": 0,
    "b.cu": 2,
    **{f"in{i}.cu": 2 + 2 * i for i in range(1, 31)},
    "f.mask": 1,
    "b.mask": 3,
    "f.silks": 5,
    "f.silkscreen": 5,
    "b.silks": 7,
    "b.silkscreen": 7,
    "f.adhes": 9,
    "f.adhesive": 9,
    "b.adhes": 11,
    "b.adhesive": 11,
    "f.paste": 13,
    "b.paste": 15,
    "dwgs.user": 17,
    "user.drawings": 17,
    "cmts.user": 19,
    "user.comments": 19,
    "eco1.user": 21,
    "eco2.user": 23,
    "edge.cuts": 25,
    "margin": 27,
    "b.crtyd": 29,
    "b.courtyard": 29,
    "f.crtyd": 31,
    "f.courtyard": 31,
    "b.fab": 33,
    "f.fab": 35,
}


def mm(nm: int) -> str:
    """Nanometres as millimetres the way the views write them: at most 3 decimals, no trailing zeros."""
    text = f"{nm / NM_PER_MM:.3f}".rstrip("0").rstrip(".")
    return "0" if text == "-0" else text


def to_nm(millimetres: float) -> int:
    return round(millimetres * NM_PER_MM)


def layer_number(name: str) -> int:
    """A layer by KiCad's standard name (any case) or its number; ValueError names the known ones."""
    key = name.strip().lower()
    if key.isdigit():
        return int(key)
    if key in _LAYERS:
        return _LAYERS[key]
    raise ValueError(
        f"no layer named '{name}'; use KiCad's names: F.Cu, B.Cu, In1.Cu, ..., F.SilkS, B.SilkS, F.Mask, "
        "B.Mask, F.Paste, B.Paste, F.Fab, B.Fab, F.CrtYd, B.CrtYd, Edge.Cuts, Dwgs.User, Cmts.User"
    )


# The engine's words when its router's trial of its own tracks (the thermal check, the pour check) could not
# be undone exactly (kernel/SessionLoom.cpp, LoomPour.cpp): the engine stops the route with INTERNAL and the
# session is broken from then on (L1-F1, BACKLOG B771). The same in plain words, with the next steps.
TRIAL_NOT_UNDONE = "the trial import was not undone exactly"
TRIAL_NOT_UNDONE_NEXT = (
    "what happened: perfboard could not put the board back exactly after a trial of its own tracks, so it "
    "stopped rather than go on with a board it is not sure of. This session can't be used any more: open the "
    "board again with open_board. Routing this board again will stop the same way for now. Please send a "
    "bug_report (open the board again first, with include_board true) and say the route stopped here."
)


def engine_error_words(code: str, message: str) -> str:
    """The plain line to add after an engine error, if it is one the user needs told in plain words; else
    ""."""
    if code == "INTERNAL" and TRIAL_NOT_UNDONE in message:
        return TRIAL_NOT_UNDONE_NEXT
    return ""


def fit(text: str, limit: int = MAX_ANSWER_BYTES) -> str:
    """`text` cut to `limit` bytes (UTF-8) with a note, if it is longer."""
    data = text.encode()
    if len(data) <= limit:
        return text
    note = "\n... (cut to 4 KB: ask for fewer items)"
    kept = data[: limit - len(note.encode())].decode(errors="ignore")
    return kept + note


def seconds_to_ms(seconds: int, default_s: int) -> int:
    """A job's time limit: 0 means the default; at most MAX_JOB_S."""
    if seconds < 0 or seconds > MAX_JOB_S:
        raise ValueError(f"time_limit_s must be 0 (the default, {default_s} s) to {MAX_JOB_S}")
    return (seconds or default_s) * 1000


def gap_to_nm(gap_mm: float) -> int:
    """A placement job's gap between parts: 0 to MAX_GAP_MM."""
    if not 0 <= gap_mm <= MAX_GAP_MM:
        raise ValueError(f"gap_mm must be 0 (none) to {MAX_GAP_MM:g}; the default is {DEFAULT_GAP_MM:g}")
    return to_nm(gap_mm)


def picture_width(width_px: int) -> int:
    if width_px < 0 or width_px > MAX_PICTURE_PX:
        raise ValueError(f"width_px must be 0 (the default, {DEFAULT_PICTURE_PX}) to {MAX_PICTURE_PX}")
    return width_px or DEFAULT_PICTURE_PX


# The routers by the engine's names (RouteJob.router, M7-T6), as people read them.
# ROUTER_NAMES are the internal names (the bar's and the count sheets' tables); PUBLIC_ROUTER_NAMES are what a
# user or their AI reads in an answer (B687).
ROUTER_NAMES = {"freerouting": "Freerouting", "loom": "Loom"}
PUBLIC_ROUTER_NAMES = {"freerouting": "Freerouting", "loom": publicname.PUBLIC_NAME}


def router_name(report_router: str) -> str:
    """A route report's router ("loom 0.1") as people read it ("perfboard's in-house router": B687)."""
    engine_name = report_router.split(" ")[0]
    return PUBLIC_ROUTER_NAMES.get(engine_name, engine_name)


# A route that names Freerouting where there is none: the container image, which starts the adapter with
# --no-freerouting (BACKLOG B494).
NO_FREEROUTING = (
    "ROUTER_UNAVAILABLE: Freerouting is not in this build of perfboard (the container image). "
    "route_board uses perfboard's in-house router, the only one here: leave router out. To route with "
    "Freerouting, build perfboard from source (docs/build.md in perfboard's source)."
)


@dataclass(frozen=True)
class ExistingTracks:
    """What a route does with the board's own tracks, and why (the user's answer to D1-T16 Q4)."""

    clear: bool
    rip_up: bool
    used: str  # "keep", "clear" or "rip_up"
    why: str


def existing_tracks(mode: str, parts_moved: bool, router: str = "loom") -> ExistingTracks:
    """`auto`: start from an empty board if any part moved since the board's tracks were made (when it was
    opened, or by the last route: the old tracks no longer reach the moved pads, BACKLOG B155), else keep the
    tracks; or as the AI asked. Both routers keep or clear (Loom since M7b-T11); only Freerouting rips up, so
    Loom's `rip_up` is refused here, before the engine (the engine refuses it too, M7b-T11)."""
    if publicname.engine_router(router) == publicname.ENGINE_NAME and mode == "rip_up":
        raise ValueError(
            f"{publicname.PUBLIC_NAME} never rips up the board's tracks: "
            "use existing_tracks auto, keep or clear, or router freerouting"
        )
    if mode == "auto":
        if parts_moved:
            return ExistingTracks(True, False, "clear", "parts moved since the tracks were made")
        return ExistingTracks(False, False, "keep", "no part moved since the tracks were made")
    if mode == "keep":
        return ExistingTracks(False, False, "keep", "asked")
    if mode == "clear":
        return ExistingTracks(True, False, "clear", "asked")
    if mode == "rip_up":
        return ExistingTracks(False, True, "rip_up", "asked")
    raise ValueError("existing_tracks must be auto, keep, clear or rip_up")


@dataclass
class History:
    """The revisions after each change made through the adapter, from the board as opened (revision 0).

    The engine's undo goes to any earlier revision and is itself a new revision, so "undo the last N
    changes" means: go to the revision N changes back, and forget those N.
    """

    revisions: list[int] = field(default_factory=lambda: [0])

    def changed(self, revision: int) -> None:
        self.revisions.append(revision)

    def target(self, steps: int) -> int:
        """The revision `steps` changes back; ValueError if there aren't that many."""
        changes = len(self.revisions) - 1
        if changes == 0:
            raise ValueError("nothing to undo yet: no change was made since the board was opened")
        if steps < 1 or steps > changes:
            raise ValueError(f"steps must be 1 to {changes} (the changes made since the board was opened)")
        return self.revisions[-1 - steps]

    def undone(self, steps: int) -> None:
        del self.revisions[-steps:]


def list_boards(root: Path) -> list[str]:
    """The .kicad_pcb files under `root`, relative and sorted, without KiCad's backups and autosaves (saved
    copies under perfboard-out/ too)."""
    found = []
    for path in sorted(root.rglob("*.kicad_pcb")):
        relative = path.relative_to(root)
        if not all(is_listed(part) for part in relative.parts):
            continue
        found.append(relative.as_posix())
    return found


def is_listed(name: str) -> bool:
    """Whether a file or folder name may hold a board the user opens: not KiCad's backups and autosaves, nor a
    hidden name."""
    return not (name.endswith("-backups") or name.startswith(("_autosave", ".")))


def boards_answer(root: Path, limit: int = 60) -> str:
    """The user's boards by name; save_board's copies (under perfboard-out/) apart, in one line at the end:
    how many, and the newest. They open by name as any board."""
    boards: list[str] = []
    saved: list[str] = []
    for board in list_boards(root):
        (saved if board.startswith(f"{SAVED_FOLDER}/") else boards).append(board)
    shown = "" if len(boards) <= limit else f", the first {limit} shown"
    lines = [f"{len(boards)} boards in {GIVEN_FOLDER}{shown} (open one by this name):", *boards[:limit]]
    if saved:
        newest = max(saved, key=lambda board: ((root / board).stat().st_mtime_ns, board))
        lines.append(f"and {len(saved)} copies save_board made, under {SAVED_FOLDER}/ (newest: {newest})")
    return fit("\n".join(lines))


def board_path(root: Path, name: str) -> Path:
    """`name` inside `root` (the user's answer to D1-T16 Q1); ValueError for anything outside it."""
    path = (root / name).resolve()
    if not path.is_relative_to(root.resolve()):
        raise ValueError(f"'{name}' is outside {GIVEN_FOLDER}; open_board with no name lists the boards")
    if path.suffix != ".kicad_pcb" or not path.is_file():
        raise ValueError(f"no board '{name}'; open_board with no name lists the boards")
    return path


# The newest board file version our pinned KiCad reads: its SEXPR_BOARD_FILE_VERSION in
# third_party/kicad/pcbnew/pcb_io/kicad_sexpr/pcb_io_kicad_sexpr.h (tests/test_open_warnings.py reads the
# pin's header, so a KiCad move can't leave this stale). KiCad loads a newer file without a word if it happens
# to parse, so open_board refuses one before the engine sees it (L1-T4).
NEWEST_FILE_VERSION = 20261031


def too_new(board: str, version: int | None) -> tuple[str, str, str] | None:
    """The refusal of a board file newer than our KiCad (L1-T4): its code, text and hint, with both versions;
    None for a file we read (or one whose version can't be read: the engine then decides)."""
    if version is None or version <= NEWEST_FILE_VERSION:
        return None
    return (
        "BOARD_TOO_NEW",
        f"not opened: {board} is board file version {version}, saved by a KiCad newer than perfboard's; "
        f"perfboard reads board files up to version {NEWEST_FILE_VERSION}. Nothing was changed",
        "tell the user perfboard can't read this file yet; if their KiCad has `kicad-cli pcb downgrade`, a "
        "copy saved with `--target 10.0` opens here",
    )


# L1-T4: the warnings at open (docs/design/mcp-tools.md, "Warnings at open"): the launch claims 2- and 4-layer
# boards; each warning says what the board asks for and what that means for the user.
CLAIMED_COPPER_LAYERS = 4
# How many parts or rules a warning names before it only counts the rest.
MAX_WARNING_NAMES = 5


# A rules file's pair and length kinds (KiCad's keywords) in plain words.
_KIND_WORDS = {
    "length": "length",
    "skew": "length match (skew)",
    "diff_pair_gap": "pair gap",
    "diff_pair_uncoupled": "how far a pair may run apart",
    "net_chain_length": "net chain length",
    "stub_length": "stub length",
}


def _pair_rule_text(rule: pb.PairLengthRule) -> str:
    """One pair or length rule as the warning names it."""
    if rule.source != pb.PairLengthRule.SOURCE_NET_CLASS:
        kinds = ", ".join(_KIND_WORDS.get(kind, kind) for kind in rule.kinds)
        return f"rule '{rule.name}' of the rules file: {kinds}"
    sets = []
    if rule.diff_pair_width_nm:
        sets.append(f"pair width {mm(rule.diff_pair_width_nm)} mm")
    if rule.diff_pair_gap_nm:
        sets.append(f"gap {mm(rule.diff_pair_gap_nm)} mm")
    if rule.tuning_profile:
        sets.append(f"tuning profile {rule.tuning_profile}")
    if rule.pairs:
        positive, _, negative = rule.pairs[0].partition(" / ")
        count = len(rule.pairs)
        such = f"{count} pairs such as" if count > 1 else "1 pair,"
        sets.append(f"{such} {positive} and {negative}")
    return f"net class {rule.name}: {', '.join(sets)}"


def _counted(texts: Sequence[str], what: str) -> str:
    """The first MAX_WARNING_NAMES of `texts`, then how many more `what`."""
    more = len(texts) - MAX_WARNING_NAMES
    return "; ".join(texts[:MAX_WARNING_NAMES]) + (f"; and {more} more {what}" if more > 0 else "")


# What KiCad's DRC checks of each kind of pair rule (L1-T4's review): a rules file's rules are checked; a net
# class's pair width and gap become rules with only a preferred value (pcbnew/drc/drc_engine.cpp), and the
# DRC checks only a minimum and a maximum (drc_test_provider_track_width.cpp,
# drc_test_provider_diff_pair_coupling.cpp).
RULES_FILE_CHECKED = "KiCad's DRC checks the rules file's rules (check_drc)"
NET_CLASS_NOT_CHECKED = (
    "KiCad's DRC does not check a net class's pair width and gap: look at these pairs yourself in KiCad"
)
# Loom draws each net of a pair at the pair width KiCad's rules give it (measured on a copy of a demo board
# with its pair width set to 0.3 mm: every track of its pairs came out 0.3 mm, every other net at its own
# width; the L1 plan's T4 note), but each net on its own.
PAIR_LOSS = (
    "perfboard routes each of these nets alone, at the pair width KiCad's rules give it, but not side by "
    "side at the pair's gap, and it does not match lengths"
)
PAIR_ADVICE = (
    "To keep them, route these pairs in KiCad first, then open the board again: route_board keeps tracks "
    "that are already there as long as no part moved (existing_tracks auto, the default)"
)


def _pair_warning(rules: Sequence[pb.PairLengthRule]) -> str:
    """The pair and length warning: the rules, what perfboard loses, what KiCad's DRC still checks, the way to
    keep them."""
    named = _counted([_pair_rule_text(rule) for rule in rules], "rules")
    checks = []
    if any(rule.source != pb.PairLengthRule.SOURCE_NET_CLASS for rule in rules):
        checks.append(RULES_FILE_CHECKED)
    if any(rule.source == pb.PairLengthRule.SOURCE_NET_CLASS for rule in rules):
        checks.append(NET_CLASS_NOT_CHECKED)
    return f"pair or length rules ({named}): {PAIR_LOSS}. {'; '.join(checks)}. {PAIR_ADVICE}"


def open_warnings(info: pb.SessionInfo) -> list[str]:
    """What the board as opened asks for that perfboard doesn't do, one line each, in plain words with what it
    means for the user (L1-T4); empty for a board inside the launch's claim. From the engine's facts only."""
    facts = info.open_facts
    lines = []
    if facts.HasField("read_error"):
        lines.append(
            f"the checks at open failed ({facts.read_error.code}): perfboard could not tell whether this "
            "board is inside what it is made for; treat it as outside"
        )
    if info.copper_layer_count > CLAIMED_COPPER_LAYERS:
        lines.append(
            f"{info.copper_layer_count} copper layers: perfboard is made and measured for 2- and 4-layer "
            "boards; on more layers its router may leave connections or run long"
        )
    if facts.pair_length_rules:
        lines.append(_pair_warning(facts.pair_length_rules))
    if facts.grid_parts:
        parts = _counted(
            [f"{p.part} ({p.pads_under} pads under it, on {p.nets_under} nets)" for p in facts.grid_parts],
            "parts",
        )
        lines.append(
            f"BGA-class parts (a grid of pads under the body): {parts}: perfboard's in-house router makes no "
            "fan-out (the short tracks and vias that lead inner pads out between the others), so "
            "connections to their inner pads may be left unrouted"
        )
    if not info.HasField("outline_box"):
        lines.append(
            "no closed board outline (Edge.Cuts): perfboard can't tell where the board's edge is, so "
            "place_parts keeps parts within the box they cover now and the router stays within the pads' "
            "box, not inside the board you mean; draw a closed outline in KiCad and open the board again"
        )
    if facts.rules_file and not facts.is_rules_file_read:
        lines.append(
            f"the rules file {facts.rules_file} did not read: KiCad's DRC here runs without the board's "
            "custom rules; fix it in KiCad (Board Setup, Custom Rules)"
        )
    lines.extend(
        f"pours that tie: {tie.second_net} and {tie.first_net} on {tie.layer} meet within their clearance, "
        "with the same priority, and at least one of them had no ID of its own in the file (or shared "
        f"another's): perfboard fills {tie.first_net}'s first, so {tie.second_net}'s keeps clear of it; that "
        "order is perfboard's, not the designer's: set a priority in KiCad (zone properties)"
        for tie in facts.pour_ties
    )
    if facts.shared_id_items:
        lines.append(
            f"parts, tracks or vias whose ID is not their own ({shared_id_names(facts)}): every change is "
            "refused on this board (moving, placing, routing, refilling); the views, check_drc and picture "
            "still work, but a DRC finding on one of these items may name the other. To fix it, "
            f"{SHARED_ID_FIX}"
        )
    if info.copper_layer_count > CLAIMED_COPPER_LAYERS or facts.grid_parts:
        lines.append(AFTER_A_ROUTE)
    return lines


# L1-F3 (B612): why a board with parts, tracks or vias whose ID is not their own is refused, and how the
# user fixes it. The engine finds items by their ID (its part list, the model, the undo snapshots, the routing
# record, the saved pour states, the findings), so an edit could land on, or be undone onto, another item.
# KiCad's PCB editor runs its Tools > Repair Board quietly at every open (pcbnew/files.cpp) and marks the
# board changed, so a save there gives every repeated ID a new one; its repair keeps the first of the items
# with one ID, so one item with the all-zero ID can stay (pcbnew/board.cpp,
# BOARD::RepairDuplicateItemUuids); a paste gives new IDs (pcbnew/tools/pcb_control.cpp).
SHARED_ID_REASON = (
    "perfboard finds items by their ID to change, undo, check and record an edit, so an edit here could "
    "land on another item than the one meant"
)
# The engine's own fix, word for word (kicad::k_sharedIdsFix in src/perfboard/kicad/OpenFacts.hpp; a test
# compares the two).
SHARED_ID_FIX = (
    "open the board in KiCad's PCB editor and save it there (KiCad gives repeated IDs new ones when it "
    "opens a board, as its Tools > Repair Board does), then open it here again; an item KiCad leaves with "
    "the all-zero ID needs a new one: cut a part and paste it back in the same place (a paste gives new "
    "IDs), or delete a track or via and draw it again"
)
_SHARED_ID_KINDS = {
    pb.SharedIdItem.KIND_TRACK: "track",
    pb.SharedIdItem.KIND_ARC: "arc",
    pb.SharedIdItem.KIND_VIA: "via",
}


def _shared_id_item(item: pb.SharedIdItem) -> str:
    """One item whose ID is not its own: a part by its refdes, a track, arc or via by its net."""
    if item.kind == pb.SharedIdItem.KIND_PART:
        what = f"part {item.name}"
    else:
        net = f"on {item.name}" if item.name else "with no net"
        what = f"{_SHARED_ID_KINDS.get(item.kind, 'item')} {net}"
    return f"{what} ({'all-zero ID' if item.is_zero_id else 'shared ID'})"


def shared_id_names(facts: pb.OpenFacts) -> str:
    """The items whose ID is not their own, as the warning and the refusal name them (at most
    MAX_WARNING_NAMES, then how many more)."""
    named = [_shared_id_item(item) for item in facts.shared_id_items]
    more = len(named) - MAX_WARNING_NAMES
    return ", ".join(named[:MAX_WARNING_NAMES]) + (f" and {more} more" if more > 0 else "")


def shared_ids_refusal(facts: pb.OpenFacts | None) -> tuple[str, str, str] | None:
    """L1-F3: the refusal of a change on a board with parts, tracks or vias whose ID is not their own (its
    code, text and hint, one line), before the engine is asked (the engine refuses too); None for any other
    board, or when the engine gave no facts."""
    if facts is None or not facts.shared_id_items:
        return None
    return (
        "SHARED_ITEM_IDS",
        "nothing changed: this board has parts, tracks or vias whose ID is not their own "
        f"({shared_id_names(facts)}), and {SHARED_ID_REASON}",
        f"tell the user: {SHARED_ID_FIX}. The views, check_drc and picture still work",
    )


# Said once, after the warnings that can leave connections open.
AFTER_A_ROUTE = "after a route, show_unrouted lists every connection left open"


def open_summary(board: str, parts: int, info: pb.SessionInfo, drc: str, next_tools: str) -> str:
    """What open_board says (L1-T4's order): what the board is, the warnings (none for a board inside the
    launch's claim), the full DRC at open, what to do next."""
    lines = [
        f"opened {board}: {info.copper_layer_count} copper layers, {parts} parts; "
        f"{metrics_line(info.metrics)}; revision 0"
    ]
    warnings = open_warnings(info)
    if warnings:
        lines.append("warnings (tell the user about them before any change):")
        lines.extend(f"- {warning}" for warning in warnings)
    lines.append(f"{drc}. {next_tools}")
    return fit("\n".join(lines))


# The newest board file version each KiCad release reads, oldest release first (our pin's own list:
# third_party/kicad/include/downgrade_target.h:43-44): KiCad refuses a newer file (L1's S1 note: 9.0.9 and
# 10.0.8 refused ours).
KICAD_RELEASES = ((20241229, "9.0"), (20260206, "10.0"))


@dataclass(frozen=True)
class SavedFile:
    """One file save_board wrote (L1-T2): its name, what it is, and which KiCad opens or imports it ("" for a
    file that is not opened by itself in KiCad). A later save may add files (a copy for an older KiCad, a
    session file): each is one more entry, and the answer lists what was written."""

    name: str
    what: str
    opens_in: str = ""


def board_file_version(board: bytes) -> int | None:
    """The `(version N)` near the top of a .kicad_pcb file; None if it isn't there."""
    match = re.search(rb"\(version\s+(\d{8})\)", board[:500])
    return int(match.group(1)) if match else None


def kicad_that_opens(version: int | None) -> str:
    """Which KiCad opens a board file of this version, in one sentence: the one place this is said."""
    if version is None:
        return "KiCad, if it knows the file's format (its version could not be read)"
    refused = " and ".join(name for newest, name in KICAD_RELEASES if version > newest)
    first = next((name for newest, name in KICAD_RELEASES if version <= newest), None)
    if first is not None:
        return f"KiCad {first} or newer" + (f"; KiCad {refused} refuses it" if refused else "")
    return (
        f"a KiCad nightly (10.99) whose file format is dated {version} or later; KiCad {refused} refuse it "
        "(the format is newer than they know)"
    )


def kicad_target_for(version: int | None) -> str:
    """The KiCad release a board file of this version belongs to, as the engine's Export names it (L1-T3):
    the oldest release that reads it, so a KiCad 9 board goes back as a KiCad 9 file and a KiCad 10 board
    is not cut down to 9; "" for a file newer than every release (a nightly's) or of an unknown version."""
    if version is None:
        return ""
    return next((name for newest, name in KICAD_RELEASES if version <= newest), "")


# How the user's KiCad gets each kind of change in the engine's report (L1-T3).
_CHANGE_WORDS = {
    pb.DowngradeChange.KIND_APPROXIMATE: "approximated",
    pb.DowngradeChange.KIND_LEAVE_OUT: "left out",
    pb.DowngradeChange.KIND_BLOCK: "not possible at all",
}
# The changes an answer names before it only counts the rest.
MAX_CHANGES = 6


def downgrade_changes(changes: Sequence[pb.DowngradeChange]) -> str:
    """KiCad's report in one line: each feature, how many, what would happen to it, and KiCad's note."""
    named = [
        f"{change.feature} ({change.count}, {_CHANGE_WORDS.get(change.kind, 'changed')}"
        + (f": {change.detail.rstrip('.')})" if change.detail else ")")
        for change in changes[:MAX_CHANGES]
    ]
    more = len(changes) - MAX_CHANGES
    return "; ".join(named) + (f"; and {more} more kinds" if more > 0 else "")


def for_users_kicad(
    version: int | None, asked: str, downgrade: pb.KicadDowngrade, accepted: bool = False
) -> str:
    """The line that says what the user's own KiCad gets (L1-T3): the board saved for the release of the file
    the user gave (`version`; `asked` the target save_board asked for), or why it is in the newest format
    only. Nothing is forced: a board KiCad would cut down stays in the newest format, and this names the
    losses and how the user can have the copy anyway (B489); `accepted`: the user said yes to them."""
    given = f"the user's board file is version {version}" if version else "the user's board file"
    if not asked:
        why = "newer than every KiCad release" if version else "of a version that could not be read"
        return f"Kept in the newest format only: {given}, {why}."
    target = downgrade.target or f"KiCad {asked}"
    if downgrade.outcome == pb.KicadDowngrade.OUTCOME_UNSPECIFIED:
        return f"Kept in the newest format only: the engine did not answer for {target} (an older engine?)."
    lost = downgrade_changes(downgrade.changes)
    notes = "".join(f" {note}" for note in downgrade.notes) + _rules_kept_as_comments(downgrade.changes)
    if downgrade.outcome == pb.KicadDowngrade.OUTCOME_WRITTEN:
        saved = f"Saved for {target} by KiCad's own downgrade (file {downgrade.file_version})"
        oldest_file, oldest = KICAD_RELEASES[0]
        if version is not None and version < oldest_file:
            saved += (
                f". The user's file is from KiCad 8 or older (version {version}); the oldest KiCad perfboard "
                f"can write for is {oldest}, so their KiCad can't open this copy: they need KiCad {oldest} "
                "or newer"
            )
        else:
            saved += f", the release of the board the user gave ({given})"
        if accepted and lost:
            return f"{saved}. With the losses the user accepted: {lost}.{notes}"
        return f"{saved}. Nothing was approximated or left out.{notes}"
    reason = downgrade.reason or "the engine gave no reason"
    cut = f": {lost}" if lost else ""
    newest = (
        f"{target} can't hold this board as it is ({given}){cut}. So it is saved in the newest format only, "
        "which needs a KiCad nightly (Opens in, below); nothing was forced."
    )
    if downgrade.outcome == pb.KicadDowngrade.OUTCOME_REFUSED_LOSS:
        return (
            f"{newest} The user can still have a copy for {target} with exactly these losses: tell them what "
            "would be lost, and only if they say yes, call save_board again with accept_loss true. "
            f"KiCad's words: {reason}{notes}"
        )
    return f"{newest} No copy for {target} is possible. KiCad's words: {reason}{notes}"


def _rules_kept_as_comments(changes: Sequence[pb.DowngradeChange]) -> str:
    """One plain clause when KiCad keeps custom DRC rules only as comments for the target (L1-T3)."""
    if not any(change.feature.startswith("Custom DRC rule") for change in changes):
        return ""
    return (
        " perfboard's DRC checked those custom rules, but the user's KiCad will not: each is kept only as a "
        "comment in their rules file."
    )


# KiCad's report as compared between a refusal and the accepting save (B489): each line's kind, feature,
# note and count.
type LossKey = tuple[tuple[int, str, str, int], ...]


def loss_key(changes: Sequence[pb.DowngradeChange]) -> LossKey:
    return tuple((change.kind, change.feature, change.detail, change.count) for change in changes)


def keep_accepted(downgrade: pb.KicadDowngrade, accepted: LossKey) -> bool:
    """Whether a copy written with accept_loss holds exactly the losses the user accepted (B489); if it holds
    others, `downgrade` is made a refusal naming them (its files dropped), so the user is asked again."""
    if downgrade.outcome != pb.KicadDowngrade.OUTCOME_WRITTEN:
        return False
    if not downgrade.changes or loss_key(downgrade.changes) == accepted:
        return True
    downgrade.outcome = pb.KicadDowngrade.OUTCOME_REFUSED_LOSS
    downgrade.ClearField("files")
    downgrade.reason = "These are not the losses the user accepted: tell them these and ask again."
    return False


def too_big_for_both(asked: str, why: str) -> str:
    """The line for a board whose files for KiCad `asked` and in the newest format don't fit in one answer
    from the engine (BACKLOG B488): saved in the newest format alone."""
    return (
        f"Kept in the newest format only: a copy for KiCad {asked} beside it is too big for one answer from "
        f"the engine ({why}); tell the user that boards this big can't go back to KiCad {asked} yet."
    )


# The folder the user gave perfboard (the image's mounted folder, or a source install's --board-root), as
# every answer names it (B721, B725): never by the image's own name for it ("boards"), and never "the
# project folder", which reads as the KiCad project's folder (perfboard-demo/ in the demo).
GIVEN_FOLDER = "the folder you gave perfboard"
# How save_board's answer goes on after the new folder's path (d1demo.opencheck reads the path up to it).
NEW_FOLDER_WORDS = f", a new folder at the top of {GIVEN_FOLDER}"


def in_project_folder(path: str, board: str, kind: str = "folder") -> str:
    """Where a new folder (or a file in perfboard-out/) is, as the user sees it (B721, B725): at the top of
    the folder the user gave perfboard, next to the board's own folder ("not inside it") or, for a board at
    the top, next to the board file. `board` is the open board's path in that folder ("" if none is known)."""
    top, _, rest = board.partition("/")
    neighbour = f", next to {top}/ (not inside it)" if rest else (f", next to {board}" if board else "")
    if kind == "folder":
        return f"{path}{NEW_FOLDER_WORDS}{neighbour}"
    return f"{path}, a new {kind} in {SAVED_FOLDER}/ at the top of {GIVEN_FOLDER}{neighbour}"


def save_summary(
    revision: int, board: str, folder: str, files: Sequence[SavedFile], for_kicad: str = ""
) -> str:
    """What save_board says: where the files are, each file, what the user's own KiCad gets (`for_kicad`),
    how to open them in KiCad, and what to check."""
    lines = [
        f"saved revision {revision} of {board} into {in_project_folder(folder + '/', board)}; nothing "
        "written over:"
    ]
    lines.extend(f"- {file.name}: {file.what}" for file in files)
    if for_kicad:
        lines.append(for_kicad)
    lines.extend(f"Opens in: {file.name}: {file.opens_in}." for file in files if file.opens_in)
    lines.append(
        "3D models and a drawing sheet named by a path in the project's folder are not pointed back. The "
        "user's own files were not changed. Before ordering boards: open it in KiCad, refill the zones (B), "
        "run DRC. The folder holds no schematic, so KiCad's DRC there cannot compare the board with one. "
        "Next: tell the user the folder and which KiCad opens it."
    )
    return fit("\n".join(lines))


# Said in the report's answer (its second line, which the 4 KB cut can never reach) and in the tool's
# description: Claude reads both, and a tool such as `gh` or `curl` could upload the user's design.
NEVER_SEND_REPORT = "Never upload, attach or send this file yourself, by any tool; only the user shares it."
# How many notes the report's answer names; the rest are in the zip's README.txt.
MAX_REPORT_NOTES = 5


@dataclass(frozen=True)
class ReportedFile:
    """One file in a bug report's zip (L1-T7): its name in the zip, what it is, its size before packing."""

    name: str
    what: str
    size: int


def size_text(size: int) -> str:
    """A size a person reads: `612 bytes`, `4.2 KB`, `2.4 MB` (1 KB is 1,000 bytes)."""
    if size < 1000:
        return f"{size} bytes"
    if size < 1_000_000:
        return f"{size / 1000:.1f} KB"
    return f"{size / 1_000_000:.1f} MB"


def report_summary(
    zip_path: str,
    zip_size: int,
    files: Sequence[ReportedFile],
    has_board: bool,
    notes: Sequence[str],
    share_at: str,
) -> str:
    """What bug_report says: where the zip is, that nothing was sent, each file in it with its size, and the
    words the AI must pass on: the zip holds the user's board (their design), sharing it in a public issue
    makes the design public, and the way to a report with no board and what that loses; then what perfboard
    noticed."""
    lines = [
        # No board name: the answer never names the user's project (L1-T7).
        f"bug report made: {in_project_folder(zip_path, '', 'file')} ({size_text(zip_size)}). Nothing "
        "was sent anywhere: it is one file on the user's disk, and only the user decides whether to share "
        "it.",
        NEVER_SEND_REPORT,
        "In it (sizes before packing):",
        *(f"- {file.name} ({size_text(file.size)}): {file.what}" for file in files),
    ]
    if has_board:
        lines.append(
            "Tell the user plainly: this zip holds their board file, which is their design. Sending it to a "
            "public issue makes the design public. They can open the zip with any zip tool and read every "
            "file first. If they do not want the design shared, make the report again with include_board "
            "false: then it holds the journal and the versions only, and the authors can't replay it (a "
            "replay needs the board), so it helps less."
        )
    else:
        lines.append(
            "Tell the user plainly: this zip holds no board file. The authors can see which changes were "
            "made and which versions ran, but they can't replay it, so a problem that needs their board may "
            "need the user to share it another way. The journal names the parts that were changed and where "
            "they went."
        )
    lines.extend(f"note: {note}" for note in notes[:MAX_REPORT_NOTES])
    if len(notes) > MAX_REPORT_NOTES:
        lines.append(f"note: {len(notes) - MAX_REPORT_NOTES} more notes are in README.txt in the zip")
    lines.append(
        "The journal holds the changes that were made; a step that was refused or failed changed nothing, so "
        "it is not there: the user should say in the issue what they asked and what happened."
    )
    lines.append(
        f"The user can attach it to {share_at}, filling in the form: what they did, what they expected, and "
        "the output of `doctor`. Next: tell the user where the file is and what it holds."
    )
    return fit("\n".join(lines))


def metrics_line(metrics: pb.DesignMetrics) -> str:
    return (
        f"unrouted {metrics.unrouted_connections}, ratsnest {mm(metrics.ratsnest_length_nm)} mm, "
        f"tracks {mm(metrics.routed_length_nm)} mm, vias {metrics.via_count}"
    )


# M5-T9: how many new, fixed and changed findings an edit's answer names, at most; the counts stay exact.
MAX_EDIT_FINDINGS = 8


def pours_line(pours: pb.PourAge, full_tools: bool = True) -> list[str]:
    """How old the copper pours are (M5-T9, from the engine): a line only while they are stale."""
    if not (pours.has_pours and pours.stale):
        return []
    return [
        f"note: copper pours are stale since revision {pours.stale_since_revision} (parts moved, no refill): "
        "findings with pours and unrouted counts on their nets may be off"
        + ("; refill_zones refills them" if full_tools else "")
    ]


def refill_summary(result: pb.ApplyResult) -> str:
    """M5-T10: what refill_zones says: how many pours, how long, how old they were and what changed in the
    copper counts, and that only a full check_drc looks at the pours' findings."""
    refill = result.refill
    if refill.zones == 0:
        return f"revision {result.new_revision}: the board has no copper pour; nothing was filled"
    before = refill.pours_before
    was = (
        f"stale since revision {before.stale_since_revision}"
        if before.stale
        else f"already fresh (filled for revision {before.filled_at_revision})"
    )
    lines = [
        f"revision {result.new_revision}: refilled {refill.zones} copper pour(s) in "
        f"{refill.duration_us / 1e6:.2f} s: {refill.zone_layers_changed} pour layer(s) changed; "
        f"they were {was}, now fresh",
        f"before: {metrics_line(refill.metrics_before)}",
        f"after: {metrics_line(result.metrics)}",
        "a quick check never looks at pours, and after a refill the list of new and fixed findings starts "
        "again: run check_drc with no parts to see the pours' findings (undo takes the refill back)",
    ]
    return fit("\n".join(lines))


def _finding_line(mark: str, finding: pb.Finding, with_ids: bool = False) -> str:
    named = finding_items(finding, with_ids=with_ids)
    return f"{mark} {finding.type}" + (f" [{named}]" if named else "") + f": {finding.message}"


def same_text_indexes(plain: Sequence[str], with_ids: Sequence[str]) -> set[int]:
    """B471: the places of the lines that read the same as another (`plain`) but not with their items' IDs
    (`with_ids`, in the same order). KiCad reports one finding per pair of items, so one pad against two track
    segments of one net that meet near it gives two findings at one place; only the IDs tell them apart. Lines
    the same even with IDs stay as they are: the IDs would tell nothing."""
    groups: dict[str, set[str]] = {}
    for text, named in zip(plain, with_ids, strict=True):
        groups.setdefault(text, set()).add(named)
    return {index for index, text in enumerate(plain) if len(groups[text]) > 1}


def _listed(mark: str, findings: Sequence[pb.Finding], total: int) -> list[str]:
    """The first MAX_EDIT_FINDINGS of `findings`, then how many more of `total` (the engine's exact count: it
    sends at most 100). Findings that would read the same name their items' IDs (B471)."""
    shown_findings = findings[:MAX_EDIT_FINDINGS]
    same = same_text_indexes(
        [_finding_line(mark, finding) for finding in shown_findings],
        [_finding_line(mark, finding, with_ids=True) for finding in shown_findings],
    )
    lines = [_finding_line(mark, finding, index in same) for index, finding in enumerate(shown_findings)]
    shown = min(len(findings), MAX_EDIT_FINDINGS)
    if max(total, len(findings)) > shown:
        lines.append(f"  ... {max(total, len(findings)) - shown} more")
    return lines


def _not_checked_note(report: pb.CheckReport) -> str:
    """The quick check's blind spots in one line (M5-T9): short, but never left out."""
    by_reason = Counter(listed.reason for listed in report.types_not_checked)
    if not by_reason and not report.pour_findings_not_checked:
        return "the quick check looked at every type here; run check_drc with no parts before you finish"
    parts = [
        f"{_types(count)} ({_NOT_CHECKED_WORDS.get(reason, 'not checked')})"
        for reason, count in sorted(by_reason.items())
    ]
    pours = "; findings with copper pours" if report.pour_findings_not_checked else ""
    return (
        "NOT checked by this quick check: " + "; ".join(parts) + pours + ". Run check_drc with no parts "
        "before you finish"
    )


def edit_check_lines(result: pb.ApplyResult) -> list[str]:
    """What the engine's quick DRC of a change found (M5-T9): the findings it made new, fixed and changed,
    against the findings kept since the last full DRC; what the quick check did NOT look at, right after the
    first line; the board's own excluded findings apart. Nothing when the change was not checked."""
    check = result.check
    if not check.checked:
        return [f"not checked: {check.why_not_checked}"] if check.why_not_checked else []
    report = check.report
    if not check.has_base:
        errors = [f for f in report.findings if f.severity == pb.Finding.SEVERITY_ERROR]
        return [
            f"quick DRC of the moved parts: {report.errors} errors, {report.warnings} warnings touch them "
            "now (new or fixed isn't known: no full DRC since the board was opened or since an unchecked "
            "change; run check_drc with no parts once)",
            _not_checked_note(report),
            *_listed("*", errors, report.errors),
        ]
    lines = [
        f"quick DRC of this change: {check.new_count} new, {check.resolved_count} fixed, "
        f"{check.changed_count} changed (against the full DRC of revision {check.base_revision})",
        _not_checked_note(report),
        *_listed("+ new", result.new_findings, check.new_count),
        *_listed("- fixed", result.resolved_findings, check.resolved_count),
        *_listed("~ changed", result.changed_findings, check.changed_count),
    ]
    if check.unconnected_changes:
        changes = [f"{c.net} {c.before} -> {c.after}" for c in check.unconnected_changes]
        lines.append("unconnected items by net: " + first_names(changes, MAX_EDIT_FINDINGS))
    excluded = len(check.new_excluded_findings) + len(check.resolved_excluded_findings)
    if excluded:
        lines.append(
            f"findings the board's own project excludes, new or gone (not counted above): {excluded}"
        )
    if check.not_known_before:
        lines.append(
            f"{check.not_known_before} findings here of types an earlier check couldn't look at: new or not "
            "isn't known"
        )
    if check.stale_findings:
        lines.append(
            f"{check.stale_findings} findings from the last full DRC may be out of date (types the quick "
            "check doesn't look at, near what moved)"
        )
    return lines


def change_summary(result: pb.ApplyResult, what: str, full_tools: bool = True) -> str:
    """A committed change: its revision, what it did and the board's numbers after, with a warning when the
    board is not exactly as it was at an undo's revision; the engine's quick DRC of the change, when it ran
    (M5-T9); and how old the copper pours are."""
    lines = [f"revision {result.new_revision}: {what}; {metrics_line(result.metrics)}"]
    if result.nets_not_restored:
        lines.append(f"warning: {result.nets_not_restored} nets KiCad changed could not be put back exactly")
    lines.extend(edit_check_lines(result))
    lines.extend(pours_line(result.pours, full_tools))
    return fit("\n".join(lines))


# L1-F2 (B623): the engine refuses a change with JOURNAL_FULL in two cases. The undo memory's byte limit
# (its message: "the undo memory of this session is full[, even for an undo]: it holds ...; nothing was
# changed"): an undo gets a little more room, unless the undo itself was refused. The entry cap (`serve
# --max-journal-entries`, "the journal has reached its limit of N entries"): an undo is refused too. The way
# on, in the tools' words.
JOURNAL_FULL = "JOURNAL_FULL"
UNDO_MEMORY_FULL = "the undo memory of this session is full"
JOURNAL_FULL_NEXT = (
    "next: tell the user, then save the board with save_board and open the saved copy with open_board "
    "(open_board with no name lists it under perfboard-out/): the board opened again starts with empty undo "
    "memory. What is lost is the undo history: undo can't go back past that point (the saved journal still "
    "lists every change). The board file the user opened is unchanged."
)
JOURNAL_FULL_UNDO = "Until then, undo still works for a few steps."


def journal_full_text(error: pb.ErrorInfo) -> str:
    """A JOURNAL_FULL refusal in the tools' words: what happened (the engine's figures, once), then how to go
    on; "undo still works" only for the byte limit, and not when the undo itself was refused."""
    message = publicname.public_words(error.message).removesuffix("; nothing was changed")
    if message.startswith(UNDO_MEMORY_FULL):
        undo_too = "even for an undo" in message
        figures = message.partition(": ")[2]
        what = "perfboard's undo memory for this board is full" + (", even for an undo" if undo_too else "")
        tail = "" if undo_too else f" {JOURNAL_FULL_UNDO}"
        return fit(f"nothing changed: {what}: {figures}.\n{JOURNAL_FULL_NEXT}{tail}")
    return fit(
        f"nothing changed: perfboard's history for this board is full ({message}); undo is refused too, so "
        f"undo does not work past this point.\n{JOURNAL_FULL_NEXT}"
    )


def refusal(result: pb.ApplyResult, max_ops: int = 10) -> tuple[str, str]:
    """A refused change's error code and text: the reason, then the first refused ops with their hints; a full
    undo memory (JOURNAL_FULL) with the way on instead (every op is skipped then)."""
    if result.transaction_error.code == JOURNAL_FULL:
        return JOURNAL_FULL, journal_full_text(result.transaction_error)
    refused = [op for op in result.results if op.status == pb.OpResult.STATUS_REJECTED]
    code = result.transaction_error.code or (refused[0].error.code if refused else "REFUSED")
    reason = (
        error_text(result.transaction_error)
        if result.transaction_error.code
        else f"{len(refused)} of {len(result.results)} ops refused"
    )
    lines = [f"nothing changed: {reason}"]
    lines.extend(f"- {op.op_id}: {error_text(op.error)}" for op in refused[:max_ops])
    if len(refused) > max_ops:
        lines.append(f"... {len(refused) - max_ops} more refused")
    return code, fit("\n".join(lines))


def error_text(error: pb.ErrorInfo) -> str:
    if not error.code:
        return "no reason given"
    text = f"{error.code}: {error.message}" + (f" (hint: {error.hint})" if error.hint else "")
    return publicname.public_words(text)


def names(parts: list[str], limit: int = 8) -> str:
    """Part names for an answer: all of a few, or how many."""
    return ", ".join(parts) if len(parts) <= limit else f"{len(parts)} parts"


def first_names(parts: list[str], limit: int = MAX_NAMES) -> str:
    """The first `limit` names, then how many more."""
    more = f" (+{len(parts) - limit} more)" if len(parts) > limit else ""
    return ", ".join(parts[:limit]) + more


def is_pattern(name: str) -> bool:
    return "*" in name or "?" in name


def matching_parts(pattern: str, parts: list[str]) -> list[str]:
    """The part names a `*`/`?` pattern matches (case as written: refdes are), in the order given (the view's:
    by refdes);
    ValueError with the closest names when none does (the user's answer to D1-T16b Q4)."""
    matched = [name for name in parts if fnmatch.fnmatchcase(name, pattern)]
    if matched:
        return matched
    core = pattern.replace("*", "").replace("?", "")
    close = difflib.get_close_matches(core, parts, n=5, cutoff=0.3) if core else []
    hint = f"; closest names: {', '.join(close)}" if close else ""
    raise ValueError(f"no part matches '{pattern}'{hint}; list_parts shows the names")


def short_parts(summary: str, view: dict[str, Any]) -> str:
    """The footprint view as one short row per part (name, place, angle, side), for a list too long to fit in
    full (the user's answer to D1-T16b Q3); rows left out at the end if even that doesn't fit, and said so."""
    rows = [
        [p.get("name", p["ref"]), p["at"][0], p["at"][1], p.get("rot", 0), "B" if p.get("bot") else "T"]
        for p in view["footprints"]
    ]
    # Leaving out the excess over the longest row's size never leaves out more rows than needed.
    longest = max(
        (len(json.dumps(row, separators=(",", ":"), ensure_ascii=False).encode()) for row in rows), default=1
    )
    shown = len(rows)
    while True:
        body: dict[str, Any] = {"columns": SHORT_COLUMNS, "parts": rows[:shown]}
        more = int(view.get("more", 0)) + len(rows) - shown
        if more:
            body["more"] = more
        if "unknown" in view:
            body["unknown"] = view["unknown"]
        note = "short form to fit 4 KB (list_parts with a few names gives the full detail and pin nets)"
        if view.get("more"):  # the engine stopped at max_items
            note += f"; {view['more']} more past max_items: ask with a larger max_items or region_mm"
        if shown < len(rows):
            note = (
                f"short form, the first {shown} shown to fit 4 KB: ask with region_mm, names or a pattern "
                "(RV*) for the rest"
            )
        text = f"{summary}; {note}\n{json.dumps(body, separators=(',', ':'), ensure_ascii=False)}"
        excess = len(text.encode()) - MAX_ANSWER_BYTES
        if excess <= 0 or shown == 0:
            return fit(text)
        shown = max(0, shown - max(1, excess // (longest + 1)))


# B471: how much of a KiCad item ID a finding line shows when two findings would read the same (8 hex digits:
# enough to tell the items of one board apart).
ITEM_ID_CHARS = 8


# B723: each kind of item a DRC finding names, in words ("" for the part itself: its refdes says it).
_ITEM_KIND_WORDS: dict[pb.DrcItem.Kind.ValueType, str] = {
    pb.DrcItem.KIND_PAD: "pad",
    pb.DrcItem.KIND_TRACK: "track",
    pb.DrcItem.KIND_ARC_TRACK: "arc track",
    pb.DrcItem.KIND_VIA: "via",
    pb.DrcItem.KIND_ZONE: "zone",
    pb.DrcItem.KIND_TEARDROP: "teardrop",
    pb.DrcItem.KIND_RULE_AREA: "rule area",
    pb.DrcItem.KIND_FOOTPRINT: "",
    pb.DrcItem.KIND_REFERENCE_TEXT: "reference text",
    pb.DrcItem.KIND_VALUE_TEXT: "value text",
    pb.DrcItem.KIND_FOOTPRINT_TEXT: "text",
    pb.DrcItem.KIND_BOARD_TEXT: "board text",
    pb.DrcItem.KIND_GRAPHIC_SHAPE: "drawing",
    pb.DrcItem.KIND_BOARD_EDGE: "board edge",
    pb.DrcItem.KIND_DIMENSION: "dimension",
    pb.DrcItem.KIND_OTHER: "item",
}


def _item_name(item: pb.ItemRef, net: str, kind: pb.DrcItem | None, with_ids: bool) -> str:
    """One item of a finding: with its kind (B723) as "pad of U5 [VBUS]", "zone [GND] (old fill)", "locked
    track [GND]", "reference text of IC5", "U5" (the part itself; "locked U5"), "board edge"; from an engine
    older than B723 as "U5 on VBUS", "U5" or "net GND", and "" for an item with neither. With `with_ids` an
    item of no part gets the start of its KiCad ID too."""
    if kind is None or kind.kind == pb.DrcItem.KIND_UNSPECIFIED:
        if item.refdes and net:
            return f"{item.refdes} on {net}"
        name = item.refdes or (f"net {net}" if net else "")
    else:
        word = _ITEM_KIND_WORDS.get(kind.kind, "item")
        name = " ".join(
            part
            for part in (
                "locked" if kind.locked else "",  # a part too: "locked U5" (B848)
                word,
                f"of {item.refdes}" if item.refdes and word else item.refdes,
                f"[{net}]" if net else "",
                "(old fill)" if kind.fill_pending else "",
            )
            if part
        )
    if name and with_ids and not item.refdes and item.uuid:
        name += f" (item {item.uuid[:ITEM_ID_CHARS]})"
    return name


def finding_items(finding: pb.Finding, limit: int = 8, with_ids: bool = False) -> str:
    """What a finding names (M5-T5): each item, each name once; since B723 with its kind ("pad of U5 [VBUS]",
    "zone [GND]", "track [GND]", "reference text of IC5"), its lock and a pour's old fill, else (an engine
    older than B723) its part and net as "U5 on VBUS", "U5" or "net GND", items with neither left out.
    `nets` and `drc_items` have one entry per item, in the same order (none from older engines). A
    connection-width or length finding can name many items, so the first `limit` names, then how many more.
    `with_ids` (B471): an item of no part gets the start of its KiCad ID too when the report gives one
    ("track [GND] (item 514ea747)"), so two findings about two items of one net (two track segments that meet
    near one pad) read apart."""
    names: list[str] = []
    for index, item in enumerate(finding.items):
        net = finding.nets[index] if index < len(finding.nets) else ""
        kind = finding.drc_items[index] if index < len(finding.drc_items) else None
        name = _item_name(item, net, kind, with_ids)
        if name and name not in names:
            names.append(name)
    return first_names(names, limit)


# M5-T8b: each reason a scoped DRC leaves a type out, as the AI reads it (the engine's TypeNotChecked.why
# says the same at more length).
_NOT_CHECKED_WORDS: dict[pb.NotCheckedReason.ValueType, str] = {
    pb.NOT_CHECKED_REASON_FULL_DRC_ONLY: "only a full DRC checks them",
    pb.NOT_CHECKED_REASON_PENDING_REFILL: "about copper pour fills: a full DRC checks them",
    pb.NOT_CHECKED_REASON_BOARD_EDGE: "a part here carries a board edge, whose findings reach far parts",
    pb.NOT_CHECKED_REASON_FROM_TO_RULE: "a rule of the board uses fromTo(): only a full DRC can judge",
    pb.NOT_CHECKED_REASON_RULES_UNREADABLE: "the board's rules file didn't read: fix it, then a full DRC",
    pb.NOT_CHECKED_REASON_NEEDS_SCHEMATIC: "they compare the board with a schematic: perfboard has none yet",
}


def _types(count: int) -> str:
    return f"{count} type" if count == 1 else f"{count} types"


def not_checked_lines(report: pb.CheckReport) -> list[str]:
    """What a scoped DRC did NOT check (M5-T8b), right after its first line, so a cut answer keeps it: the
    types by reason (the long "full DRC only" list shortened, every other reason in full), the types the board
    itself turns off, the copper pours, and that no findings here is not a clean board."""
    by_reason: dict[pb.NotCheckedReason.ValueType, list[str]] = {}
    for listed in report.types_not_checked:
        by_reason.setdefault(listed.reason, []).append(listed.type)
    disabled = [
        kind for kind in report.disabled_rules if kind not in {t.type for t in report.types_not_checked}
    ]
    left_out = len(report.types_not_checked) + len(disabled)
    lines = [
        f"NOT checked here ({left_out} of {left_out + len(report.checked_types)} types; findings here say "
        "nothing about these):"
    ]
    for reason, types in sorted(by_reason.items()):
        words = _NOT_CHECKED_WORDS.get(reason, "not checked")
        shown = first_names(types, 12) if reason == pb.NOT_CHECKED_REASON_FULL_DRC_ONLY else ", ".join(types)
        lines.append(f"- {_types(len(types))}, {words}: {shown}")
    if disabled:
        lines.append(f"- {_types(len(disabled))} the board itself turns off: {', '.join(disabled)}")
    if report.pour_findings_not_checked:
        lines.append("- findings with copper pours (zone fills): a full DRC checks them")
    lines.append("so 0 errors here is not a clean board: run check_drc with no parts before you finish")
    return lines


def schematic_line(report: pb.CheckReport) -> list[str]:
    """A full DRC's types not checked (M5-T8b's review): only the schematic parity ones, which no DRC of ours
    looks for yet. Worded so it is neither a promise that KiCad checks them later (L1-D1, turn 5) nor advice
    (L1-D2: KiCad pairs a board with the schematic of its own project name, so a saved copy never pairs;
    B691)."""
    types = [t.type for t in report.types_not_checked]
    if not types:
        return []
    return [
        f"not checked ({_types(len(types))} that compare{'s' if len(types) == 1 else ''} the board with its "
        "schematic; perfboard reads no schematic, and a folder perfboard saves holds none, so KiCad can't "
        "run them there either): " + ", ".join(types)
    ]


def estimated_lines(report: pb.CheckReport, limit: int = 8) -> list[str]:
    """Overlaps of parts with no courtyard of their own (M5-T8b): estimated by perfboard, not KiCad rules,
    never counted as errors."""
    if report.estimated_count == 0:
        return []
    pairs = []
    for finding in report.estimated_findings[:limit]:
        both = " / ".join(item.refdes for item in finding.items)
        pairs.append(f"{both} ({finding.value:.2f} mm²)")
    more = report.estimated_count - len(pairs)
    return [
        f"estimated, not KiCad rules (a part with no courtyard of its own; warnings, not counted above): "
        f"{report.estimated_count} courtyard overlaps: "
        + ", ".join(pairs)
        + (f" (+{more} more)" if more > 0 else "")
    ]


# B471: the types KiCad stops at a track's first finding unless "Report all errors for each track" is ticked
# (kicad-cli's --all-track-errors). The engine always ticks it (kicad/BoardInspector.cpp, ScopedDrcSteps.cpp).
# At our KiCad pin `137344c0`, in pcbnew/drc/: drc_test_provider_copper_clearance.cpp (a track's search stops
# at its first clearance, shorting_items, tracks_crossing or hole_clearance finding),
# drc_test_provider_edge_clearance.cpp (copper_edge_clearance), drc_test_provider_solder_mask.cpp
# (solder_mask_bridge). KiCad's track list holds vias and arcs too, so with the box off a via also stops at
# its first finding; "for each track" are KiCad's own words for the box.
TRACK_LIMITED_TYPES = frozenset(
    {
        "clearance",
        "copper_edge_clearance",
        "hole_clearance",
        "shorting_items",
        "solder_mask_bridge",
        "tracks_crossing",
    }
)


def all_track_errors_line(kinds: set[str]) -> list[str]:
    """B471: one line when the report counts a type KiCad's default DRC cuts short on tracks: why the user's
    KiCad may show fewer of it (on multichannel as it ships: 24 clearance errors here, 12 in KiCad 9.0.9 by
    default, the same 24 at our pin with --all-track-errors). None on a board without such findings."""
    named = sorted(kinds & TRACK_LIMITED_TYPES)
    if not named:
        return []
    return [
        f'({", ".join(named)}: perfboard lists every finding for each track, as KiCad does with "Report all '
        "errors for each track\" ticked (kicad-cli pcb drc --all-track-errors); KiCad's default stops at the "
        "first finding of each track, so it may show fewer)"
    ]


def drc_summary(report: pb.CheckReport, max_findings: int, full_tools: bool = True) -> str:
    """Counts by type (errors first), then the first findings of each type (errors first, then warnings, B720)
    with their places, layers and items (finding_items), how many more of each and how to see them; a note
    when the copper fills are from before the latest moves (BACKLOG B41: the check reads the fills as they
    are; since M5-T9 the engine says so in report.pours);
    the findings the board itself excludes, counted apart (M5-T5, B2); and the parts whose footprint library
    couldn't be read, so weren't checked (M5-T6, B1). A scoped check (M5-T8b) says so in its first line and
    lists what it did NOT check right after it; the estimated courtyard overlaps come last before the
    findings. Its hints name only tools the AI has (`full_tools`: the router and pictures; D1-T17)."""
    counts = Counter[_FindingKey]()
    for found in report.counts:  # exact, whatever `report.findings` keeps
        if found.errors:
            counts[(pb.Finding.SEVERITY_ERROR, found.type)] = found.errors
        if found.warnings:
            counts[(pb.Finding.SEVERITY_WARNING, found.type)] = found.warnings
    capped = set(report.capped_types)
    if report.scope in (pb.CHECK_SCOPE_ITEMS, pb.CHECK_SCOPE_REGION):
        what = (
            f"{report.errors} errors, {report.warnings} warnings"
            if report.checked_types
            else "nothing was checked on this board: run check_drc with no parts"
        )
        lines = [
            f"DRC of {names(list(report.scope_parts))} only (a quick check of these parts, NOT the whole "
            f"board): {what}",
            *not_checked_lines(report),
        ]
    else:
        lines = [f"DRC: {report.errors} errors, {report.warnings} warnings", *schematic_line(report)]
    if report.pours.has_pours and report.pours.stale:
        lines.append(
            f"note: the copper fills are from before your moves (stale since revision "
            f"{report.pours.stale_since_revision}, not refilled yet), so findings about zones near moved "
            "parts may be missing or wrong" + ("; refill_zones refills them" if full_tools else "")
        )
    for (severity, kind), count in sorted(
        counts.items(), key=lambda item: (-item[0][0], -item[1], item[0][1])
    ):
        level = _level(severity)
        lines.append(f"- {kind}: {count}{' or more' if kind in capped else ''} ({level})")
    if capped:
        lines.append(
            "('or more': KiCad stops counting a type at 199, 499 for clearance and unconnected items)"
        )
    lines.extend(all_track_errors_line({kind for _, kind in counts}))
    excluded = [f"{found.type} {found.errors + found.warnings}" for found in report.excluded_counts]
    if excluded:
        lines.append(
            "excluded by the board's own project (the designer's choice, not counted above): "
            + ", ".join(excluded)
        )
    unchecked = [f"{lib.library} {lib.parts} ({lib.reason})" for lib in report.libraries_not_checked]
    if unchecked:
        lines.append(
            "parts not compared with their footprint library (not findings, not counted above): "
            + first_names(unchecked)
        )
    lines.extend(estimated_lines(report))
    head = "\n".join(lines)
    listed = _listed_by_type(report.findings, counts, max_findings, full_tools, capped)
    return fit("\n".join([head, *listed.lines(MAX_ANSWER_BYTES - len(head.encode()) - 1)]))


# B720: one listed finding's line is at most this long; a longer one names fewer items, then only counts them.
MAX_FINDING_LINE = 600

# KiCad's layer numbers (layer_ids.h) as a user reads them, for the layer a finding is on (B720).
_LAYER_WORDS: dict[int, str] = {
    0: "F.Cu (top copper)",
    2: "B.Cu (bottom copper)",
    **{2 + 2 * i: f"In{i}.Cu (inner copper {i})" for i in range(1, 31)},
    1: "F.Mask (top solder mask)",
    3: "B.Mask (bottom solder mask)",
    5: "F.Silkscreen (top silkscreen)",
    7: "B.Silkscreen (bottom silkscreen)",
    9: "F.Adhesive",
    11: "B.Adhesive",
    13: "F.Paste (top solder paste)",
    15: "B.Paste (bottom solder paste)",
    17: "User.Drawings",
    19: "User.Comments",
    21: "User.Eco1",
    23: "User.Eco2",
    25: "Edge.Cuts (the board edge)",
    27: "Margin",
    29: "B.Courtyard (bottom courtyard)",
    31: "F.Courtyard (top courtyard)",
    33: "B.Fab (bottom fabrication)",
    35: "F.Fab (top fabrication)",
}


def layer_words(layer: int) -> str:
    """The layer a finding is on, by KiCad's standard name and in plain words; "" when the finding is not
    about one layer (KiCad's UNDEFINED_LAYER, -1)."""
    if layer < 0:
        return ""
    return _LAYER_WORDS.get(layer, f"layer {layer}")


def drc_finding_line(finding: pb.Finding, with_ids: bool = False) -> str:
    """One DRC finding as the report gives it (B720): its type (and "warning" when it is one), its place, the
    layer it is on, the parts and nets it names and KiCad's own message. Nothing guessed: an item that is no
    part is named by its net only, as the report gives it; with `with_ids` (B471) also by its ID's start."""
    level = _level(finding.severity)
    warning = "" if level == "error" else f" ({level})"
    layer = layer_words(finding.layer)
    start = f"* {finding.type}{warning} at ({mm(finding.location.x_nm)}, {mm(finding.location.y_nm)}) mm" + (
        f" on {layer}" if layer else ""
    )
    line = ""
    for limit in (8, 2):
        named = finding_items(finding, limit, with_ids)
        line = start + (f" [{named}]" if named else "") + f": {finding.message}"
        if len(line.encode()) <= MAX_FINDING_LINE:
            return line
    return start + f" [{len(finding.items)} items, names too long to list]: {finding.message}"


_FindingKey = tuple[pb.Finding.Severity.ValueType, str]


def _level(severity: pb.Finding.Severity.ValueType) -> str:
    """A finding's severity as one word: error, warning or info."""
    return pb.Finding.Severity.Name(severity).removeprefix("SEVERITY_").lower()


@dataclass
class _TypeList:
    """The findings of one type and severity the report gives, and how many there are in all."""

    key: _FindingKey
    findings: list[pb.Finding]
    total: int
    capped: bool = False  # KiCad stopped counting this type: `total` is a least
    shown: int = 0
    texts: list[str] = field(default_factory=list)
    # B471: the findings whose plain line reads as another's (one pad against two track segments of one net
    # that meet near it: two findings, one place); their lines name the items' IDs.
    same: set[int] = field(init=False)

    def __post_init__(self) -> None:
        self.same = same_text_indexes(
            [drc_finding_line(finding) for finding in self.findings],
            [drc_finding_line(finding, with_ids=True) for finding in self.findings],
        )

    def text(self, index: int) -> str:
        while len(self.texts) <= index:
            at = len(self.texts)
            self.texts.append(drc_finding_line(self.findings[at], at in self.same))
        return self.texts[index]

    def more_line(self) -> str:
        """How many more of this type, after the ones shown; none when none is shown (its count line says how
        many) or none is left. "at least" when KiCad stopped counting the type."""
        more = self.total - self.shown
        if more <= 0 or self.shown == 0:
            return ""
        least = "at least " if self.capped else ""
        return f"  ... {least}{more} more {self.key[1]} {_level(self.key[0])}{'' if more == 1 else 's'}"

    def lines(self) -> list[str]:
        more = self.more_line()
        return [*(self.text(i) for i in range(self.shown)), *([more] if more else [])]

    def size(self) -> int:
        """Its lines' bytes, each with its line break."""
        return sum(len(line.encode()) + 1 for line in self.lines())


@dataclass
class _ListedFindings:
    """The findings a DRC answer lists (B720): the first of each type, errors first, then warnings, as many of
    each as max_findings asks and the answer's room holds; per type how many more; how to see the rest."""

    types: list[_TypeList]
    max_findings: int
    full_tools: bool

    def _hint(self, room_full: bool) -> str:
        if room_full:
            how = (
                "the answer is full (4 KB): check_drc with parts lists the findings that touch those parts "
                "(not the copper pours' findings; a full check_drc counts those)"
            )
        else:
            how = (
                "check_drc with a larger max_findings (how many of each type to list; one answer holds 4 KB)"
            )
        pictures = "; a picture with drc marks rings the errors (not the warnings)" if self.full_tools else ""
        return f"to see more: {how}{pictures}"

    def _grow(self, room: int) -> bool:
        """Shows one more finding of each type in turn while it fits in `room`; True if one did not fit."""
        for group in self.types:
            group.shown = 0
        used = 0
        room_full = False
        growing = [group for group in self.types if group.findings]
        while growing:
            still = []
            for group in growing:
                if group.shown >= min(self.max_findings, len(group.findings)):
                    continue
                before = group.size()
                group.shown += 1
                after = group.size()
                if used - before + after > room:
                    group.shown -= 1
                    room_full = True
                    continue
                used += after - before
                still.append(group)
            growing = still
        return room_full

    def lines(self, room: int) -> list[str]:
        """The lines in at most `room` bytes (each with its line break), whole lines only: room for the hint
        only when one comes; if even then too long, "more" lines go first, then findings from the end."""
        room_full = self._grow(room)
        hint = ""
        if any(group.shown < group.total for group in self.types):
            room_full = self._grow(room - len(self._hint(room_full=True).encode()) - 1) or room_full
            hint = self._hint(room_full)
        lines = [line for group in self.types for line in group.lines()]
        if hint:
            lines.append(hint)

        def size() -> int:
            return sum(len(line.encode()) + 1 for line in lines)

        for dropped in ("  ... ", "* "):  # the "more" lines first, then findings, from the end
            for index in range(len(lines) - 1, -1, -1):
                if size() <= room:
                    break
                if lines[index].startswith(dropped):
                    del lines[index]
        return lines if size() <= room else []


def _listed_by_type(
    findings: Sequence[pb.Finding],
    counts: Counter[_FindingKey],
    max_findings: int,
    full_tools: bool,
    capped: set[str],
) -> _ListedFindings:
    """The report's findings by type, in the order of the counts' lines (errors first, most first); a type the
    counts lack (an engine before M5-T4) after them. Each type's total is the engine's exact count."""
    by_key: dict[_FindingKey, list[pb.Finding]] = {}
    for finding in findings:
        by_key.setdefault((finding.severity, finding.type), []).append(finding)
    order = sorted(counts, key=lambda key: (-key[0], -counts[key], key[1]))
    order += sorted((key for key in by_key if key not in counts), key=lambda key: (-key[0], key[1]))
    types = [
        _TypeList(
            key, by_key.get(key, []), max(counts.get(key, 0), len(by_key.get(key, []))), key[1] in capped
        )
        for key in order
    ]
    return _ListedFindings(types, max(0, max_findings), full_tools)


def kept_in_place(report: pb.PlacementReport) -> str:
    """The parts the search kept where they were, by reason, the first MAX_NAMES named (D1-T16b Q7)."""
    by_reason: dict[str, list[str]] = {}
    for part in report.fixed:
        by_reason.setdefault(part.reason, []).append(part.part)
    room = MAX_NAMES
    groups = []
    for reason, parts in sorted(by_reason.items()):
        listed = f": {first_names(parts, room)}" if room > 0 else ""
        groups.append(f"{reason} ({len(parts)}){listed}")
        room -= min(room, len(parts))
    return f"{report.movable} of {report.parts} parts could move; kept in place: " + (
        "; ".join(groups) or "none"
    )


def search_time(report: pb.PlacementReport, limit_s: float) -> str:
    """How long the search took against its limit (D1-T16b Q2: the AI guessed its limit as its time)."""
    text = f"search {report.search_ms / 1000:.1f} s of the {limit_s:g} s limit"
    if not report.repeatable:
        text += ": stopped by the limit, so not repeatable; ask again with a larger time_limit_s"
    return text


def _gap_text(gap_nm: int, before: pb.ScoreTerms, after: pb.ScoreTerms) -> str:
    """The job's gap and the pairs closer than it, before and after (nothing without a gap)."""
    if gap_nm == 0:
        return ""
    return f"; {mm(gap_nm)} mm between parts: pairs closer than that {before.gap_pairs} -> {after.gap_pairs}"


def _rule_breakers(names: Sequence[str], gap_only: Sequence[str], words: str) -> list[str]:
    """`names` (parts breaking a rule) in two lines, those only closer than the job's gap apart from the rest:
    `words` with "breaking a rule" or "closer than the gap" put in, then the first names."""
    closer = set(gap_only)
    lines = []
    for what, parts in (
        ("breaking a rule", [part for part in names if part not in closer]),
        ("closer than the gap", [part for part in names if part in closer]),
    ):
        if parts:
            lines.append(words.format(what) + first_names(parts))
    return lines


# L1-P1: what the copper check never judges, said beside every answer it gives (the lead's addition 2: no
# sentence may read as "this placement has no copper fault").
_COPPER_NOT_JUDGED = "the other DRC types are not judged here: check_drc with no parts judges them"
_POURS_NOT_JUDGED = "pours are not judged here; the route's refill and the full DRC judge them"
_OLD_TRACKS = (
    "they go only at a route that clears the old tracks (route_board's auto after a move, or "
    "existing_tracks clear); with keep they stay, and so do these findings"
)


def _copper_names(findings: Sequence[pb.Finding], total: int, limit: int = 5) -> str:
    """The first `limit` findings as "R1 on N1, U1 on N2 (shorting_items)", then how many more of `total`."""
    shown = [f"{finding_items(finding) or 'board copper'} ({finding.type})" for finding in findings[:limit]]
    more = f" (+{total - len(shown)} more)" if total > len(shown) else ""
    return "; ".join(shown) + more


def copper_line(report: pb.PlacementReport) -> str:
    """L1-P1: what the copper check did with a committed placement, in one line ("" if it didn't run): no new
    finding on the best placement by cost, or the best one's findings and which try was taken instead; the
    findings with old tracks it let through, said as new findings that don't stop it; and what it does not
    judge."""
    check = report.copper_check
    kicad = "KiCad's clearance, short and hole-clearance checks of the moved parts"
    apart = (
        f" apart from {check.old_track_total} with the board's old tracks "
        f"({_copper_names(check.old_track_findings, check.old_track_total)}): {_OLD_TRACKS}"
        if check.old_track_total
        else ""
    )
    if check.outcome == pb.CopperCheck.OUTCOME_CLEAN_FIRST:
        line = f"copper: {kicad} found no new finding on the best placement by cost{apart}"
    elif check.outcome == pb.CopperCheck.OUTCOME_CLEAN_LATER:
        found = "finding" if check.findings_total == 1 else "findings"
        line = (
            f"copper: the best placement by cost had {check.findings_total} new {found} by {kicad} "
            f"({_copper_names(check.findings, check.findings_total)}); this is the next best with "
            f"none{apart}, try {check.seeds_checked} of {check.legal_seeds} legal by cost"
        )
    else:
        return ""
    if check.has_pours:
        line += f"; {_POURS_NOT_JUDGED}"
    return f"{line}; {_COPPER_NOT_JUDGED}"


def placement_summary(done: pb.JobDone, limit_s: float, old_tracks: bool, gap_nm: int = 0) -> str:
    """A committed placement: what the search did with the job's gap between parts (`gap_nm`), how long it
    took, what it kept in place and why, and, if the board had tracks made for the old places (`old_tracks`),
    that the next route starts from empty."""
    report = done.placement_report
    before, after = report.before, report.after
    lines = [
        done.summary,
        change_summary(done.apply_result, "parts placed"),
        f"legal: {report.legal}; wire (HPWL) {mm(before.hpwl_nm)} -> {mm(after.hpwl_nm)} mm; "
        "courtyard overlaps "
        f"{before.overlap_pairs - before.gap_pairs} -> {after.overlap_pairs - after.gap_pairs}"
        f"{_gap_text(gap_nm, before, after)}; parts outside {before.parts_outside} -> "
        f"{after.parts_outside}; decoupling distance {mm(before.pair_distance_nm)} -> "
        f"{mm(after.pair_distance_nm)} mm",
        search_time(report, limit_s),
        copper_line(report),
        kept_in_place(report),
        *_rule_breakers(
            report.illegal_fixed_parts, report.gap_only_parts, "fixed parts already {} (left as they are): "
        ),
        *_rule_breakers(report.illegal_parts, report.gap_only_parts, "still {}: "),
    ]
    if old_tracks:
        lines.append(
            f"the board's {mm(done.apply_result.metrics.routed_length_nm)} mm of tracks were made for the "
            "old places: route_board (auto) now starts from an empty board"
        )
    return fit("\n".join(line for line in lines if line))


# L1-P2: each of the search's own rules as a part breaks it, "{}" the other parts or the rule areas.
_RULE_WORDS: dict[pb.PartRuleBreak.Rule.ValueType, str] = {
    pb.PartRuleBreak.RULE_OVERLAP: "overlaps {}",
    pb.PartRuleBreak.RULE_GAP: "closer than the gap to {}",
    pb.PartRuleBreak.RULE_OFF_BOARD: "off the board",
    pb.PartRuleBreak.RULE_AREA: "outside its placement area {}",
    pb.PartRuleBreak.RULE_KEEPOUT: "in the keepout {}",
    pb.PartRuleBreak.RULE_EDGE: "not where its edge rule puts it",
}
# How many parts a refusal gives a line of their own; the rest are named on one line. A refusal longer than an
# answer may be gives fewer lines, then fewer names, so its head, its "next:" line and its time always stay.
MAX_PART_LINES = 12
# The most seeds a placement job may ask for (the engine's solvers::k_maxSeeds).
MAX_SEEDS = 256
# What "before this job" is measured on: the session's head revision when the job started (the engine's
# PlacementReport.as_given), which after an earlier place_parts or move_parts is perfboard's own placement.
_BEFORE = "before this job"


def _rule_words(rule_break: pb.PartRuleBreak) -> str:
    """One rule one part breaks, with what it breaks it against: "overlaps J2, J3 (+2 more)"."""
    others = list(rule_break.others)
    more = rule_break.others_total - len(others)
    named = ", ".join(others) + (f" (+{more} more)" if more > 0 else "")
    return _RULE_WORDS.get(rule_break.rule, "breaks a rule").format(named)


def _broken_before(given: pb.PlacementAsGiven) -> str:
    """How the movable parts broke the rules before this job, by rule: "69 too close to another part, 2 off
    the board" (a part may count under several)."""
    counts = (
        (given.too_close, "too close to another part"),
        (given.off_board, "off the board"),
        (given.area, "outside their placement areas"),
        (given.keepout, "in a keepout"),
        (given.edge, "not where their edge rules put them"),
    )
    return ", ".join(f"{count} {words}" for count, words in counts if count)


def _by_part(report: pb.PlacementReport, fixed: bool) -> dict[str, list[pb.PartRuleBreak]]:
    """The report's rule breaks of its movable (or fixed) parts, by part, in the report's order."""
    by_part: dict[str, list[pb.PartRuleBreak]] = {}
    for rule_break in report.rule_breaks:
        if rule_break.fixed == fixed:
            by_part.setdefault(rule_break.part, []).append(rule_break)
    return by_part


def part_rule_lines(
    report: pb.PlacementReport, max_lines: int = MAX_PART_LINES, max_names: int = MAX_NAMES
) -> tuple[list[str], list[str]]:
    """L1-P2: the movable parts still breaking a rule, one line each (the first `max_lines`, the rest counted
    and the first `max_names` of them named on one more line): each rule with the other parts or areas, and
    whether the part broke the same rule before this job ("before this job too") or not ("new"). Also the
    parts that broke none of their rules here before this job, by name."""
    by_part = _by_part(report, fixed=False)
    lines = []
    for part, breaks in list(by_part.items())[:max_lines]:
        rules = "; ".join(_rule_words(b) + (f" ({_BEFORE} too)" if b.as_given else " (new)") for b in breaks)
        lines.append(f"- {part}: {rules}")
    rest = list(by_part)[max_lines:]
    if rest:
        named = f": {first_names(rest, max_names)}" if max_names else ""
        lines.append(f"- and {len(rest)} more{named}")
    new_here = [part for part, breaks in by_part.items() if not any(b.as_given for b in breaks)]
    return lines, new_here


def _fixed_part_lines(report: pb.PlacementReport, max_names: int) -> list[str]:
    """The fixed parts breaking a rule: those that broke one before this job too, and those a moved part now
    meets (legal before it), apart."""
    by_part = _by_part(report, fixed=True)
    before = [
        p
        for p in report.illegal_fixed_parts
        if any(b.as_given for b in by_part.get(p, [])) or p not in by_part
    ]
    now = [p for p in report.illegal_fixed_parts if p not in before]
    lines = []
    for parts, words in (
        (before, f"fixed parts that broke a rule {_BEFORE} too (left as they are)"),
        (now, "fixed parts a moved part now meets"),
    ):
        if parts:
            lines.append(f"{words}: {first_names(parts, max_names)}")
    return lines


def _rules_head(report: pb.PlacementReport, gap_nm: int) -> str:
    """The first line of a refusal by the rules: how many movable parts broke a rule before this job, in all
    and by rule, and whether a longer search may help."""
    given = report.as_given
    moved = report.movable
    tried = f"no seed of {len(report.seeds)} placed every part legally"
    if not given.movable_breaking:
        return f"{tried}, though before this job all {moved} parts the job moves kept these rules."
    counts = (
        f"{given.movable_breaking} of the {moved} parts it moves already broke a rule {_BEFORE} "
        f"({_broken_before(given)}; a part can break more than one), so a longer search or other seeds are "
        "not likely to help."
    )
    if not given.too_close:
        return f"{tried}. {counts}"
    gap = f", and {mm(gap_nm)} mm between parts" if gap_nm else ""
    return (
        f"{tried}. This board is packed tighter than our rule allows (no two parts' courtyards may "
        f"meet{gap}): {counts}"
    )


def _rules_next(report: pb.PlacementReport, gap_nm: int, new_here: list[str]) -> str:
    """The next steps of a refusal by the rules, each one a tool can take today; none promises a placement."""
    given = report.as_given
    if not given.movable_breaking:
        seeds = min(MAX_SEEDS, 2 * max(1, len(report.seeds)))
        more = f"more seeds (place_parts with seeds {seeds}), " if len(report.seeds) < MAX_SEEDS else ""
        smaller = "a smaller gap_mm, " if gap_nm else ""
        return (
            f"next: {more}{smaller}fewer parts to move (movable), or keep the board as placed and tell the "
            "user it was not placed (route_board, then check_drc)"
        )
    tell = (
        "is packed too tight for perfboard's experimental placement"
        if given.too_close
        else "already breaks perfboard's placement rules as it is"
    )
    fix = (
        f"; {first_names(new_here)} broke none of those rules {_BEFORE}: naming them in fixed keeps them "
        "where they were"
        if new_here
        else ""
    )
    # A job with a gap: parts closer than the gap broke the rule before it too; a smaller one may place.
    smaller = "a smaller gap (place_parts with a smaller gap_mm); " if gap_nm and given.gap else ""
    return (
        f"next: {smaller}keep the board as placed and tell the user it was not placed (route_board routes "
        "it as it is, then check_drc); try moving fewer parts (place_parts with movable naming only some, "
        f"leaving out the parts above); it may still be refused; or tell the user this board {tell}{fix}"
    )


def _rules_refusal(done: pb.JobDone, limit_s: float, gap_nm: int) -> str:
    """L1-P2: a refusal by the search's own rules, in words: whether the movable parts broke the same rules
    before this job (then no longer search is offered), each part's rule, the fixed parts apart, and the next
    steps the tools can take. Fitted to an answer by giving fewer part lines, then fewer names: the head, the
    "and N more" count, the next steps and the time always stay."""
    report = done.placement_report
    head = _rules_head(report, gap_nm)
    tail = search_time(report, limit_s)
    text = ""
    for max_lines, max_names in [(n, MAX_NAMES) for n in range(MAX_PART_LINES, -1, -1)] + [(0, 5), (0, 0)]:
        part_lines, new_here = part_rule_lines(report, max_lines, max_names)
        lines = [f"{done.summary}", f"nothing changed: {head}"]
        if part_lines:
            lines.append(f"still breaking a rule in the best of {len(report.seeds)} seeds:")
            lines += part_lines
        lines += _fixed_part_lines(report, max_names)
        lines += [_rules_next(report, gap_nm, new_here), tail]
        text = "\n".join(lines)
        if len(text.encode()) <= MAX_ANSWER_BYTES:
            return text
    return fit(text)


def placement_refusal(done: pb.JobDone, limit_s: float, gap_nm: int = 0) -> tuple[str, str]:
    """A placement not taken: why, with the search's report (which parts break a rule) and its time. A refusal
    for copper (L1-P1) says the engine's reason once (it names the findings) and the next steps in the tools'
    words; a gap of 1 mm only to a job that kept less (`gap_nm`). A refusal by the search's own rules (L1-P2)
    says in the adapter's words whether the movable parts broke them before this job too, each part's rule
    and the other part, and the next steps; it offers more seeds only when they kept the rules before it."""
    report = done.placement_report
    if report.not_legal_reason == pb.PlacementReport.NOT_LEGAL_REASON_RULES:
        return done.apply_result.transaction_error.code or "PLACEMENT_NOT_LEGAL", _rules_refusal(
            done, limit_s, gap_nm
        )
    if report.not_legal_reason == pb.PlacementReport.NOT_LEGAL_REASON_COPPER:
        error = done.apply_result.transaction_error
        room = "give the parts room (place_parts with gap_mm 1), " if gap_nm < NM_PER_MM else ""
        text = (
            f"nothing changed: {error.code}: {publicname.public_words(error.message)}\nnext: {room}keep the "
            "parts named where they are (fixed), or route and check the board as placed (route_board, then "
            "check_drc)"
        )
        return error.code, fit(f"{done.summary}\n{text}\n{search_time(report, limit_s)}")
    code, text = refusal(done.apply_result)
    lines = _rule_breakers(report.illegal_parts, report.gap_only_parts, "{}: ")
    lines += _rule_breakers(report.illegal_fixed_parts, report.gap_only_parts, "fixed parts already {}: ")
    text += "".join("\n" + line for line in lines)
    return code, fit(f"{done.summary}\n{text}\n{search_time(report, limit_s)}")


def one_line(text: str) -> str:
    """`text` fit for one line of an answer or one cell of a Markdown table: its line breaks become spaces and
    its `|` becomes `/`."""
    return " ".join(text.replace("|", "/").split())


def loom_counts(loom: pb.LoomCounts, points_to: str) -> str:
    """Loom's own numbers in one line (M7b-T9): how many connections its first pass, its passes and its
    fallback (KiCad's router, when it tried any) drew; how many its plan did not draw; and how many paths its
    own check threw away before drawing them. Loom's "did not draw" is not what is left: after the route
    KiCad refills the pours, and they join some of them (on kit-dev-coldfire Loom counts 50, KiCad 37: B419).
    So the line never says "left", and `points_to` sends the reader to KiCad's count (L1-R1)."""
    line = f"the router's own count: first pass {loom.drawn_first_pass}, passes {loom.drawn_in_passes}"
    if loom.fallback_tries:
        tries = "try" if loom.fallback_tries == 1 else "tries"
        line += f", fallback {loom.drawn_fallback} ({loom.fallback_tries} {tries})"
    notes = [f"{loom.failed} tried, {loom.not_tried} not tried"] if loom.not_tried else []
    notes.append(points_to)
    line += f"; its plan did not draw {loom.failed + loom.not_tried} ({'; '.join(notes)})"
    line += f"; its own check threw away {loom.own_check_refused} paths"
    if loom.no_access:
        line += f"; no way to a pad for {loom.no_access}"
    if loom.HasField("cross_check"):
        check = loom.cross_check
        line += (
            f"; cross-check could not run: {one_line(check.error)}"
            if check.error
            else f"; cross-check {check.differences} of {check.pieces} pieces differ"
        )
    return line


class NetKind(IntEnum):
    """The kinds of net a connection left open is on, in the route answer's order (L1-R1: power and ground
    first). From the engine's net roles (`analysis::NetRoles`, the decoupling view's `rails`)."""

    POWER_OR_GROUND = 0
    OTHER_POUR = 1  # role "unknown": a copper zone is on the net, but nothing names its role
    SIGNAL = 2


# What to do with each kind (L1-R1). The engine doesn't say on which layers a net has its pour (BACKLOG B660),
# so the via is said with its "if", never as a fact about this net, and never to another net's pour (a pin of
# GND_SENSE must not go to GND's plane). The last clause is the walled-in fine-pitch pin of the L1 plan's V1
# note, said for every such net until the engine counts those pins (B661).
_POUR_HINT = (
    "if this net has its own pour on another layer, add a via from the pin to that pour in KiCad (never to "
    "another net's pour); if not, draw the track by hand; a fine-pitch pin may need a thinner track than its "
    "net class asks for"
)
_KIND_HEADS = {
    NetKind.POWER_OR_GROUND: ("power and ground", _POUR_HINT),
    NetKind.OTHER_POUR: ("other nets with a copper pour", _POUR_HINT),
    NetKind.SIGNAL: ("signal", "draw these by hand in KiCad"),
}
_ROLE_KINDS = {
    "ground": NetKind.POWER_OR_GROUND,
    "power": NetKind.POWER_OR_GROUND,
    "unknown": NetKind.OTHER_POUR,
}
# How many open connections the route answer names at most (L1-R1); fewer when their names are long, so the
# answer stays under MAX_ANSWER_BYTES.
MAX_OPEN_NAMED = 20
# How many nets the line of the ones not named lists before it only counts them.
_MAX_REST_NETS = 8
WRONG_LINE = (
    "what is wrong: run check_drc with no parts (KiCad's full DRC of the whole board); before you order, run "
    "DRC in KiCad too"
)
# Where the rest are: show_unrouted's answer is capped at 4 KB and has no offset, so it can't promise all.
REST_POINTER = (
    "show_unrouted lists them, the longest first, as many as fit in one answer; show_net NET lists one net's "
    "open connections"
)
LIST_NOT_READ = "the list of open connections could not be read: show_unrouted lists them"


@dataclass(frozen=True)
class OpenConnection:
    """One connection the route left open, as KiCad's unrouted view names it: its net, its two ends (a pad,
    "U3.4", or a piece of copper by its place, "via@12.5,30.1") and its straight length."""

    net: str
    a: str
    b: str
    length_mm: float
    kind: NetKind


def open_connections(unrouted: dict[str, Any], decoupling: dict[str, Any]) -> list[OpenConnection]:
    """Every connection in the unrouted view (`unrouted`, asked uncapped), in its order (the longest first),
    each with its net's kind. `decoupling` is the decoupling view, whose `rails` give each power, ground or
    unknown net's role (any other net is signal)."""
    kinds = {
        rail["net"]: _ROLE_KINDS.get(rail["role"], NetKind.SIGNAL) for rail in decoupling.get("rails", [])
    }
    return [
        OpenConnection(
            item["net"], item["a"], item["b"], float(item["len_mm"]), kinds.get(item["net"], NetKind.SIGNAL)
        )
        for item in unrouted.get("unrouted", [])
    ]


def left_lines(
    left: int, still_open: Sequence[OpenConnection] | None, named: int = MAX_OPEN_NAMED
) -> list[str]:
    """What is left after a route (L1-R1, the launch's exit check 2c): KiCad's count (`left`, the route
    report's `unrouted_after`), then the connections of KiCad's list (`still_open`; None when it could not be
    read), power and ground first, then the longest: the first `named` with what to do, then how many more on
    which nets and where to see them."""
    counted = f"left: {left} connections (KiCad's count after the route, its pours refilled)"
    if still_open is None:
        return [counted, LIST_NOT_READ]
    if left == 0 and not still_open:
        return [f"{counted}: every connection is joined"]
    ordered = sorted(still_open, key=lambda connection: connection.kind)  # stable: the longest first kept
    shown = ordered[:named]
    first = f"; the first {len(shown)} named" if len(shown) < min(len(ordered), MAX_OPEN_NAMED) else ""
    lines = [f"{counted}, power and ground first, then the longest{first}:"]
    if len(still_open) != left:  # one KiCad count, read twice: never seen to differ, but said if it does
        lines.append(f"note: KiCad's list below holds {len(still_open)}; show_unrouted is the one to trust")
    for kind, (what, hint) in _KIND_HEADS.items():
        of_kind = sum(1 for connection in ordered if connection.kind == kind)
        if of_kind:
            lines.append(f"{what} ({of_kind}): {hint}")
            lines.extend(f"- {c.net}: {c.a} to {c.b} ({c.length_mm:g} mm)" for c in shown if c.kind == kind)
    rest = ordered[len(shown) :]
    if rest:
        nets = [f"{net} {count}" for net, count in Counter(c.net for c in rest).most_common()]
        lines.append(f"{len(rest)} more not named here: {first_names(nets, _MAX_REST_NETS)}")
        lines.append(REST_POINTER)
    return lines


def route_summary(
    done: pb.JobDone, tracks: ExistingTracks, still_open: Sequence[OpenConnection] | None
) -> str:
    """A route, taken or not (L1-R1). Taken: what the router joined, the revision (high up, so no cut can take
    it), what is left by KiCad's count with the open connections of KiCad's list (`still_open`, None when it
    could not be read) named as many as fit, where to see what is wrong, then the router's own numbers. Not
    taken: that nothing changed and why, what the route would have left by KiCad's count, then the router's
    own numbers."""
    if not done.HasField("route_report"):
        return refusal(done.apply_result)[1]
    report = done.route_report
    if not done.apply_result.committed:
        lines = [
            refusal(done.apply_result)[1],
            f"the route that was not taken would have left {report.unrouted_after} (KiCad's count)",
            f"existing tracks: {tracks.used} ({tracks.why})",
            *_router_lines(report, "KiCad's count above is what it would have left"),
        ]
        return fit("\n".join(lines))
    joined = max(0, report.connections - report.unrouted_after)  # floored as kernel::Completion floors it
    head = [
        f"routed with {router_name(report.router or 'freerouting')} in {report.router_ms / 1000:.1f} s: "
        f"{joined} of {report.connections} connections joined ({report.completion * 100:.1f} %); tracks "
        f"{mm(report.routed_length_nm)} mm, vias {report.via_count}"
    ]
    if not tracks.clear:  # the board's own tracks stayed: the count above has what they joined too
        by_route = max(0, report.unrouted_before - report.unrouted_after)
        head.append(
            f"of these, this route joined {by_route}; the others were joined by the board's own tracks"
        )
    head.append(change_summary(done.apply_result, "routed"))
    tail = [
        # The place for L1-V1's line (the lead's decision): power pins that leave their pad with a track
        # thinner than their net class asks for, how many and on which parts. The engine doesn't count them
        # yet (BACKLOG B661); until it does, the pour hint says it as a "may".
        WRONG_LINE,
        f"existing tracks: {tracks.used} ({tracks.why})",
        *_router_lines(report, "KiCad's count above is what is left"),
    ]
    named = MAX_OPEN_NAMED
    while True:  # fewer names until the answer fits: the counts and the revision are never cut
        text = "\n".join([*head, *left_lines(report.unrouted_after, still_open, named), *tail])
        if len(text.encode()) <= MAX_ANSWER_BYTES or named == 0:
            return fit(text)
        named -= 1


def _router_lines(report: pb.RouteReport, points_to: str) -> list[str]:
    """What the router did beyond the counts: the copper it changed, Loom's own numbers (`points_to`: where
    its line sends the reader for KiCad's count), what it could not keep to or try, and whether a clock or the
    budget cut it short."""
    # What the route did to the copper (D1-T16b Q2: a rip-up that changed nothing looked like no rip-up).
    copper = (
        f"tracks and vias: {report.created_items} added, {report.removed_items} of the board's own replaced"
    )
    if report.session_items_skipped:
        copper += f", {report.session_items_skipped} of Freerouting's items KiCad could not use"
    lines = [copper]
    # M7b-T9: Loom's own counts: what each stage drew, what its plan did not draw, what its check refused.
    if report.HasField("loom"):
        lines.append(loom_counts(report.loom, points_to))
    # M7-T11: what Loom could not keep to by itself; check_drc judges both.
    if report.rules_left_to_drc:
        lines.append(
            "board rules the router can't read (they name a place), left to check_drc: "
            + ", ".join(report.rules_left_to_drc)
        )
    if report.nets_not_tried:
        lines.append(
            "nets the board's layer rules or the job's layers leave no way, not tried: "
            + ", ".join(report.nets_not_tried)
        )
    # M7-T12b: a call that ran as long as a clock limit may have been cut short, so the route may differ.
    if report.may_have_hit_time_limit:
        lines.append(
            "a call into KiCad's router ran as long as its time limit: the same job may give another route"
        )
    # M7-T12g, T12h: the job's time budget stopped Loom's passes or its via clean-up; the best drawing so far
    # was taken in.
    if report.rip_up_cut_short:
        lines.append(
            "the time budget cut the router's passes short: the best drawing so far was "
            "taken in; a larger budget may route more"
        )
    return lines


# M5-T19: check_physics, the engine's physics estimates (Analyze, M5-T18) as one answer. The checks by the
# tool's names, in the engine's kinds. The engine builds others (IR drop, EMC, heat) as names only and
# refuses them: the tool never offers them.
PHYSICS_CHECKS: dict[str, pb.AnalysisKind.ValueType] = {
    "power_loops": pb.ANALYSIS_KIND_LOOP_AREA,
    "return_path": pb.ANALYSIS_KIND_RETURN_PATH,
    "too_thin": pb.ANALYSIS_KIND_TOO_THIN,
}
_PHYSICS_TITLES = {"power_loops": "power loops", "return_path": "return path", "too_thin": "too thin"}
# How many names a list in a check's answer gives before it only counts them.
_PHYSICS_NAMES = 20
PHYSICS_HEAD = (
    "estimates from the board's geometry by simple rules, not measurements; a finding is a place to look, "
    "not a verdict, and none found does not mean the board is right"
)


def physics_checks(checks: Sequence[str], has_currents: bool) -> list[str]:
    """The checks to run, each once, in the order asked; none named: every check that needs no input (power
    loops, return path), and too thin when currents are given (with none, every net reads "not checked")."""
    if not checks:
        return ["power_loops", "return_path", *(["too_thin"] if has_currents else [])]
    unknown = [check for check in checks if check not in PHYSICS_CHECKS]
    if unknown:
        raise ValueError(f"no check named {', '.join(unknown)}: the checks are {', '.join(PHYSICS_CHECKS)}")
    return list(dict.fromkeys(checks))


def _at(point: pb.Vec2) -> str:
    return f"({mm(point.x_nm)}, {mm(point.y_nm)})"


def _named(names: Sequence[str], limit: int = _PHYSICS_NAMES) -> str:
    """Names, the first `limit`, then how many more."""
    shown = ", ".join(names[:limit])
    return shown + (f" and {len(names) - limit} more" if len(names) > limit else "")


def _source_words(source: pb.Source) -> str:
    return ", ".join(part for part in (source.title, source.locator) if part) or "no source given"


@dataclass
class _PhysicsBlock:
    """One check's answer: what always stays (`top`; the `brief` line in the default form, the full `limits`
    with details), its findings in order of need, and, with details, what goes first when the answer is full
    (`extras`: its sources and its heuristics; `extras_note` says they are left out)."""

    name: str
    top: list[str]
    findings: list[str]
    limits: list[str]
    extras: list[str]
    extras_note: str
    brief: str = ""


def _brief(report: pb.AnalysisReport) -> str:
    """The default form's one line of limits: the engine's brief sentence (M5-T19), and where the rest is."""
    return (
        f"  an estimate, not a measurement: {report.limits_brief} (the full list of what it can't know, its "
        "rules of thumb and sources: check_physics with details true)"
    )


def _limits(report: pb.AnalysisReport) -> list[str]:
    """That it is an estimate and what it can't know, in the engine's own words: never left out."""
    return [
        f"  what it is: {report.estimate}",
        "  what it can't know:",
        *(f"  * {line}" for line in report.cant_know),
    ]


def _extras(
    name: str, report: pb.AnalysisReport, more_sources: Sequence[pb.Source] = ()
) -> tuple[list[str], str]:
    sources = [*report.sources, *more_sources]
    lines = []
    if sources:
        lines.append("  sources: " + "; ".join(_source_words(source) for source in sources))
    if report.heuristics:
        lines.append("  heuristics (our own rules, no source behind them): " + "; ".join(report.heuristics))
    note = (
        f"  (left out for room: its heuristics ({len(report.heuristics)}) and sources ({len(sources)}); "
        f"ask for {name} alone)"
    )
    return lines, note


def _scope_left(report: pb.AnalysisReport, what: str) -> list[str]:
    left = report.left_out_by_scope
    return [f"the scope left out {left} {what}"] if left else []


def _stackup_line(report: pb.AnalysisReport, what: str) -> list[str]:
    if not report.stackup_assumed:
        return []
    why = f" ({report.stackup_why_assumed})" if report.stackup_why_assumed else ""
    return [f"the {what} are KiCad's default stackup's, a stand-in, not this board's{why}"]


def _power_loops_block(report: pb.AnalysisReport) -> _PhysicsBlock:
    loops = report.power_loops
    findings = []
    # Longest first, as the other findings are worst first; the engine's order (chips in natural refdes
    # order) breaks ties, and loops with no length come last, in that order.
    ordered = sorted(loops.hot_loops, key=lambda hot: -hot.loop.length_nm if hot.HasField("loop") else 1)
    for hot in ordered:
        head = f"- {hot.ic} ({hot.ic_value}) {hot.switch_net}, a {hot.kind}"
        if hot.HasField("loop"):
            loop = hot.loop
            findings.append(
                f"{head}: hot loop {mm(loop.length_nm)} mm through {loop.capacitor} "
                f"({loop.capacitor_value}): {loop.capacitor} + to {loop.ic_pin} {mm(loop.to_pin_nm)} mm, "
                f"{loop.ic_ground} to {loop.capacitor} - {mm(loop.from_ground_nm)} mm; switch pin to the "
                f"inductor {mm(hot.switch_node_nm)} mm straight"
            )
        else:
            findings.append(
                f"{head}: no hot loop measured; switch pin to the inductor {mm(hot.switch_node_nm)} mm "
                f"straight: {hot.why}"
            )
    longest = sorted(loops.decoupling_loops, key=lambda loop: -loop.length_nm)  # stable: ties keep order
    findings.extend(
        f"- decoupling {loop.capacitor} ({loop.capacitor_value}) at {loop.ic_pin}, ground {loop.ic_ground}: "
        f"{mm(loop.length_nm)} mm"
        for loop in longest
    )
    extras, note = _extras("power_loops", report)
    top = [report.summary, *_scope_left(report, "loops")]
    if loops.hot_loops:
        top.append(
            "hot loops (found by pin names, a heuristic), then decoupling loops, each the longest first"
        )
    return _PhysicsBlock("power_loops", top, findings, _limits(report), extras, note, _brief(report))


def _fast_words(likely_fast: str) -> str:
    return f"likely fast ({likely_fast})" if likely_fast else "no name calls it fast"


def _return_path_block(report: pb.AnalysisReport) -> _PhysicsBlock:
    path = report.return_path
    top = [report.summary, *_scope_left(report, "gaps and layer changes")]
    top.extend(_stackup_line(report, "layer heights"))
    if not path.has_tracks:
        top.append("the board has no tracks: nothing was checked")
    not_checked = [
        f"{count} {what}"
        for count, what in (
            (path.pieces_with_no_plane, "pieces of signal track with no plane layer next to theirs"),
            (path.vias_with_no_plane_near, "signal vias with no plane fill near on a layer"),
            (path.plane_zones_unfilled, "ground or power pours with no fill (no plane seen there)"),
        )
        if count
    ]
    if path.unknown_nets:
        not_checked.append(f"{len(path.unknown_nets)} nets no name rule places as a plane or a signal")
    checked = (
        f"looked at {path.signal_pieces} straight pieces of signal track and {path.signal_vias_changing} "
        "signal vias that change layer"
    )
    top.append(checked + ("; not checked: " + "; ".join(not_checked) if not_checked else ""))
    findings = []
    for gap in path.gaps:
        line = f"- {gap.kind} gap: {gap.why}; from {_at(gap.start)} to {_at(gap.end)} mm; " + _fast_words(
            gap.likely_fast
        )
        findings.append(line)
    findings.extend(
        f"- layer change: {change.why}; {_fast_words(change.likely_fast)}" for change in path.layer_changes
    )
    extras, note = _extras("return_path", report)
    return _PhysicsBlock("return_path", top, findings, _limits(report), extras, note, _brief(report))


def _width_line(check: pb.TrackWidthCheck) -> str:
    why = check.why if check.why.startswith(check.verdict) else f"{check.verdict}: {check.why}"
    line = f"- {check.net} on {check.layer}: {why}"
    if check.verdict != "not checked":
        line += (
            f"; the narrowest from {_at(check.narrowest.start)} to {_at(check.narrowest.end)} mm; current: "
            f"{_source_words(check.current_ma.source)}"
        )
        if "stand-in" in check.current_ma.source.quote.lower():
            line += " (its source calls this current a stand-in)"
    return line


def _too_thin_block(report: pb.AnalysisReport, is_region: bool) -> _PhysicsBlock:
    thin = report.too_thin
    top = [report.summary, *_scope_left(report, "checks (a net on a layer)")]
    if is_region:
        top.append(
            "in a region, a net's verdict is about its narrowest track on that layer anywhere on the board, "
            "which may lie outside the region"
        )
    top.extend(_stackup_line(report, "copper weights"))
    if thin.nets_with_no_current:
        top.append(f"not checked, no current given: {_named(thin.nets_with_no_current, 8)}")
    for names, what in (
        (thin.given_not_on_board, "given, but no net of that name on the board"),
        (thin.given_with_no_tracks, "given, but the net has no tracks"),
        (thin.given_twice, "given twice: only the first counts"),
    ):
        if names:
            top.append(f"{what}: {_named(names, 8)}")
    if thin.tracks_with_no_net:
        top.append(f"{thin.tracks_with_no_net} tracks are on no net: no current can be given them")
    findings = [_width_line(check) for check in thin.checks]
    for node in thin.switch_nodes:
        narrowest = (
            f", the narrowest {mm(node.narrowest_width_nm)} mm" if node.HasField("narrowest_width_nm") else ""
        )
        pours = f", pours on {', '.join(node.pour_layers)}" if node.pour_layers else ""
        findings.append(
            f"- switch node {node.ic} {node.net}: tracks {mm(node.routed_nm)} mm in {node.tracks} tracks and "
            f"{node.vias} vias (straight line {mm(node.straight_nm)} mm){narrowest}{pours}"
        )
    extras, note = _extras("too_thin", report, thin.method_sources)
    if thin.method_warnings:
        extras.append("  the width method's warnings: " + " ".join(thin.method_warnings))
        note += " (with the width method's warnings)"
    return _PhysicsBlock("too_thin", top, findings, _limits(report), extras, note, _brief(report))


def _physics_block(report: pb.AnalysisReport, is_region: bool) -> _PhysicsBlock:
    if report.kind == pb.ANALYSIS_KIND_LOOP_AREA:
        return _power_loops_block(report)
    if report.kind == pb.ANALYSIS_KIND_RETURN_PATH:
        return _return_path_block(report)
    return _too_thin_block(report, is_region)


def _physics_scope(result: pb.AnalyzeResult, region_mm: Sequence[float] | None) -> str:
    if result.scope == pb.CHECK_SCOPE_REGION and region_mm is not None and len(region_mm) == 4:
        x1, y1, x2, y2 = region_mm
        low = (min(x1, x2), min(y1, y2))
        high = (max(x1, x2), max(y1, y2))
        return f"the region ({low[0]:g}, {low[1]:g}) to ({high[0]:g}, {high[1]:g}) mm"
    if result.scope == pb.CHECK_SCOPE_ITEMS:
        named = [
            *([f"parts {_named(result.scope_parts, 8)}"] if result.scope_parts else []),
            *([f"nets {_named(result.scope_nets, 8)}"] if result.scope_nets else []),
        ]
        return "only " + "; ".join(named)
    return "the whole board"


def _stale_line(result: pb.AnalyzeResult, blocks: Sequence[str]) -> list[str]:
    """Said first when the checks read pour fills made for another placement (M5-T18's fills_stale)."""
    stale = [_PHYSICS_TITLES[name] for name in blocks]
    if not stale:
        return []
    since = result.pours.stale_since_revision
    return [
        f"first: the copper pours are stale since revision {since} (parts moved since they were filled), and "
        f"{' and '.join(stale)} read those old fills, so findings near the moved parts may be wrong: "
        "refill_zones refills them, then call check_physics again"
    ]


_SCOPE_WORDS = "a scope (parts, nets or region_mm)"


def _more_line(block: _PhysicsBlock, count: int, is_alone: bool) -> str:
    """How many findings of a check are not shown, and how to see them: a scope when it was asked alone,
    else that check alone too (too thin with the same currents)."""
    currents = " with the same currents" if block.name == "too_thin" else ""
    if count == 0:
        how = f"ask for {_SCOPE_WORDS}" if is_alone else f"ask for this check alone{currents}"
        return f"  ... {len(block.findings)} findings, none shown here (no room): {how}"
    how = f"ask for {_SCOPE_WORDS}" if is_alone else f"ask for this check alone{currents}, or {_SCOPE_WORDS}"
    return f"  ... {len(block.findings) - count} more: {how}"


def _deferred_line(name: str) -> str:
    """With details only: a check whose full limits don't fit beside the others."""
    more = " and the same currents" if name == "too_thin" else ""
    return (
        f"{_PHYSICS_TITLES[name]}: its details don't fit beside the others in 4 KB: call check_physics with "
        f'checks ["{name}"] and details true{more}'
    )


@dataclass
class _PhysicsLayout:
    """How much of each check an answer shows: the checks kept (`kept`), how many findings of each
    (`shown`), whether its sources and heuristics are in (`extras`), and the checks named for later."""

    first: list[str]
    details: bool = False
    kept: list[_PhysicsBlock] = field(default_factory=list)
    shown: list[int] = field(default_factory=list)
    extras: list[bool] = field(default_factory=list)
    later: list[str] = field(default_factory=list)

    def text(self) -> str:
        lines = list(self.first)
        for block, count, has_extras in zip(self.kept, self.shown, self.extras, strict=True):
            lines.extend(block.top)
            lines.extend(block.findings[:count])
            if count < len(block.findings):
                lines.append(_more_line(block, count, len(self.kept) == 1 and not self.later))
            if not self.details:
                lines.append(block.brief)
                continue
            lines.extend(block.limits)
            lines.extend(block.extras if has_extras else [block.extras_note])
        lines.extend(_deferred_line(name) for name in self.later)
        return "\n".join(lines)

    def size(self) -> int:
        return len(self.text().encode())

    def keep_or_name(self, blocks: Sequence[_PhysicsBlock], limit: int) -> None:
        """The default form keeps every check: its summary and brief line always fit. With details, a check is
        kept if its full limits fit beside the kept ones with every kept check's first finding; the first
        always (one check's full limits fit in 4 KB). So a check kept always shows its first finding when it
        fits, and a long list of one check can't leave another with none."""
        for index, block in enumerate(blocks):
            kept = [*self.kept, block]
            trial = _PhysicsLayout(
                self.first,
                details=self.details,
                kept=kept,
                shown=[min(1, len(one.findings)) for one in kept],
                extras=[False] * len(kept),
                later=[*self.later, *(later.name for later in blocks[index + 1 :])],
            )
            if not self.details or not self.kept or trial.size() <= limit:
                self.kept.append(block)
                self.shown.append(0)
                self.extras.append(False)
            else:
                self.later.append(block.name)

    def fill(self, limit: int) -> None:
        """Findings one of each check at a time, so no check's list pushes the others out. With details, each
        check's sources and heuristics come first, after its first finding: the caller asked for them."""
        if self.details:
            self.shown = [min(1, len(block.findings)) for block in self.kept]
            self.add_extras(limit)
        full = [False] * len(self.kept)
        growing = True
        while growing:
            growing = False
            for index, block in enumerate(self.kept):
                if full[index] or self.shown[index] == len(block.findings):
                    continue
                self.shown[index] += 1
                if self.size() > limit:
                    self.shown[index] -= 1
                    full[index] = True
                else:
                    growing = True
        self.add_extras(limit)

    def add_extras(self, limit: int) -> None:
        """Each check's sources and heuristics, with details, if they fit."""
        for index in range(len(self.kept) if self.details else 0):
            if self.extras[index]:
                continue
            self.extras[index] = True
            if self.size() > limit:
                self.extras[index] = False


def physics_answer(
    result: pb.AnalyzeResult,
    asked: Sequence[str],
    region_mm: Sequence[float] | None = None,
    limit: int = MAX_ANSWER_BYTES,
    details: bool = False,
) -> str:
    """check_physics' answer (M5-T19): a stale-fills line first when the fills are stale; the head; then for
    each check asked, in the order asked: its one-line summary, the lines that must stay, its findings, as
    many as fit (one of each check at a time; power loops: hot loops longest first, then decoupling loops
    longest first; return path and too thin: the engine's order, worst first within each kind), then how
    many more, and its limits.
    Default form: every check, each with one line "an estimate, not a measurement: <the engine's brief
    sentence> (...: check_physics with details true)". With `details`: what it is and every can't-know line
    (never cut), then its sources and heuristics when they fit; a check whose full limits don't fit beside
    the ones before it is named, with how to ask for it alone with details, and none of its numbers shown."""
    by_kind = {report.kind: report for report in result.reports}
    reports = {name: by_kind[PHYSICS_CHECKS[name]] for name in asked if PHYSICS_CHECKS[name] in by_kind}
    first = _stale_line(result, [name for name, report in reports.items() if report.fills_stale])
    first.append(
        f"check_physics at revision {result.revision}, {_physics_scope(result, region_mm)}: {PHYSICS_HEAD}"
    )
    layout = _PhysicsLayout(first, details=details)
    is_region = result.scope == pb.CHECK_SCOPE_REGION
    layout.keep_or_name([_physics_block(report, is_region) for report in reports.values()], limit)
    layout.fill(limit)
    return fit(publicname.public_words(layout.text()), limit)
