"""The lines of exit check 2 for the launch board bar (L1-T8b): one verdict per line, a to f, for each row;
and the check of the limits page (line g). The L1 plan's exit check 2 (as replaced on 2026-11-19), in short:

  a. no hang: every run ends within its time budget plus 60 s (B605);
  b. the same result twice: the same placement digest and the same track list hash;
  c. the count is KiCad's, and named: the route answer's "left" is the `unconnected_items` count of KiCad's
     full DRC, and the connections the answer names are in KiCad's list (by net and the parts of both ends:
     a finding names a pad's part, not the pad, B662);
  d. nothing wrong drawn by the router: no new copper finding of M7b's check 4 types that names a track or a
     via (or a pour) after the route, compared by items (findingkeys.py);
  e. no silent bad placement: no new shorting_items, clearance or hole_clearance finding after the placement
     was committed, compared by items against the board as given. Two kinds of finding are set apart and
     counted, not judged: one that names an old unlocked track, arc track or via (the route clears it) and one
     that names a pour whose fill waits for a refill (the refill redraws it): L1-P1's rule, read from the
     engine's own item kinds and locks (B723, B832). One locked track or via among the items makes a finding
     count. A run saved before those fields existed is read by the board file's IDs instead (B780);
  f. nothing worse than the first run: no row leaves more connections than its row of the first run;
  g. the limits page's table equals this run's table cell for cell (`check_page`; the page is L1-T9's).

Each verdict is "pass", "MISS" (with its number), "not judged yet" (with the reason) or "n/a" (with the
reason: nothing was routed or placed, so the line has nothing to judge). Completion and vias are shown in the
bar's table and never judged (the re-plan's words). Two columns say how a placement was refused
(REFUSAL_COLUMNS, L1-T8c): for copper, or because the board is packed tighter than the rules allow; they are
read from the run's own answer and judge nothing. The last column is exit check 3, the physics
(`line_physics`, built in L1-T8b's second run): judged like a line, its MISS counted with the lines'.

The text of a cell goes into the public table (publictable.py), so it holds no task number, backlog number,
exit check number, internal name or file name: plain words only.
"""

from __future__ import annotations

import json
import re
from collections import Counter
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from d1demo.clireport import CliReport, cli_problems
from d1demo.findingkeys import (
    APART_POUR,
    APART_TRACKS,
    COUNTED,
    LOCKED,
    Record,
    apart_by_file,
    apart_by_kinds,
    names_a_uuid_item,
    new_findings,
    readings_disagree,
    said,
)
from perfboard_mcp import answers, publicname

# Each row is made this many times, every run in a fresh engine.
RUNS_PER_ROW = 2
# Exit check 2a: a run ends within its time budget plus this many seconds.
GRACE_S = 60
# The as-shipped run opens the board and runs a full DRC: it has no route or placement to budget for.
SHIPPED_BUDGET_S = 60
# What a "not judged yet" says of a run made before L1-T8b: its file lacks the facts a line needs.
OLD_RUN = "saved in the run's file (made by an older version of this test)"
# What d and e say when the board as shipped did not open (its run hung or failed): nothing to compare with.
UNOPENED = "the as-shipped run did not finish"
NO_OLD_TRACKS = "the run has no record of old tracks or of the kinds of items"
# The code the engine answers a placement it cannot make legal with.
REFUSED_CODE = "PLACEMENT_NOT_LEGAL"
# Where the first run's connections left come from (see `load_baseline`).
BASELINE_PATH = Path(__file__).with_name("launch_first_run.json")

PASS, MISS, NOT_YET, NA = "pass", "MISS", "not judged yet", "n/a"
YES, NO = "yes", "no"
# The lines' column titles: plain words (the table goes on a public page). The letters are the lines' own.
LINE_NAMES = {
    "a": "No hang",
    "b": "Same result twice",
    "c": "Left is KiCad's count, and named (kicad-cli, saved board)",
    "c_engine": "Left is KiCad's count, and named (engine's own DRC, not the saved board)",
    "d": "Router drew nothing wrong",
    "e": "Placement adds nothing wrong",
    "f": "Not worse than our first measured run",
}
# Exit check 2e's finding types: what a placement can break between parts, or a part and copper (B615).
PLACEMENT_TYPES = ("shorting_items", "clearance", "hole_clearance")


@dataclass(frozen=True)
class Verdict:
    """One line's verdict on one row."""

    status: str
    note: str = ""

    def cell(self) -> str:
        return f"{self.status}: {self.note}" if self.note else self.status

    def as_json(self) -> dict[str, str]:
        return {"status": self.status, "note": self.note}


# --- a run, and what became of it ---


def run_kind(run: dict[str, Any]) -> str:
    """ "ok" (routed), "refused" (the placement was refused: nothing was routed), "failed" (the engine failed
    it) or "hung" (stopped at its limit). A first-run record of a refused placement was written as failed."""
    if "hung" in run:
        return "hung"
    if "failed" in run:
        refused = run.get("placement") == "ours" and run["failed"].get("code") == REFUSED_CODE
        return "refused" if refused else "failed"
    return "refused" if "placement_refused" in run else "ok"


def refusal(run: dict[str, Any]) -> dict[str, Any]:
    """The code and message of a refused placement (run_kind "refused"), and nothing else of the record."""
    found = run.get("placement_refused") or run.get("failed") or {}
    return {"code": found.get("code", ""), "message": found.get("message", "")}


def run_budget_s(placement: str) -> float:
    """The time a run's steps are given: the route's (and, for ours, the placement search's) budget."""
    if placement == "as shipped":
        return float(SHIPPED_BUDGET_S)
    route = float(answers.DEFAULT_ROUTE_S)
    return route + float(answers.DEFAULT_PLACE_S) if placement == "ours" else route


def run_limit_s(placement: str) -> float:
    """Exit check 2a: a run's budget plus GRACE_S; a run still going after it is stopped, written "hung"."""
    return run_budget_s(placement) + GRACE_S


