"""The board round trip (L1-T3): what our engine changes in a board it only opens and writes back for the
KiCad release of the file. KiCad can drop things when it LOADS an older file, and its downgrade can drop
things when it writes one, so the check opens each untouched board in the engine, exports it for its own
release with no edit (`Export` with `kicad_target`, KiCad's own downgrade) and compares the copy with the
original as text.

Usage: python -m d1demo.roundtrip [--out DIR] [BOARD ...]   (scripts/roundtrip-check.sh; default: every board
in tests/boards/corpus.txt whose file a KiCad release reads, 20260206 or older)

The comparison is line by line, whitespace at the ends of a line left out (indentation is counted apart), each
line with the node it sits in. Lines in both files are taken out first, as many times as they are in both;
what is left is added (only in the copy) or removed (only in the original). Each line's kind is the node it
sits in and its first word (`(at ...)` in a pad is `pad > at`); an added and a removed line of one kind are
counted as one changed line. If the lines in both come in another order, that is one more kind, `order`. For
each board and kind: the counts and one example, so each kind can be judged once. A board KiCad refuses for a
loss is shown with KiCad's report, then compared as written with the loss accepted (KiCad's --force: for this
check only; save_board never accepts a loss). Nothing here judges: the comparison is never loosened to make a
difference go away."""

from __future__ import annotations

import argparse
import asyncio
import json
import re
import sys
from collections import Counter
from dataclasses import asdict, dataclass, field
from pathlib import Path

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import answers
from perfboard_mcp.engine import Engine, EngineError, EngineProcess, default_engine_binary, repo_root

CORPUS = repo_root() / "tests" / "boards" / "corpus.txt"
OUT = repo_root() / "build" / "roundtrip-check"
# The newest file a KiCad release reads (answers.KICAD_RELEASES): only such boards go back to a release.
NEWEST_RELEASE_FILE = answers.KICAD_RELEASES[-1][0]
# The stress boards' files are 70 to 85 MB, and the answer holds two copies: the engine and the client both
# take bigger messages than the adapter's 64 MB.
MAX_MESSAGE_MB = 512
_HEAD = re.compile(r"\(([A-Za-z_][A-Za-z0-9_]*)")
# An example line is cut to this many characters (a polygon's points fill one line).
EXAMPLE_CHARS = 160


@dataclass
class Kind:
    """One kind of line that differs: how many were added, removed and changed, and an example of each."""

    added: int = 0
    removed: int = 0
    changed: int = 0
    example: str = ""


@dataclass
class BoardDiff:
    """One board's round trip: its file version, the release it went back to, the outcome, and the kinds."""

    board: str
    version: int | None
    target: str
    outcome: str
    lines: tuple[int, int] = (0, 0)  # the original's, the copy's
    reindented: int = 0  # lines that differ only in their indentation
    kinds: dict[str, Kind] = field(default_factory=dict)
    report: str = ""  # KiCad's report on what it would change, its reason for a refusal, and its notes
    # IDs written more than once in the copy that the original has once at most (two items, one ID)
    new_duplicate_ids: int = 0
    teardrops: tuple[int, int] = (0, 0)  # zones marked `(teardrop ...)`: the original's, the copy's


def head(line: str) -> str:
    """A line's first word (`at` for `(at 1 2)`), or the line itself if it is short (`)`)."""
    match = _HEAD.match(line)
    if match:
        return match.group(1)
    return line if len(line) <= 3 else "text"


# A line as compared: the first word of the node it sits in (by indentation, as KiCad writes its files), and
# its text without the indentation.
type Line = tuple[str, str]


_NET_TABLE = re.compile(r'^\s*\(net (\d+) ("(?:[^"\\]|\\.)*")\)\s*$', re.M)
_NET_REF = re.compile(r'\(net (\d+)(?: ("(?:[^"\\]|\\.)*"))?\)')
_ID = re.compile(r'\(uuid "([^"]+)"\)')


def nets_by_name(text: str) -> str:
    """`text` with every `(net N)` and `(net N "name")` written `(net "name")`, by the file's own net table
    (KiCad 9's form): so a net numbered again compares equal, and only an item on another net differs. A file
    with no table (KiCad 10's form names nets already) is returned as it is."""
    table = {match.group(1): match.group(2) for match in _NET_TABLE.finditer(text)}
    if not table:
        return text
    return _NET_REF.sub(lambda m: f"(net {table.get(m.group(1), m.group(2) or m.group(1))})", text)


def duplicate_ids(text: str) -> set[str]:
    """The item IDs a file writes more than once."""
    counts = Counter(_ID.findall(text))
    return {item for item, count in counts.items() if count > 1}


