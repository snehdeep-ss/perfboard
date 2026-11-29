"""The bar's public table (L1-T8c, BACKLOG B828, B836): what goes on the public limits page.

The bar writes two files. `table.md` is the public one: the two tables and a key in plain words.
`table-internal.md` is the lead's: the same rows, the counts for the gate and the details by board. Line 2g
compares the limits page with `table.md`.

A public text holds no internal name: no task number ("L1-P1"), no backlog number, no exit check number, no
name of the router but the public one, no source file or function. `internal_names` finds them; the bar
fails a run whose public text has one, and a test scans the made-up tables.

What the scan does not flag, on purpose: a part's reference ("U12", "R5", "C10", "D3", "L1", "T1", "M1",
"Q12", "B12") and a net or KiCad type name ("starved_thermal", "hole_clearance"), because a cell may carry
them. So the task, milestone and question patterns are the ones a part name can not match: a task number
has its hyphen and a letter ("L1-P1"), a milestone has a letter after its digits ("M5b", "M8b2") or follows
the word "milestone", "task" or "stage", a question number is followed by its answer letter ("Q75 a"), a
backlog number has 3 or 4 digits, and a run label has its letters in lower case ("t8b2"). "Loom" is the
router's name with a capital (or "loom" and a version or "router"): all caps "LOOM" is left alone, since a
board's own net or part may bear it.
"""

from __future__ import annotations

import re

# What an internal name looks like, by what it is. Each pattern is one kind of name a lead's table may hold.
INTERNAL_PATTERNS = {
    "a task number": re.compile(r"\b(?:L\d|M\d+[a-z]?\d*|D\d+[a-z]?|SK|F\d|V\d|P\d)-[A-Z]\d+[a-z0-9]*\b"),
    "a milestone or task word": re.compile(
        r"\b[MLD]\d+[a-z]\d*\b|\b(?:milestone|task|stage|note|step)\s+[MLDT]\d+[a-z]?\d*\b"
        r"|\bthe T\d+[a-z]?\d* note\b"
    ),
    "a run label": re.compile(r"\b[lt]\d+[a-z]?\d*[a-z]\d*\b|\bl1t\d+\w*\b"),
    "a backlog number": re.compile(r"\bB\d{3,4}\b"),
    "an exit check number": re.compile(r"\b[Ee]xit[ -]check\b|\b[23][a-g]\b|\bgate L[A-Z]\b"),
    "a question or decision number": re.compile(
        r"\bQ\d{2,3} [a-d]\b|\b(?:question|decision) Q\d+|\bADR-?\d+\b"
    ),
    "the router's internal name": re.compile(r"\bLoom\b|\bloom (?:\d|router)"),
    "a file name": re.compile(r"[\w./-]+\.(?:py|cpp|hpp|h|sh|md|proto|jsonl?|cmake|txt|toml)\b"),
    "a folder path": re.compile(r"\b(?:scripts|build|docs|src|adapters|tests)/[\w./-]+"),
    "a home path": re.compile(r"/home/|/Users/|[A-Z]:\\Users"),
    "an engine code": re.compile(r"\b[A-Z]+(?:_[A-Z0-9]+)+\b"),
    "a function or class name": re.compile(r"\b\w+::\w+|\b\w+\(\)"),
    "a code name": re.compile(r"\b[A-Z][a-z]+(?:[A-Z][a-z0-9]+)+\b"),
}
# CamelCase words that are not code names.
_NOT_CODE = frozenset({"KiCad"})


def internal_names(text: str) -> list[str]:
    """The internal names in `text`, as "kind: the match"; empty when there are none."""
    return [
        f"{kind}: {match.group()}"
        for kind, pattern in INTERNAL_PATTERNS.items()
        for match in pattern.finditer(text)
        if match.group() not in _NOT_CODE
    ]


INTRO = (
    "Each board is tested in three ways: as its engineer shipped it, with the engineer's placement (its old "
    "tracks cleared, then routed by perfboard's in-house router), and with perfboard's own placement (then "
    "routed the same way). Every placed row is made twice, each time in a fresh engine, and the two "
    "must agree."
)

TABLE_KEY = (
    "**Placement**: the engineer's (the placement of the board's own designer, its tracks cleared) or ours "
    "(what `place_parts` does by default: seed 1, 8 seeds, 60 s, no gap between parts). **Route**: what "
    "`route_board` does by default: perfboard's in-house router, from an empty board, 600 s. **Routed**, "
    "**Vias** and **Left, by kind** are shown and never judged: KiCad's count after the pours are refilled, "
    "by the kind of net (power or ground, other nets, signals, by the net's name and what it connects to, "
    "and whether the board file has a pour or plane on it). **Copper findings** are the copper types of "
    "KiCad's DRC (errors, and dangling and co-located items at any severity) and which of them are new "
    "against the board as shipped, compared by the items they name (the type, the items and the layer). "
    '**Save** is what `save_board` would do for the KiCad version of the user\'s file: "would write" a '
    'file that KiCad version opens, or "would REFUSE" and why; the test itself writes no file. **HUNG**: '
    "the run passed its time limit (the route's 600 s; for ours also the placement "
    "search's 60 s; the run on the board as shipped 60 s; plus 60 s in each case) and its engine was stopped."
)