def duration_s(run: dict[str, Any]) -> float:
    """How long a run took, in s: when it was stopped, when it failed, else its last load sample's time (the
    run's own clock)."""
    if "hung" in run:
        return float(run["hung"]["after_s"])
    if "failed" in run:
        return float(run["failed"]["after_s"])
    loads = run.get("loads") or []
    if loads:
        return float(loads[-1][0])
    return float(sum(run.get("steps_ms", {}).values())) / 1000.0


def _finished(runs: list[dict[str, Any]]) -> list[dict[str, Any]]:
    return [run for run in runs if run_kind(run) == "ok"]


def _why_nothing_finished(runs: list[dict[str, Any]]) -> Verdict:
    """n/a for a line that needs a routed run, when there is none: why."""
    kinds = {run_kind(run) for run in runs}
    if kinds == {"refused"}:
        return Verdict(NA, "the placement was refused: nothing was routed")
    if not runs:
        return Verdict(NOT_YET, "no run recorded")
    names = ", ".join(sorted(kinds - {"ok"})) or "none"
    return Verdict(NA, f"no run finished ({names})")


_CODE = re.compile(r"\b[A-Z]{4,}(?:_[A-Z0-9]+)*\b|\b[A-Z]+(?:_[A-Z0-9]+)+\b")


def code_words(text: str) -> str:
    """`text` with every engine code in words for a public cell: "PLACEMENT_NOT_LEGAL" is "placement not
    legal", "INTERNAL: it broke" is "internal: it broke"."""
    return _CODE.sub(lambda found: found.group().lower().replace("_", " "), text)


def _short(text: str, size: int = 90) -> str:
    """One line of `text`, cut at a word end with "..." when it is longer than `size`."""
    text = " ".join(text.split())
    if len(text) <= size:
        return text
    cut = text[: size - 3]
    return (cut.rsplit(" ", 1)[0] if " " in cut else cut).rstrip(",;:") + "..."


# --- a: no hang ---


def line_a(runs: list[dict[str, Any]], placement: str) -> Verdict:
    limit = run_limit_s(placement)
    if len(runs) < RUNS_PER_ROW:
        return Verdict(NOT_YET, f"{len(runs)} of {RUNS_PER_ROW} runs recorded")
    hung = [run for run in runs if run_kind(run) == "hung"]
    long = [run for run in runs if run_kind(run) != "hung" and duration_s(run) > limit]
    if not hung and not long:
        return Verdict(PASS)
    parts = []
    if hung:
        stopped_at = hung[0]["hung"]["limit_s"]  # the limit the run was stopped at, as recorded
        parts.append(f"hung: {len(hung)} of {len(runs)} runs stopped at {stopped_at:g} s")
    if long:
        slowest = max(duration_s(run) for run in long)
        parts.append(f"{len(long)} ended after {slowest:,.0f} s (limit {limit:g} s)")
    return Verdict(MISS, "; ".join(parts))


# --- b: the same result twice ---


def line_b(runs: list[dict[str, Any]]) -> Verdict:
    if len(runs) < RUNS_PER_ROW:
        return Verdict(NOT_YET, f"{len(runs)} of {RUNS_PER_ROW} runs recorded")
    kinds = [run_kind(run) for run in runs]
    if "hung" in kinds:
        return Verdict(MISS, "a run hung")
    if "failed" in kinds:
        code = next(run["failed"]["code"] for run in runs if run_kind(run) == "failed")
        return Verdict(MISS, f"a run failed: {code_words(code)}")
    if set(kinds) == {"refused"}:
        same = len({json.dumps(refusal(run), sort_keys=True) for run in runs}) == 1
        return Verdict(PASS, "both refused the same way") if same else Verdict(MISS, "the refusals differ")
    if "refused" in kinds:
        return Verdict(MISS, "one run refused the placement and one routed")
    hashes = [str(run.get("tracks_sha256", "")) for run in runs]
    if "" in hashes:
        return Verdict(MISS, "a run has no track list hash")
    digests = [run.get("placement_sha256") for run in runs]
    differs = []
    if len(set(hashes)) > 1:
        differs.append("track lists differ: " + ", ".join(h[:8] for h in hashes))
    if None not in digests and len(set(digests)) > 1:
        differs.append("placement digests differ")
    if differs:
        return Verdict(MISS, "; ".join(differs))
    if None in digests:
        return Verdict(NOT_YET, f"no placement digest {OLD_RUN}; the track lists are equal")
    return Verdict(PASS)


# --- c: the count is KiCad's, and named ---

_LEFT_LINE = re.compile(r"^left: (\d+) connections \(KiCad's count", re.MULTILINE)
_NAMED = re.compile(r"^- (.+?): (\S+) to (\S+) \(", re.MULTILINE)
_MORE_NOT_NAMED = "more not named here"
# An end that is not a pad, as the unrouted view names it: its kind and place ("via@12.5,30.1").
_COPPER_END = re.compile(r"^(?:item|pad|via|track|arc|zone)@-?[0-9.]+,-?[0-9.]+$")
# The words that make a number read as what is left (L1-R1: the answer shows one number for it, on its "left:"
# line). A number before the word ("3 left", "3 more connections not routed") or after it ("unrouted 3").
_LEFT_WORDS = r"(?:left|unrouted|open|not joined|not routed|remain\w*)"
_NUMBER_FIRST = re.compile(rf"\b\d+\s+(?:more\s+)?(?:connections?\s+)?{_LEFT_WORDS}\b", re.IGNORECASE)
_WORD_FIRST = re.compile(rf"\b{_LEFT_WORDS}\s*:?\s*\d+", re.IGNORECASE)
# The two wordings L1-R1 keeps on purpose, each only in its exact form: the revision line's "unrouted N"
# (with N the answer's left), and the own-count line of perfboard's in-house router (B687; Loom is its
# internal name): "its plan did not draw N (KiCad's count above is what is left)".
_REVISION_LINE = re.compile(r"^revision \d+: [^\n]*?(\bunrouted (\d+)\b)")
_LOOM_PHRASE = re.compile(
    r"its plan did not draw \d+ \((?:\d+ tried, \d+ not tried; )?KiCad's count above is what is left\)"
)
LEFT_FORMS = (
    "N left, left N, N unrouted, unrouted N, N open, open N, N not joined, not joined N, N not routed, "
    "not routed N, N remaining, remain N"
)
Joint = tuple[str, str, str]