def teardrop_zones(text: str) -> int:
    """The zones a file marks as teardrops (`(teardrop` inside a zone's `attr`; not a pad's `(teardrops`)."""
    return sum(1 for parent, line in lines_in(text) if parent == "attr" and head(line) == "teardrop")


def lines_in(text: str) -> list[Line]:
    """Each line of a KiCad file with the node it sits in: so `(at 0 0 0)` of a part's field and of a pad
    are told apart."""
    lines: list[Line] = []
    open_nodes: list[tuple[int, str]] = []  # (indentation, first word) of the nodes still open
    for raw in text.splitlines():
        stripped = raw.strip()
        indent = len(raw) - len(raw.lstrip())
        while open_nodes and open_nodes[-1][0] >= indent:
            open_nodes.pop()
        lines.append((open_nodes[-1][1] if open_nodes else "file", stripped))
        if stripped.count("(") > stripped.count(")"):
            open_nodes.append((indent, head(stripped)))
    return lines


def _cut(text: str) -> str:
    return text if len(text) <= EXAMPLE_CHARS else text[:EXAMPLE_CHARS] + "..."


def compare(original: str, copy: str) -> tuple[int, dict[str, Kind]]:
    """The lines that differ, by kind ("<the node it sits in> > <its first word>", module docstring), and how
    many lines differ only in indentation. Nets are compared by name (nets_by_name)."""
    original, copy = nets_by_name(original), nets_by_name(copy)
    old, new = lines_in(original), lines_in(copy)
    removed, added = Counter(old) - Counter(new), Counter(new) - Counter(old)
    raw_old, raw_new = original.splitlines(), copy.splitlines()
    stripped_old = Counter(line.strip() for line in raw_old)
    stripped_new = Counter(line.strip() for line in raw_new)
    reindented = sum((Counter(raw_new) - Counter(raw_old)).values()) - sum(
        (stripped_new - stripped_old).values()
    )
    by_kind_removed: dict[str, list[str]] = {}
    for (parent, line), count in removed.items():
        by_kind_removed.setdefault(f"{parent} > {head(line)}", []).extend([line] * count)
    by_kind_added: dict[str, list[str]] = {}
    for (parent, line), count in added.items():
        by_kind_added.setdefault(f"{parent} > {head(line)}", []).extend([line] * count)
    kinds: dict[str, Kind] = {}
    for name in sorted(set(by_kind_removed) | set(by_kind_added)):
        gone, came = by_kind_removed.get(name, []), by_kind_added.get(name, [])
        pairs = min(len(gone), len(came))
        if pairs:
            example = f"{_cut(gone[0])}  ->  {_cut(came[0])}"
        else:
            example = ("- " + _cut(gone[0])) if gone else ("+ " + _cut(came[0]))
        kinds[name] = Kind(len(came) - pairs, len(gone) - pairs, pairs, example)
    moved = _moved(old, new, removed, added)
    if moved:
        kinds["order"] = Kind(changed=moved[0], example=moved[1])
    return reindented, kinds


def _kept(lines: list[Line], left_out: Counter[Line]) -> list[Line]:
    """`lines` less those in `left_out` (as many times as it counts them), in their order."""
    left = Counter(left_out)
    kept = []
    for line in lines:
        if left[line] > 0:
            left[line] -= 1
        else:
            kept.append(line)
    return kept


def _moved(
    old: list[Line], new: list[Line], removed: Counter[Line], added: Counter[Line]
) -> tuple[int, str] | None:
    """The lines in both files, in each file's order: how many places differ, and the first, if any do."""
    kept_old, kept_new = _kept(old, removed), _kept(new, added)
    places = [n for n, (a, b) in enumerate(zip(kept_old, kept_new, strict=True)) if a != b]
    if not places:
        return None
    first = places[0]
    where = f"line {first + 1} of the kept lines: {_cut(kept_old[first][1])}  ->  {_cut(kept_new[first][1])}"
    return len(places), where


def corpus_boards() -> list[Path]:
    """The corpus boards (tests/boards/corpus.txt) whose files a KiCad release reads."""
    boards = []
    for line in CORPUS.read_text().splitlines():
        words = line.split()
        if len(words) == 2 and not line.startswith("#"):
            path = repo_root() / words[1]
            version = answers.board_file_version(path.read_bytes()[:500])
            if version is not None and version <= NEWEST_RELEASE_FILE:
                boards.append(path)
    return boards