_LINES_START = (
    "Each line can fail. **No hang**: no run is stopped, and none ends after its time budget plus 60 s (see "
    "HUNG above). **Same result twice**: both runs give the same placement and the same list of tracks; the "
    "placement is compared by a hash of the part positions (rounded to 1 µm and 0.1 degree), and the track "
    "list by its own hash. **Left is KiCad's count, and named (kicad-cli, saved board)**: the route answer "
    "says how many connections are left, and that number equals the number of unconnected items in "
    "kicad-cli's own JSON DRC report of the saved board; the connections the answer names, and the whole "
    "list it is built from, are in that report by net and both ends, the pads' numbers included; the answer "
    "shows no other number that reads as what is left (N left, left N, N unrouted, unrouted N, N open, open "
    "N, N not joined, not joined N, N not routed, not routed N, N remaining, remain N, also with the words "
    "`more` or `connections` between), and only two wordings are allowed, each in its exact form: the "
    "revision line's `unrouted N` with N the answer's own count, and the in-house router's `its plan did not "
    "draw N (KiCad's count above is what is left)`. It is not judged when kicad-cli was not run. **Left is "
    "KiCad's count, and named (engine's own DRC)**: the same against the engine's own full DRC of the "
    "routed board, not the saved board; the DRC names a pad's part, not the pad, so two open connections of "
    "one net between the same two parts can not be told apart there. **Router drew nothing wrong**: no new "
    "copper finding of the types above that names a track, a via or a pour (the report does not say which: "
    "a finding of a pour alone, such as a starved thermal, counts), against the board as given (the "
    "engineer's row) or as placed (ours). **Placement adds nothing wrong** (ours): no new shorting, "
    "clearance or hole clearance finding after the placement, against the board as given, with two kinds "
    "of finding set apart and counted in the cell. One is a finding that names an old track or via of the "
    "board, none of them locked: the route clears the old tracks, so it is gone after a route. The other is "
    "a finding that names a copper pour whose fill was made for the old placement: the refill redraws it. "
)
_KINDS_SENTENCE = (
    "The engine reports each item's kind and lock, read from KiCad's board, and the test uses them. "
)
_FILE_SENTENCE = (
    "This run saved no item kinds, so the old tracks were told by the IDs in the board file (a track with "
    "no ID in the file is not seen), and no pour is set apart. "
)
_LINES_END = (
    "A finding with a locked track or via among its items, a finding between two parts that moved, and a "
    "finding on a pour whose fill is fresh are not set apart: they count. A refused placement passes only "
    "if the board is as the engineer's (nothing moved). **Not worse than our first measured run**: no row "
    "leaves more connections than the same row of our first measured run of these boards; a row whose "
    "placement is refused now says so. If the run on a board as shipped did not finish, the two "
    "placement lines read not judged yet and the others are judged as usual. A finding's key is its type, "
    "its items and its layer; a track the router drew has an ID the board as given has not, so what names "
    "it is new; two findings between the same two parts at different pads have one key (counted per key, "
    "so one more is seen). **not judged yet**: the run's file has no such facts. **n/a**: nothing was "
    "routed or placed, so there is nothing to judge. **Refused for copper**: the placement was refused "
    "because every legal try put copper too close by KiCad's own checks, with how many tries and how many "
    "findings the best one had; for a placement that was made, what the copper check did. **Refused: "
    "packed tighter**: no try placed every part legally, and parts the job moves already broke a rule on "
    "the board as given, so a longer search or other seeds are not likely to help; the counts are the "
    "placement answer's. **Physics checks**: power loops, return path and too thin (the whole board; no "
    "currents given) on each run's board after the route, or on the board as given when the placement is "
    "refused: pass when no run gets an error or fails, the two runs (two engine processes) give the same "
    "bytes, and every report that lists findings has a source or a heuristic in its lists. The last test "
    "can not fail today: every report of a kind carries the same fixed lists, so it shows only that the "
    "lists are attached; whether each finding has its own source is shown by the engine's own tests, not "
    "here. The cell gives what the check listed: return path lists only the likely fast findings, and the "
    "cell adds how many more it counted. The engineer's row also shows the same checks on the board as "
    "shipped, as its engineer left it; that board is analysed once, so its answer is not compared between "
    "two processes."
)


def lines_key(kinds_read: bool) -> str:
    """The lines' key: with the sentence on the engine's item kinds when the run saved them, else with the
    sentence that the old tracks were told by the board file's IDs."""
    return _LINES_START + (_KINDS_SENTENCE if kinds_read else _FILE_SENTENCE) + _LINES_END


def public_text(measured: list[str], by_row: list[str], kinds_read: bool = True) -> str:
    """The public file: a title, a few words on the test, the measured table, its key, the lines table and its
    key (the tables as lists of lines, as the bar made them). `kinds_read`: the run's placed rows carry the
    engine's item kinds."""
    return "\n".join(
        [
            "# Launch boards: what our test measured",
            "",
            INTRO,
            "",
            *measured,
            "",
            TABLE_KEY,
            "",
            *by_row,
            "",
            lines_key(kinds_read),
            "",
        ]
    )