def by_parts(net: str, a: str, b: str) -> Joint:
    """A connection of the unrouted view by its net and the parts of its two ends (a pad "U3.4" is U3's; an
    end that is not a pad is "copper"), as KiCad's findings name them (B662: the part, not the pad). The part
    is what comes before the first dot: a pad's own name may hold one (a resistor array's "RM1.3.1" is RM1's
    pad "3.1"), a refdes does not."""
    first, second = sorted("copper" if _COPPER_END.match(end) else end.split(".", 1)[0] for end in (a, b))
    return (net, first, second)


def _without_allowed(line: str, left: int) -> str:
    """`line` with the two allowed wordings taken out, each in its exact form (the revision line's "unrouted
    N" only when N is `left`)."""
    revision = _REVISION_LINE.match(line)
    if revision and int(revision.group(2)) == left:
        line = line[: revision.start(1)] + line[revision.end(1) :]
    return _LOOM_PHRASE.sub("", line)


def other_left_numbers(answer: str, left: int) -> list[str]:
    """The lines of a route answer, other than its "left:" line, that show a number that reads as left (the
    forms in LEFT_FORMS), the two allowed wordings left out."""
    found = []
    for line in answer.splitlines():
        if _LEFT_LINE.match(line):
            continue
        rest = _without_allowed(line, left)
        if _NUMBER_FIRST.search(rest) or _WORD_FIRST.search(rest):
            found.append(line)
    return found


def _read_answer(run: dict[str, Any]) -> tuple[int, list[Joint], list[Joint]] | None:
    """A run's route answer: its `left`, the connections it names and the list it was built from (the unrouted
    view's); None when the answer has no left line."""
    found = _LEFT_LINE.search(str(run["answer"]))
    if found is None:
        return None
    named = [(str(n), str(a), str(b)) for n, a, b in _NAMED.findall(str(run["answer"]))]
    return int(found.group(1)), named, [(str(n), str(a), str(b)) for n, a, b in run["open_list"]]


def _own_problems(text: str, left: int, named: list[Joint]) -> list[str]:
    """What is wrong with the answer by itself: how many it names, and another number that reads as left."""
    problems = []
    if len(named) != min(left, answers.MAX_OPEN_NAMED) and _MORE_NOT_NAMED not in text:
        problems.append(f"it names {len(named)} of {left} and does not say it left some out")
    if others := other_left_numbers(text, left):
        problems.append(f"another number reads as left: {_short(others[0], 60)}")
    return problems


def answer_problems(run: dict[str, Any]) -> list[str]:
    """What is wrong with a run's route answer by exit check 2c, against the engine's own full DRC; empty when
    it is right. The run holds the answer (`answer`, made as the MCP tool makes it), the list it was built
    from (`open_list`, the unrouted view's [net, a, b] each) and the DRC (`drc_unconnected`: the count;
    `drc_joints`: the findings as [net, part, part])."""
    read = _read_answer(run)
    if read is None:
        return ["the answer has no left line"]
    left, named, listed = read
    problems = []
    if left != run["drc_unconnected"]:
        problems.append(f"the answer's left {left} is not KiCad's DRC count {run['drc_unconnected']}")
    if len(listed) != left:
        problems.append(f"the list the answer is built from holds {len(listed)}, its left is {left}")
    if stray := Counter(named) - Counter(listed):
        problems.append(f"{sum(stray.values())} named connections are not in KiCad's list")
    joints = Counter((str(n), str(a), str(b)) for n, a, b in run["drc_joints"])
    expected = Counter(by_parts(*connection) for connection in listed)
    if joints != expected:
        problems.append(
            f"KiCad's findings differ from the list by net and ends' parts: "
            f"{sum((joints - expected).values())} only in the DRC, "
            f"{sum((expected - joints).values())} only in the list"
        )
    return problems + _own_problems(str(run["answer"]), left, named)


def cli_answer_problems(run: dict[str, Any]) -> list[str]:
    """The same by kicad-cli's report on the saved board (`cli_unconnected`, `cli_joints` of the run: the
    report's count and its connections as [net, end, end] with the pads' numbers)."""
    read = _read_answer(run)
    if read is None:
        return ["the answer has no left line"]
    left, named, listed = read
    report = CliReport(
        int(run["cli_unconnected"]),
        [(str(n), str(a), str(b)) for n, a, b in run["cli_joints"]],
        list(run.get("cli_not_understood", [])),
    )
    return cli_problems(report, left, named, listed) + _own_problems(str(run["answer"]), left, named)


def _answer_verdict(runs: list[dict[str, Any]], judge: Callable[[dict[str, Any]], list[str]]) -> Verdict:
    for run in runs:
        if problems := judge(run):
            more = f" (+{len(problems) - 1})" if problems[1:] else ""
            return Verdict(MISS, f"run {run['repeat']}: {problems[0]}{more}")
    return Verdict(PASS)


def line_c_engine(runs: list[dict[str, Any]]) -> Verdict:
    """2c against the engine's own full DRC of the routed board (a second column: not the saved board)."""
    done = _finished(runs)
    if not done:
        return _why_nothing_finished(runs)
    if any("answer" not in run for run in done):
        return Verdict(NOT_YET, f"no route answer {OLD_RUN}")
    return _answer_verdict(done, answer_problems)