async def round_trip(engine: Engine, board: Path, out: Path) -> BoardDiff:
    """`board` opened, exported for its own release with no edit, the copy kept in `out` and compared."""
    original = board.read_bytes()
    version = answers.board_file_version(original[:500])
    target = answers.kicad_target_for(version)
    name = board.relative_to(repo_root()).as_posix()
    accepted = False
    try:
        info = await engine.open_session(board)
        try:
            branch = pb.BranchRef(session_id=info.session_id, branch_id=info.main_branch_id)
            response = await engine.export_kicad(branch, target)
            if response.downgrade.outcome == pb.KicadDowngrade.OUTCOME_REFUSED_LOSS:
                # Refused for what KiCad would cut: compared again with the loss accepted, so the table shows
                # the whole round trip (the product never accepts a loss: save_board keeps the newest format).
                response = await engine.export_kicad(branch, target, accept_loss=True)
                accepted = True
        finally:
            await engine.close_session(info.session_id)
    except EngineError as error:  # said in the table, never skipped in silence
        return BoardDiff(name, version, target, f"engine error: {error}")
    downgrade = response.downgrade
    outcome = pb.KicadDowngrade.Outcome.Name(downgrade.outcome) if target else "no target"
    if accepted:
        outcome = f"OUTCOME_REFUSED_LOSS; compared as written with the loss accepted ({outcome})"
    diff = BoardDiff(name, version, downgrade.target or target, outcome)
    changes = "; ".join(f"{c.feature} ({c.count}): {c.detail}" for c in downgrade.changes)
    diff.report = " ".join(part for part in (changes, downgrade.reason, *downgrade.notes) if part)
    copy = downgrade.files.get(board.name)
    if copy is None:
        return diff
    (out / f"{board.stem}.{target}.kicad_pcb").write_bytes(copy)
    old_text, new_text = original.decode(), copy.decode()
    diff.lines = (len(old_text.splitlines()), len(new_text.splitlines()))
    diff.reindented, diff.kinds = compare(old_text, new_text)
    diff.new_duplicate_ids = len(duplicate_ids(new_text) - duplicate_ids(old_text))
    diff.teardrops = (teardrop_zones(old_text), teardrop_zones(new_text))
    return diff


def table(diffs: list[BoardDiff]) -> str:
    """The diffs as markdown: one section per board, one row per kind."""
    lines = ["# The board round trip (L1-T3)", ""]
    for diff in diffs:
        lines.append(
            f"## {diff.board}: file {diff.version} -> {diff.target or 'none'}, {diff.outcome}, lines "
            f"{diff.lines[0]} -> {diff.lines[1]}, indentation only {diff.reindented}, new duplicate IDs "
            f"{diff.new_duplicate_ids}, teardrop zones {diff.teardrops[0]} -> {diff.teardrops[1]}"
        )
        if diff.report:
            lines += ["", f"KiCad's report: {diff.report}"]
        lines += ["", "| kind | added | removed | changed | example |", "|---|---|---|---|---|"]
        for name, kind in diff.kinds.items():
            example = kind.example.replace("|", "\\|")
            lines.append(f"| {name} | {kind.added} | {kind.removed} | {kind.changed} | `{example}` |")
        lines.append("")
    return "\n".join(lines)


async def run(boards: list[Path], out: Path) -> list[BoardDiff]:
    """Every board through one engine (its board root the repo, which it only reads)."""
    process = EngineProcess(default_engine_binary(), repo_root(), ["--max-message-mb", str(MAX_MESSAGE_MB)])
    try:
        await process.wait_ready()
        engine = Engine(process.address, MAX_MESSAGE_MB << 20)
        try:
            await engine.wait_ready(60)
            return [await round_trip(engine, board, out) for board in boards]
        finally:
            await engine.close()
    finally:
        process.stop()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="roundtrip-check", description=__doc__.split("\n\n")[0])
    parser.add_argument("--out", type=Path, default=OUT)
    parser.add_argument("boards", nargs="*", type=Path)
    args = parser.parse_args(argv)
    boards = [board.resolve() for board in args.boards] or corpus_boards()
    args.out.mkdir(parents=True, exist_ok=True)
    diffs = asyncio.run(run(boards, args.out))
    text = table(diffs)
    (args.out / "table.md").write_text(text + "\n")
    (args.out / "diff.json").write_text(json.dumps([asdict(diff) for diff in diffs], indent=1) + "\n")
    print(text)
    written = all("OUTCOME_WRITTEN" in diff.outcome for diff in diffs)
    return 0 if written and not any(diff.new_duplicate_ids for diff in diffs) else 1


if __name__ == "__main__":
    sys.exit(main())