def line_c(runs: list[dict[str, Any]]) -> Verdict:
    """2c on the saved board, by kicad-cli's own JSON report: the pads' numbers can be told apart (B662). Not
    judged yet while the bar was not given a kicad-cli (`--kicad-cli`), or when kicad-cli gave no report."""
    done = _finished(runs)
    if not done:
        return _why_nothing_finished(runs)
    if any("answer" not in run for run in done):
        return Verdict(NOT_YET, f"no route answer {OLD_RUN}")
    failed = [run["cli_failed"] for run in done if "cli_failed" in run]
    if failed:
        return Verdict(NOT_YET, f"kicad-cli gave no report: {_short(failed[0], 70)}")
    if any("cli_unconnected" not in run for run in done):
        return Verdict(NOT_YET, "kicad-cli was not run")
    return _answer_verdict(done, cli_answer_problems)


# --- d and e: findings by items ---


def _new(base: list[Record] | None, now: list[Record] | None) -> list[Record] | None:
    return None if base is None or now is None else new_findings(base, now)


def line_d(runs: list[dict[str, Any]], placement: str, shipped: dict[str, Any] | None) -> Verdict:
    """New copper findings of check 4's types after the route that name a track, a via or a pour: against the
    board as given (the engineer's row), or against the board as placed (ours: the placement's are 2e's)."""
    done = _finished(runs)
    if not done:
        return _why_nothing_finished(runs)
    worst: list[Record] = []
    if placement == "engineer's" and shipped is None:
        return Verdict(NOT_YET, UNOPENED)
    for run in done:
        base = (
            (shipped or {}).get("copper_findings")
            if placement == "engineer's"
            else run.get("placed_copper_findings")
        )
        fresh = _new(base, run.get("copper_findings"))
        if fresh is None:
            return Verdict(NOT_YET, f"no findings by items {OLD_RUN}")
        drawn = [record for record in fresh if names_a_uuid_item(record)]
        if len(drawn) > len(worst):
            worst = drawn
    return Verdict(MISS, f"{len(worst)} new: {said(worst)}") if worst else Verdict(PASS)


@dataclass(frozen=True)
class PlacedReading:
    """What line 2e reads of one run's findings after the placement: the findings that count, how many were
    set apart (old tracks the route clears, pours the refill redraws), by which reading, and on how many
    findings the two readings differ."""

    counted: list[Record]
    tracks: int
    pours: int
    by_kinds: bool
    disagreements: int

    def key(self) -> tuple[int, int]:
        """What makes a run the worst of its row: more counted, then more set apart."""
        return len(self.counted), self.tracks + self.pours


def read_placed(run: dict[str, Any], fresh: list[Record]) -> PlacedReading | None:
    """One run's new findings after the placement, read by the engine's item kinds when the run has them
    (`item_kinds_known`, and every finding carries them), else by the board file's IDs (`old_tracks_known`: a
    run saved before the kinds); None when it has neither. A finding the file says has a locked track counts,
    even when the kinds set it apart (the file is the one outside check on the engine under test). Only the
    types a placement can break are read (PLACEMENT_TYPES)."""
    bad = [record for record in fresh if record["type"] in PLACEMENT_TYPES]
    # Every finding must carry its kinds: a run where only some do is read by the file, never by a guess.
    by_kinds = bool(run.get("item_kinds_known")) and all("drc_items" in record for record in bad)
    if not by_kinds and not run.get("old_tracks_known"):
        return None
    reader = apart_by_kinds if by_kinds else apart_by_file
    counted: list[Record] = []
    tracks = pours = 0
    for record in bad:
        apart = reader(record)
        if by_kinds and apart == APART_TRACKS and record.get("old_track") == LOCKED:
            apart = (
                COUNTED  # the file knows a locked track the kinds call unlocked: the engine is not trusted
            )
        tracks += apart == APART_TRACKS
        pours += apart == APART_POUR
        if apart not in (APART_TRACKS, APART_POUR):
            counted.append(record)
    both = by_kinds and bool(run.get("old_tracks_known"))
    return PlacedReading(
        counted, tracks, pours, by_kinds, sum(readings_disagree(r) for r in bad) if both else 0
    )


def _apart_note(reading: PlacedReading, disagreements: int) -> str:
    """The cell's words for what was set apart. By the engine's kinds both counts are always said (a pass
    shows the rule ran); by the file's IDs (an older run) only old tracks, and only when there are some."""
    if reading.by_kinds:
        note = (
            f"set apart: {reading.tracks} with old tracks the route clears, "
            f"{reading.pours} with pours the refill redraws"
        )
    else:
        note = f"set apart: {reading.tracks} with old tracks the route clears" if reading.tracks else ""
    if disagreements:
        said_so = f"the board file and the engine's item kinds disagree on {disagreements} finding(s)"
        note += f"; {said_so}" if note else said_so
    return note


def line_e(
    runs: list[dict[str, Any]],
    placement: str,
    shipped: dict[str, Any] | None,
    engineer_hash: str | None = None,
) -> Verdict:
    """New shorting_items, clearance and hole_clearance findings after the placement, against the board as
    given, except two kinds that are set apart and counted: a finding that names an old unlocked track, arc
    track or via (the route clears it) and a finding that names a pour whose fill waits for a refill (the
    refill redraws it). One locked track or via among a finding's items makes it count. The kinds and locks
    are the engine's own (`drc_items`); a run saved before them is read by the board file's IDs (old tracks
    only), and where a run has both, a difference between them is said in the cell. A run with neither is not
    judged. A refused placement passes only if it left the board as the engineer's row has it (the same
    placement hash: nothing moved)."""
    if placement != "ours":
        return Verdict(NA, "the engineer's placement is not moved")
    if runs and all(run_kind(run) == "refused" for run in runs):
        return _refused_verdict(runs, engineer_hash)
    done = _finished(runs)
    if not done:
        return _why_nothing_finished(runs)
    if shipped is None:
        return Verdict(NOT_YET, UNOPENED)
    readings: list[PlacedReading] = []
    for run in done:
        fresh = _new(shipped.get("copper_findings"), run.get("placed_copper_findings"))
        if fresh is None:
            return Verdict(NOT_YET, f"no findings after the placement {OLD_RUN}")
        reading = read_placed(run, fresh)
        if reading is None:
            return Verdict(NOT_YET, NO_OLD_TRACKS)
        readings.append(reading)
    worst = max(readings, key=PlacedReading.key)
    note = _apart_note(worst, max(reading.disagreements for reading in readings))
    if worst.counted:
        return Verdict(
            MISS, f"{len(worst.counted)} new: {said(worst.counted)}" + (f"; {note}" if note else "")
        )
    return Verdict(PASS, note)


def _refused_verdict(runs: list[dict[str, Any]], engineer_hash: str | None) -> Verdict:
    """2e for a placement the engine refused: nothing was committed, which is checked, not believed."""
    hashes = [run.get("placement_sha256") for run in runs]
    if None in hashes:
        return Verdict(NOT_YET, f"no placement hash of the refused run {OLD_RUN}")
    if engineer_hash is None:
        return Verdict(NOT_YET, "the engineer's row has no placement hash to compare with")
    if any(found != engineer_hash for found in hashes):
        return Verdict(MISS, "a refused placement changed the board (its hash is not the engineer's)")
    return Verdict(PASS, "refused: the board is as the engineer's")


# --- f: nothing worse than the first run ---


def load_baseline(path: Path | None = None) -> dict[str, int | None] | None:
    """The first run's connections left, by row ("board/placement"; None: the first run gave no count there).
    None when the file is missing or can not be read: line f then reads "not judged yet"."""
    try:
        rows = json.loads((path or BASELINE_PATH).read_text())["rows"]
        return {str(key): (None if row["left"] is None else int(row["left"])) for key, row in rows.items()}
    except (OSError, ValueError, KeyError, TypeError):
        return None


def _passed_over_note(runs: list[dict[str, Any]]) -> str:
    """For a 2f miss: when the placement search took a later seed because its winner had copper findings
    (B827), say so, for the gate to read. Nothing for a run with no such record (an older folder)."""
    for run in runs:
        check = run.get("placement_facts", {}).get("copper_check", {})
        if check.get("outcome") == "OUTCOME_CLEAN_LATER":
            found = check.get("winner_findings", 0)
            return f"; the placement search passed over a seed for {found} copper finding(s)"
    return ""


def line_f(runs: list[dict[str, Any]], row_key: str, baseline: dict[str, int | None] | None) -> Verdict:
    if baseline is None:
        return Verdict(NOT_YET, "no file of our first measured run to compare with")
    if row_key not in baseline:
        return Verdict(NOT_YET, "our first measured run has no row for this board")
    if runs and all(run_kind(run) == "refused" for run in runs):
        why = _short(publicname.public_words(str(refusal(runs[0]).get("message", ""))), 70)
        return Verdict(PASS, f"refused now: {why}")
    done = _finished(runs)
    if not done:
        return _why_nothing_finished(runs)
    now = max(int(run["unrouted"]) for run in done)
    first = baseline[row_key]
    if first is None:
        return Verdict(PASS, f"{now} left; our first measured run of these boards gave no count here")
    if now > first:
        return Verdict(
            MISS,
            f"{now} left; our first measured run of these boards left {first} (+{now - first})"
            f"{_passed_over_note(done)}",
        )
    return Verdict(PASS, f"{now} left; our first measured run of these boards left {first}")


# --- exit check 3: the physics ---

PHYSICS_TITLE = "Physics checks"
# How a physics report's kind reads in a cell: check_physics' own titles, by the kind's name.
PHYSICS_WORDS = {
    pb.AnalysisKind.Name(kind): answers._PHYSICS_TITLES[name] for name, kind in answers.PHYSICS_CHECKS.items()
}


def _physics_count(report: dict[str, Any]) -> str:
    """One report's count in a cell: what Analyze listed and, when the run kept it, how many more it only
    counted (return path lists the likely fast ones and counts the rest)."""
    words = PHYSICS_WORDS.get(report["kind"], report["kind"])
    counted = report.get("counted")
    if counted is None or counted == report["findings"]:
        return f"{words} {report['findings']}"
    return f"{words} {report['findings']} (likely fast; {counted - report['findings']} more counted)"


def _physics_problem(reports: list[dict[str, Any]]) -> str | None:
    """What is wrong with one Analyze answer's reports: a kind with no report, or a report that lists findings
    and names no source or heuristic; None when it is right."""
    kinds = [report["kind"] for report in reports]
    missing = [words for kind, words in PHYSICS_WORDS.items() if kind not in kinds]
    if missing:
        return f"no report for {', '.join(missing)}"
    bare = [
        PHYSICS_WORDS.get(report["kind"], report["kind"])
        for report in reports
        if report["findings"] and not (report["sources"] or report["heuristics"])
    ]
    return f"findings with no source or heuristic: {', '.join(bare)}" if bare else None


def line_physics(runs: list[dict[str, Any]], placement: str) -> Verdict:
    """Exit check 3 on one row: the physics checks on each run's board (after the route, or as given when
    the placement was refused) answer with no error, the same bytes in both runs (two engine processes), and
    every report that lists findings names a source or a heuristic in its report-wide lists (the bar does not
    read the words a finding carries itself, such as a hot loop's `why`; on today's engine every report
    carries the same fixed lists, so this part can not fail here). A failed run has no answer: MISS.
    `placement` is not needed: the runs say what was analysed."""
    del placement
    if len(runs) < RUNS_PER_ROW:
        return Verdict(NOT_YET, f"{len(runs)} of {RUNS_PER_ROW} runs recorded")
    failed = [run for run in runs if run_kind(run) == "failed"]
    if failed:
        return Verdict(MISS, f"no answer: the run failed ({code_words(failed[0]['failed'].get('code', ''))})")
    if any(run_kind(run) == "hung" for run in runs):
        return _why_nothing_finished(runs)
    if any("physics" not in run for run in runs):
        return Verdict(NOT_YET, f"no physics {OLD_RUN}")
    facts: list[dict[str, Any]] = [run["physics"] for run in runs]
    errors = [str(fact["error"]) for fact in facts if "error" in fact]
    if errors:
        return Verdict(
            MISS,
            f"the physics check failed in {len(errors)} of {len(runs)} runs: "
            f"{_short(code_words(errors[0]), 80)}",
        )
    if len({(fact["result_sha256"], fact["answer_sha256"]) for fact in facts}) > 1:
        return Verdict(MISS, "the two engine processes gave different bytes")
    reports = facts[0]["reports"]
    if problem := _physics_problem(reports):
        return Verdict(MISS, problem)
    counts = ", ".join(_physics_count(report) for report in reports)
    where = (
        "; the board as given (placement refused)" if all(run_kind(run) == "refused" for run in runs) else ""
    )
    return Verdict(PASS, f"same bytes twice; listed: {counts}{where}")


def with_shipped_physics(verdict: Verdict, shipped: dict[str, Any] | None) -> Verdict:
    """The physics cell of the engineer's row with the board as its engineer left it (the as-shipped run's own
    physics check, made once, B834): what it listed, or why it is not there. An error or a bad report on the
    board as shipped is a MISS. A cell that already misses or is not judged stays as it is."""
    if verdict.status != PASS:
        return verdict
    if shipped is None:
        return Verdict(PASS, f"{verdict.note}; as shipped: not analysed ({UNOPENED})")
    if "physics" not in shipped:
        return Verdict(PASS, f"{verdict.note}; as shipped: not analysed, {OLD_RUN}")
    fact = shipped["physics"]
    if "error" in fact:
        return Verdict(
            MISS,
            f"the physics check failed on the board as shipped: {_short(code_words(str(fact['error'])), 80)}",
        )
    if problem := _physics_problem(fact["reports"]):
        return Verdict(MISS, f"on the board as shipped: {problem}")
    counts = ", ".join(_physics_count(report) for report in fact["reports"])
    return Verdict(PASS, f"{verdict.note}; as shipped: {counts}")


# --- how a placement was refused ---

# The engine's own words for a refusal (the run keeps them in `placement_refused`): for copper, "not legal:
# copper. all 2 legal tries put copper too close ...; the best by cost has 25 new findings: ..."; by the
# search's rules, "no seed of 8 placed every part legally; the best leaves 6 breaking a rule (...); before
# this job, 70 of the 80 parts it moves already broke one".
COPPER_REFUSAL = "not legal: copper"
_COPPER_TRIES = re.compile(r"all (\d+) legal tries")
_COPPER_BEST = re.compile(r"the best by cost has (\d+) new findings?")
_RULES_BEST = re.compile(r"the best leaves (\d+) breaking a rule")
_RULES_BEFORE = re.compile(r"before this job, (\d+) of the (\d+) parts it moves already broke one")
_RULES_NONE = re.compile(r"no seed of (\d+) placed every part legally")


def _refusal_text(run: dict[str, Any]) -> str:
    return str(refusal(run).get("message", ""))


def _refusal_kind(run: dict[str, Any]) -> str:
    """ "copper", "rules" or "other": which of the engine's two refusals a refused run holds."""
    text = _refusal_text(run)
    if text.startswith(COPPER_REFUSAL):
        return "copper"
    return "rules" if _RULES_NONE.search(text) else "other"


def _placement_outcome(runs: list[dict[str, Any]], placement: str) -> Verdict | str:
    """Whether the row's placement was refused: "refused" or "placed"; else a Verdict that ends the column:
    n/a for the engineer's placement (it is not moved), not judged for runs that disagree or did not end."""
    if placement != "ours":
        return Verdict(NA, "the engineer's placement is not moved")
    kinds = {run_kind(run) for run in runs}
    if not runs:
        return Verdict(NOT_YET, "no run recorded")
    if kinds == {"refused"}:
        return "refused"
    if kinds == {"ok"}:
        return "placed"
    if kinds <= {"ok", "refused"}:
        return Verdict(NOT_YET, "one run refused the placement and one did not")
    return Verdict(NOT_YET, f"a run did not end ({', '.join(sorted(kinds - {'ok', 'refused'}))})")


def _copper_check_outcome(runs: list[dict[str, Any]]) -> str:
    """For a placed row: what the copper check did, from the placement answer the run saves."""
    for run in runs:
        check = run.get("placement_facts", {}).get("copper_check", {})
        if check.get("outcome") == "OUTCOME_CLEAN_FIRST":
            return "the first legal try had no copper finding"
        if check.get("outcome") == "OUTCOME_CLEAN_LATER":
            found = check.get("winner_findings", 0)
            return f"a later legal try had none, after passing over one with {found} copper finding(s)"
    return ""


def refused_for_copper(runs: list[dict[str, Any]], placement: str) -> Verdict:
    """Column "Refused for copper": yes when the placement was refused because every legal try put copper too
    close (the engine's "not legal: copper"), with how many tries and how many findings the best one had; no,
    with what the copper check did, for a placement that was made."""
    outcome = _placement_outcome(runs, placement)
    if isinstance(outcome, Verdict):
        return outcome
    if outcome == "placed":
        found = _copper_check_outcome(runs)
        return Verdict(NO, found)
    kind = _refusal_kind(runs[0])
    if kind == "other":
        return Verdict(NOT_YET, f"the refusal's words are not read: {_short(_refusal_text(runs[0]), 60)}")
    if kind != "copper":
        return Verdict(NO, "refused for another reason")
    text = publicname.public_words(_refusal_text(runs[0]))
    tries, best = _COPPER_TRIES.search(text), _COPPER_BEST.search(text)
    if tries is None or best is None:
        return Verdict(YES, _short(text, 90))
    return Verdict(
        YES,
        f"all {tries.group(1)} legal tries put copper too close; the best has {best.group(1)} new findings",
    )


def refused_packed_tighter(runs: list[dict[str, Any]], placement: str) -> Verdict:
    """Column "Refused: packed tighter": yes when no try placed every part legally and parts the job moves
    already broke a rule on the board as given (so more seeds or time are not likely to help), with the
    counts the engine gives; no for a placement that was made or refused for copper. A refusal whose words
    the bar can not read is not judged."""
    outcome = _placement_outcome(runs, placement)
    if isinstance(outcome, Verdict):
        return outcome
    if outcome == "placed":
        return Verdict(NO)
    kind = _refusal_kind(runs[0])
    if kind == "copper":
        return Verdict(NO, "refused for copper")
    text = _refusal_text(runs[0])
    before, best = _RULES_BEFORE.search(text), _RULES_BEST.search(text)
    if kind == "other" or before is None or best is None:
        return Verdict(NOT_YET, f"the refusal's words are not read: {_short(text, 60)}")
    if int(before.group(1)) == 0:
        return Verdict(
            NO,
            "refused by a rule, though the board as given kept the rules; "
            f"the best try leaves {best.group(1)} breaking one",
        )
    return Verdict(
        YES,
        f"{before.group(1)} of the {before.group(2)} parts it moves already broke a rule as given; "
        f"the best try leaves {best.group(1)} breaking one",
    )


# Exit check 15b read from a run (B859): the rules that name another part (the engine's PartRuleBreak.Rule
# names), and the words of an answer that offer more seeds or more time (the adapter's next steps, and its
# search-time line when the limit stopped the search).
_RULES_WITH_OTHERS = ("RULE_OVERLAP", "RULE_GAP")
_MORE_SEEDS_OR_TIME = re.compile(r"more seeds|more moves|with seeds \d+|larger time_limit_s")
# A part's line in a refusal by the rules: "- C14: overlaps J2 (before this job too); off the board (new)".
_PART_LINE = re.compile(r"^- (\S+): (.*)$", re.MULTILINE)
# The end of each rule's words on a part's line: whether the part broke that rule before the job.
_SAID_BEFORE = re.compile(r" \((before this job too|new)\)$")


def _names(text: str, reference: str) -> bool:
    """Whether `text` names `reference` as a whole reference ("R1" is not in "overlaps R15")."""
    return re.search(rf"(?<![A-Za-z0-9_]){re.escape(reference)}(?![A-Za-z0-9_])", text) is not None


def _part_line_problems(line_rules: str, breaks: list[dict[str, Any]]) -> list[str]:
    """What one part's line of the answer gets wrong. The line gives the part's rules in the engine's order,
    one after the other ("; "): each must name its rule's first other part, and end with "(before this job
    too)" when the part broke that rule before the job, "(new)" when not."""
    part = breaks[0]["part"]
    said = line_rules.split("; ")
    if len(said) != len(breaks):
        return [f"{part}'s line gives {len(said)} rules, the engine {len(breaks)}"]
    problems = []
    for words, rule_break in zip(said, breaks, strict=True):
        if rule_break["rule"] in _RULES_WITH_OTHERS and not _names(words, rule_break["others"][0]):
            problems.append(f"{part} without its other part {rule_break['others'][0]}")
        marker = _SAID_BEFORE.search(words)
        expected = "before this job too" if rule_break["as_given"] else "new"
        if marker is None or marker.group(1) != expected:
            problems.append(f"{part}: '{words}' should end '({expected})'")
    return problems


def refusal_names_parts(runs: list[dict[str, Any]], placement: str) -> Verdict:
    """Exit check 15b on a launch board, from the refusal the run saved (`placement_refused`'s `rule_breaks`,
    the engine's, and `answer`, place_parts' words): a refusal by the search's own rules names each part's
    rule and the other part, says whether the part broke the same rule before the job, and gives no "more
    seeds or time" hint. Every rule the engine reports with another part must name one; every part with a line
    of its own in the answer must show each rule's other part and "before this job too" or "new". n/a for a
    placement that was made or refused for copper; not judged for a run saved before the bar kept the
    parts."""
    outcome = _placement_outcome(runs, placement)
    if isinstance(outcome, Verdict):
        return outcome
    if outcome == "placed" or _refusal_kind(runs[0]) != "rules":
        return Verdict(NA, "not refused by the placement rules")
    saved = runs[0].get("placement_refused") or {}
    if "rule_breaks" not in saved:
        return Verdict(
            NOT_YET, "the run's file has the refusal without its parts (an older version of this test)"
        )
    breaks: list[dict[str, Any]] = saved["rule_breaks"]
    answer = str(saved.get("answer", ""))
    by_part: dict[str, list[dict[str, Any]]] = {}
    for rule_break in breaks:
        if not rule_break["fixed"]:
            by_part.setdefault(rule_break["part"], []).append(rule_break)
    problems = []
    if not by_part:
        problems.append("the engine named no part")
    alone = [b["part"] for b in breaks if b["rule"] in _RULES_WITH_OTHERS and not b["others"]]
    if alone:
        problems.append(f"{len(alone)} overlap or gap with no other part: {answers.first_names(alone)}")
    lines = {part: rules for part, rules in _PART_LINE.findall(answer) if part in by_part}
    if by_part and not lines:
        problems.append("the answer names no part on a line of its own")
    for part, line_rules in lines.items():
        if part not in alone:
            problems += _part_line_problems(line_rules, by_part[part])
    if hint := _MORE_SEEDS_OR_TIME.search(answer):
        problems.append(f"the answer offers more seeds or time ('{hint.group(0)}')")
    if problems:
        return Verdict(MISS, "; ".join(problems))
    before = sum(b["as_given"] for b in breaks if not b["fixed"])
    rules = sum(len(found) for found in by_part.values())
    parts = f"{len(by_part)} part{'' if len(by_part) == 1 else 's'}"
    return Verdict(
        PASS,
        f"{parts} named, {len(lines)} on a line of their own, each with its rule and the other "
        f"part; of their {rules} rules {before} broken before the job too, {rules - before} new; no hint of "
        "more seeds or time",
    )


def refusal_part_lines(runs: list[dict[str, Any]], count: int = 3) -> list[str]:
    """The first `count` part lines of the refusal's answer a run saved, as the answer has them."""
    answer = str((runs[0].get("placement_refused") or {}).get("answer", "")) if runs else ""
    return [f"- {part}: {rules}" for part, rules in _PART_LINE.findall(answer)][:count]


@dataclass(frozen=True)
class RefusalColumn:
    """A column of the lines table that says how a placement was refused: its title and its reader (the runs
    of the row, its placement: a Verdict)."""

    title: str
    reader: Callable[[list[dict[str, Any]], str], Verdict]


REFUSAL_COLUMNS = (
    RefusalColumn("Refused for copper", refused_for_copper),
    RefusalColumn("Refused: packed tighter", refused_packed_tighter),
)


# --- one row ---


def row_lines(
    placement: str,
    row_key: str,
    shipped: dict[str, Any] | None,
    runs: list[dict[str, Any]],
    baseline: dict[str, int | None] | None,
    columns: tuple[RefusalColumn, ...] = REFUSAL_COLUMNS,
    engineer_hash: str | None = None,
) -> dict[str, Any]:
    """The verdicts of one row (the runs of one placement of one board): lines a to f by key, the refusal
    columns by title, and the physics (exit check 3); each as `Verdict.as_json`. `shipped`: the as-shipped
    run, None if it did not open (d and e then say so, and the engineer's physics cell says it was not
    analysed as shipped). `engineer_hash`: the placement hash of the board's engineer's row (2e)."""
    lines = {
        "a": line_a(runs, placement),
        "b": line_b(runs),
        "c": line_c(runs),
        "c_engine": line_c_engine(runs),
        "d": line_d(runs, placement, shipped),
        "e": line_e(runs, placement, shipped, engineer_hash),
        "f": line_f(runs, row_key, baseline),
    }
    physics = line_physics(runs, placement)
    if placement == "engineer's":
        physics = with_shipped_physics(physics, shipped)
    return {
        "lines": {letter: verdict.as_json() for letter, verdict in lines.items()},
        "refusals": {column.title: column.reader(runs, placement).as_json() for column in columns},
        "physics": physics.as_json(),
    }


def verdict_cell(verdict: dict[str, str]) -> str:
    return Verdict(verdict["status"], verdict["note"]).cell()


# --- the lines table ---

LINES_HEAD = (
    "| Board | Placement | "
    + " | ".join(LINE_NAMES.values())
    + " | "
    + " | ".join(column.title for column in REFUSAL_COLUMNS)
    + f" | {PHYSICS_TITLE} |"
)


def lines_table(summaries: list[dict[str, Any]], placements: tuple[str, ...]) -> list[str]:
    """Exit check 2's lines by row (then the refusal columns, and exit check 3): a row per board and
    placement."""
    width = 2 + len(LINE_NAMES) + len(REFUSAL_COLUMNS) + 1
    lines = [LINES_HEAD, "|---" * width + "|"]
    for summary in summaries:
        for placement in placements:
            entry = summary.get("placements", {}).get(placement)
            if entry is None:
                lines.append(f"| {summary['board']} | {placement} |" + " — |" * (width - 2))
                continue
            cells = [verdict_cell(entry["lines"][letter]) for letter in LINE_NAMES]
            cells += [verdict_cell(entry["refusals"][column.title]) for column in REFUSAL_COLUMNS]
            cells.append(verdict_cell(entry["physics"]))
            lines.append(f"| {summary['board']} | {placement} | " + " | ".join(cells) + " |")
    return lines


# --- g: the limits page ---

# The tables of a run's table.md the limits page must hold: the measured table and the lines table.
REQUIRED_TABLES = 2


def markdown_tables(text: str) -> dict[str, list[list[str]]]:
    """Every Markdown table of `text` by its header line (whitespace squeezed): the rows' cells, the header's
    and the separator's left out."""
    tables: dict[str, list[list[str]]] = {}
    block: list[str] = []
    for line in [*text.splitlines(), ""]:
        if line.lstrip().startswith("|"):
            block.append(line.strip())
            continue
        if len(block) >= 2:
            tables[" ".join(block[0].split())] = [
                [cell.strip() for cell in row.strip("|").split("|")] for row in block[2:]
            ]
        block = []
    return tables


def compare_tables(
    ours: dict[str, list[list[str]]], page: dict[str, list[list[str]]], required: int = REQUIRED_TABLES
) -> Verdict:
    """Line g: every table of `ours` is in the page, with the same rows and the same cells; `ours` must hold
    `required` tables (a table.md that lost one must not pass with the other)."""
    if len(ours) != required:
        return Verdict(MISS, f"the run's table.md holds {len(ours)} of the {required} tables")
    differing = 0
    problems: list[str] = []
    cells = 0
    for head, rows in ours.items():
        theirs = page.get(head)
        if theirs is None:
            return Verdict(MISS, f"the page has no table headed `{_short(head, 50)}`")
        if len(theirs) != len(rows):
            return Verdict(MISS, f"a table has {len(theirs)} rows in the page and {len(rows)} in the bar's")
        for number, (mine, other) in enumerate(zip(rows, theirs, strict=True), 1):
            if len(mine) != len(other):
                differing += max(len(mine), len(other))
                problems.append(f"row {number}")
                continue
            for index, (a, b) in enumerate(zip(mine, other, strict=True)):
                cells += 1
                if a != b:
                    differing += 1
                    problems.append(f"row {number} column {index + 1}")
    if differing:
        return Verdict(MISS, f"{differing} cells differ: " + ", ".join(problems[:5]))
    return Verdict(PASS, f"{len(ours)} tables, {cells} cells equal")


def tables_of_run(text: str) -> dict[str, list[list[str]]]:
    """The tables of a run's table.md that the limits page must hold (those that start with "| Board |")."""
    return {head: rows for head, rows in markdown_tables(text).items() if head.startswith("| Board |")}


def check_page(table_text: str, page: Path, required: int = REQUIRED_TABLES) -> Verdict:
    """Line g (exit check 2g): the tables of this run's table.md (`table_text`) are in the limits page at
    `page`, cell for cell. "not judged yet: no page yet" when the page is not there (L1-T9 writes it)."""
    if not page.is_file():
        return Verdict(NOT_YET, f"no page yet ({page.name} is L1-T9's)")
    return compare_tables(tables_of_run(table_text), markdown_tables(page.read_text()), required)
