"""L1-D1, the demo page: docs/demo/l1/index.html, one self-contained file made from the kept session in
docs/demo/l1/session/ (`l1transcript`): what the user said, Claude's words, every tool call with the tool's
answer as the tool gave it, the pictures, the times, the commands that made the folder, and KiCad's own check.
Plain system fonts; it loads nothing; it reads without JavaScript (folding is HTML's own <details>). Each
picture is in the page once (a style rule), however often it is shown. KiCad's numbers are read from KiCad's
own output kept beside the session, never typed.

    python -m d1demo.l1page [--out FILE]   # docs/demo/l1/index.html again from docs/demo/l1/session/
                                           # (and the run before it, docs/demo/l1/session-1/, folded)
"""

from __future__ import annotations

import argparse
import base64
import html
import json
import re
import struct
import sys
from collections.abc import Sequence
from pathlib import Path
from typing import Any

from d1demo import l1transcript
from d1demo.l1transcript import Said, Session, ToolCall
from perfboard_mcp.engine import repo_root

PAGE_DIR = repo_root() / "docs" / "demo" / "l1"
SESSION_DIR = PAGE_DIR / "session"
# L1-D2: the earlier runs, kept beside the newest as session-1/, session-2/, ... and folded on its page.
EARLIER_PREFIX = "session-"
TITLE = "perfboard demo session"
# A tool answer longer than this many lines is folded (it opens with a click).
FOLD_LINES = 12
_TOKEN_NAMES = {
    "input_tokens": "input",
    "output_tokens": "output",
    "cache_read_input_tokens": "read from cache",
    "cache_creation_input_tokens": "written to cache",
}

_STYLE = """
:root {
  --bg: #f6f7f5; --surface: #ffffff; --ink: #1b1f1c; --muted: #5a645d; --line: #d6dcd7;
  --you: #e8eef9; --you-line: #b9c8e6; --tool: #f3f0e8; --tool-line: #ddd4bf; --accent: #8a4b1d;
  --bad: #a3271d; --warn: #8a6100; --code: #f0f2f0;
}
@media (prefers-color-scheme: dark) { :root:not([data-theme="light"]) {
  --bg: #121513; --surface: #1a1e1b; --ink: #e6ebe7; --muted: #a2ada5; --line: #2f3631;
  --you: #1c2638; --you-line: #33476b; --tool: #24211a; --tool-line: #4a4232; --accent: #e09a62;
  --bad: #f08a80; --warn: #e2bd5a; --code: #202521; color-scheme: dark; } }
:root[data-theme="dark"] {
  --bg: #121513; --surface: #1a1e1b; --ink: #e6ebe7; --muted: #a2ada5; --line: #2f3631;
  --you: #1c2638; --you-line: #33476b; --tool: #24211a; --tool-line: #4a4232; --accent: #e09a62;
  --bad: #f08a80; --warn: #e2bd5a; --code: #202521; color-scheme: dark; }
* { box-sizing: border-box; }
body { margin: 0; background: var(--bg); color: var(--ink);
  font: 16px/1.55 system-ui, -apple-system, "Segoe UI", Roboto, sans-serif; }
main { max-width: 920px; margin: 0 auto; padding: 24px 16px 64px; }
h1 { font-size: 1.6rem; line-height: 1.2; margin: 0 0 8px; }
h2 { font-size: 1.25rem; margin: 40px 0 12px; padding-top: 12px; border-top: 1px solid var(--line); }
h3 { font-size: 1.05rem; margin: 24px 0 8px; }
p { margin: 0 0 10px; }
a { color: var(--accent); }
code, pre, .mono { font-family: ui-monospace, "SFMono-Regular", Menlo, Consolas, monospace;
  font-size: 0.86rem; }
code { background: var(--code); padding: 0 3px; border-radius: 3px; overflow-wrap: anywhere; }
pre { background: var(--code); border: 1px solid var(--line); border-radius: 6px; padding: 10px;
  margin: 6px 0; overflow-x: auto; white-space: pre-wrap; overflow-wrap: anywhere; max-width: 100%; }
.lede { color: var(--muted); }
.result { list-style: none; padding: 0; margin: 0; display: grid; gap: 8px; }
.result li { background: var(--surface); border: 1px solid var(--line); border-radius: 6px;
  padding: 10px 12px; }
.result b { display: inline-block; min-width: 9ch; }
.notes li { margin-bottom: 8px; }
.tag { font-size: 0.78rem; font-weight: 600; text-transform: uppercase; letter-spacing: 0.04em;
  margin-right: 6px; }
.tag.wrong { color: var(--bad); } .tag.gap, .tag.surprise { color: var(--warn); }
.tag.not-checked, .tag.set-up { color: var(--muted); }
.turn { margin: 28px 0; }
.you { background: var(--you); border: 1px solid var(--you-line); border-radius: 8px; padding: 10px 12px; }
.who { font-size: 0.8rem; font-weight: 600; color: var(--muted); display: flex;
  justify-content: space-between; gap: 8px; flex-wrap: wrap; }
.claude { background: var(--surface); border: 1px solid var(--line); border-radius: 8px; padding: 10px 12px;
  margin-top: 10px; }
.claude table { border-collapse: collapse; margin: 8px 0; display: block; overflow-x: auto; max-width: 100%; }
.claude th, .claude td { border: 1px solid var(--line); padding: 3px 8px; text-align: left; }
.claude ul { margin: 4px 0 10px; padding-left: 22px; }
.claude h4 { margin: 12px 0 6px; font-size: 1rem; }
.tool { background: var(--tool); border: 1px solid var(--tool-line); border-radius: 8px; padding: 8px 12px;
  margin-top: 10px; }
.tool .name { font-weight: 600; }
.tool.error { border-color: var(--bad); }
details > summary { cursor: pointer; color: var(--accent); margin: 4px 0; }
figure { margin: 8px 0; }
.pic { width: 100%; border: 1px solid var(--line); border-radius: 4px; background-size: contain;
  background-repeat: no-repeat; }
figcaption { font-size: 0.85rem; color: var(--muted); margin-top: 4px; }
.pair { display: grid; grid-template-columns: repeat(auto-fit, minmax(260px, 1fr)); gap: 12px; }
.facts { border-collapse: collapse; width: 100%; }
.facts th, .facts td { border-bottom: 1px solid var(--line); padding: 4px 6px; text-align: left;
  vertical-align: top; }
.end { color: var(--muted); font-size: 0.85rem; margin-top: 6px; }
.tool .mono, .facts td { overflow-wrap: anywhere; }
h1, h2, p, li { overflow-wrap: break-word; }
"""


def _e(text: object) -> str:
    return html.escape(str(text), quote=True)


def _inline(text: str) -> str:
    """Markdown's inline marks Claude uses: `code` and **bold**, on escaped text."""
    parts = re.split(r"(`[^`]+`)", text)
    out = []
    for part in parts:
        if part.startswith("`") and part.endswith("`") and len(part) > 1:
            out.append(f"<code>{_e(part[1:-1])}</code>")
        else:
            out.append(re.sub(r"\*\*(.+?)\*\*", r"<b>\1</b>", _e(part)))
    return "".join(out)


def _table(rows: list[str]) -> str:
    cells = [[cell.strip() for cell in row.strip().strip("|").split("|")] for row in rows]
    body = [row for row in cells[1:] if not all(re.fullmatch(r":?-+:?", cell) for cell in row)]
    head = "".join(f"<th>{_inline(cell)}</th>" for cell in cells[0])
    rest = "".join("<tr>" + "".join(f"<td>{_inline(c)}</td>" for c in row) + "</tr>" for row in body)
    return f"<table><thead><tr>{head}</tr></thead><tbody>{rest}</tbody></table>"


def markdown(text: str) -> str:
    """The small part of Markdown Claude's answers use: headings, lists (two levels), tables, paragraphs, bold
    and code. Anything else stays as text; nothing in it can make HTML (every character is escaped)."""
    blocks: list[str] = []
    lines = text.splitlines()
    index = 0
    while index < len(lines):
        line = lines[index]
        if not line.strip():
            index += 1
            continue
        heading = re.match(r"^#{1,6}\s+(.*)$", line)
        if heading:
            blocks.append(f"<h4>{_inline(heading.group(1))}</h4>")
            index += 1
        elif line.lstrip().startswith("|"):
            rows = []
            while index < len(lines) and lines[index].lstrip().startswith("|"):
                rows.append(lines[index])
                index += 1
            blocks.append(_table(rows))
        elif re.match(r"^\s*[-*]\s+", line):
            items: list[tuple[int, str]] = []
            while index < len(lines) and re.match(r"^\s*[-*]\s+", lines[index]):
                item = re.match(r"^(\s*)[-*]\s+(.*)$", lines[index])
                assert item is not None
                items.append((1 if len(item.group(1)) >= 2 else 0, item.group(2)))
                index += 1
            blocks.append(_list(items))
        else:
            paragraph = []
            while (
                index < len(lines)
                and lines[index].strip()
                and not re.match(r"^(#|\s*[-*]\s|\s*\|)", lines[index])
            ):
                paragraph.append(lines[index])
                index += 1
            blocks.append(f"<p>{_inline(' '.join(paragraph))}</p>")
    return "".join(blocks)


def _list(items: list[tuple[int, str]]) -> str:
    out = ["<ul>"]
    open_inner = False
    for level, text in items:
        if level == 1 and not open_inner:
            out.append("<ul>")
            open_inner = True
        elif level == 0 and open_inner:
            out.append("</ul>")
            open_inner = False
        out.append(f"<li>{_inline(text)}</li>")
    if open_inner:
        out.append("</ul>")
    out.append("</ul>")
    return "".join(out)


def _seconds(value: float | None) -> str:
    return "no answer" if value is None else f"{value:.1f} s"


class Pictures:
    """Every picture of the session, each embedded once as a style rule (`.pic-N`) and shown by a `<div>`
    wherever it is needed; the same bytes twice are one picture."""

    def __init__(self) -> None:
        self.rules: list[str] = []
        self.numbers: dict[str, int] = {}
        self.first_turn: dict[int, int] = {}

    def show(self, media: str, data: str, caption: str, turn: int | None) -> str:
        """A picture shown in `turn` (None: outside the turns, with no note of where else it is)."""
        number = self.numbers.get(data)
        note = ""
        if number is None:
            number = self.numbers[data] = len(self.numbers) + 1
            self.first_turn[number] = turn or 0
            width, height = _png_size(data)
            self.rules.append(
                f".pic-{number} {{ background-image: url(data:{media};base64,{data}); "
                f"aspect-ratio: {width} / {height}; }}"
            )
        elif turn is not None and self.first_turn[number] != turn:
            note = f" (the same picture, byte for byte, as in turn {self.first_turn[number]})"
        return (
            f'<figure><div class="pic pic-{number}" role="img" aria-label="{_e(caption)}"></div>'
            f"<figcaption>{_e(caption)}{note}</figcaption></figure>"
        )

    def style(self) -> str:
        return "\n".join(self.rules)


def _png_size(data: str) -> tuple[int, int]:
    """A PNG's width and height from its header (1, 1 for anything else)."""
    head = base64.b64decode(data[:44])
    if head[:8] != b"\x89PNG\r\n\x1a\n" or len(head) < 24:
        return 1, 1
    width, height = struct.unpack(">II", head[16:24])
    return int(width), int(height)


def _tool(call: ToolCall, turn_number: int, pictures: Pictures) -> str:
    arguments = json.dumps(call.arguments, ensure_ascii=False) if call.arguments else "(no arguments)"
    answer = _e(call.answer)
    lines = call.answer.count("\n") + 1
    shown = (
        f"<pre>{answer}</pre>"
        if lines <= FOLD_LINES
        else f"<details><summary>The tool's answer ({lines} lines): open</summary>"
        f"<pre>{answer}</pre></details>"
    )
    figures = "".join(
        pictures.show(media, data, f"The picture the tool gave in turn {turn_number}", turn_number)
        for media, data in call.pictures
    )
    error = " error" if call.is_error else ""
    return (
        f'<div class="tool{error}"><div class="who"><span>Tool call: '
        f'<span class="name mono">{_e(call.name)}</span>'
        f"{' (answered with an error)' if call.is_error else ''}</span>"
        f"<span>asked at {call.asked_s:.1f} s, took {_seconds(call.seconds)}</span></div>"
        f'<div class="mono">{_e(arguments)}</div>{figures}{shown}</div>'
    )


def _plural(count: int, word: str) -> str:
    return f"{count} {word}" + ("" if count == 1 else "s")


def _turn(number: int, turn: l1transcript.Turn, pictures: Pictures) -> str:
    steps = []
    for step in turn.steps:
        if isinstance(step, Said):
            steps.append(
                '<div class="claude"><div class="who"><span>Claude</span>'
                f"<span>at {step.at_s:.1f} s</span></div>"
                f"{markdown(step.text)}</div>"
            )
        else:
            steps.append(_tool(step, number, pictures))
    took = (
        ""
        if turn.ended_s is None
        else f"; the answer ended at {turn.ended_s:.1f} s ({turn.ended_s - turn.sent_s:.1f} s)"
    )
    cost = "" if turn.cost_usd is None else f"; cost ${turn.cost_usd:.2f}"
    ended = "" if turn.ended == "result" else f" <b>The turn did not end normally: {_e(turn.ended)}.</b>"
    return (
        f'<section class="turn" id="turn-{number}"><div class="you"><div class="who">'
        f"<span>You (turn {number})</span>"
        f"<span>said at {turn.sent_s:.1f} s</span></div>{_e(turn.sentence)}</div>"
        + "".join(steps)
        + f'<p class="end">Turn {number}: {_plural(len(turn.tool_calls), "tool call")}'
        + f"{took}{cost}.{ended}</p></section>"
    )


def _tokens(tokens: dict[str, int]) -> str:
    return ", ".join(f"{tokens.get(key, 0):,} {name}" for key, name in _TOKEN_NAMES.items())


def _notes(notes: list[dict[str, Any]], link_turns: bool = True) -> str:
    """The "went wrong" notes, each with its turn: a link to it when the turn is on this page."""
    items = []
    for note in notes:
        turn = f"turn {note['turn']}"
        where = (
            "after the session"
            if not note["turn"]
            else f'<a href="#turn-{note["turn"]}">{turn}</a>'
            if link_turns
            else turn
        )
        kind = note["kind"]
        tag = f'<span class="tag {kind.replace(" ", "-")}">{_e(kind)}</span>'
        items.append(f"<li>{tag}({where}) {_e(note['text'])}</li>")
    return f'<ol class="notes">{"".join(items)}</ol>'


def _before_after(session: Session, pictures: Pictures) -> str:
    """The session's first picture and, side by side, the first picture of the last turn that gave one (each
    still embedded only once). The last turn's first picture, not its last: a turn may add a view of one layer
    after the whole board (L1-D3's turn 4)."""
    shown = [
        (number, call)
        for number, turn in enumerate(session.turns, 1)
        for call in turn.tool_calls
        if call.pictures
    ]
    if not shown:
        return "<p>The session gave no picture.</p>"
    first_turn, first = shown[0]
    last_turn, last = next((number, call) for number, call in shown if number == shown[-1][0])
    figures = [
        pictures.show(
            *first.pictures[0], f"Before: the board as its designer routed it (turn {first_turn})", None
        )
    ]
    if last is not first:
        caption = f"After: routed by perfboard's in-house router (turn {last_turn})"
        figures.append(pictures.show(*last.pictures[0], caption, None))
    return f'<div class="pair">{"".join(figures)}</div>'


# What the "went wrong" line says of the demo page's counts when the run's facts say nothing else. A run whose
# counts differ from the demo page's says so in its own facts, `as_expected` (L1-D3).
_AS_EXPECTED = "Every count the demo page expects came out as expected."

_DRC_LINE = re.compile(r"^- (\w+): (\d+) \((error|warning)\)$", re.M)


def drc_counts(answer: str) -> dict[str, int]:
    """perfboard's DRC answer's counts by type, as `type (severity)`."""
    return {f"{kind} ({level})": int(count) for kind, count, level in _DRC_LINE.findall(answer)}


def kicad_check(report: dict[str, Any], opened: dict[str, Any]) -> dict[str, Any]:
    """What KiCad's own check of the saved board says, from kicad-cli's DRC report and the line of
    `kicad_board_facts.py`: its version, its counts, its DRC by `type (severity)`, the places of the
    connection_width findings, and the library warnings' message."""
    violations = report.get("violations", [])
    by_type: dict[str, int] = {}
    for found in violations:
        key = f"{found['type']} ({found['severity']})"
        by_type[key] = by_type.get(key, 0) + 1
    spots = sorted(
        {
            f"{found['description']} at ({found['items'][0]['pos']['x']}, "
            f"{found['items'][0]['pos']['y']}) mm, "
            f"item: {found['items'][0]['description']}"
            for found in violations
            if found["type"] == "connection_width"
        }
    )
    library = [found["description"] for found in violations if found["type"].startswith("lib_footprint_")]
    return {
        "version": report.get("kicad_version", "?"),
        "opens": bool(opened.get("opens")),
        "counts": {key: opened.get(key) for key in ("footprints", "tracks", "arcs", "vias", "zones")},
        "filled_polygons": opened.get("filled_polygons"),
        "by_type": dict(sorted(by_type.items())),
        "errors": sum(n for key, n in by_type.items() if key.endswith("(error)")),
        "unconnected": len(report.get("unconnected_items", [])),
        "connection_width_spots": spots,
        "library_message": library[0] if library else "",
        "library": len(library),
    }


def _calls(session: Session) -> list[ToolCall]:
    return [call for turn in session.turns for call in turn.tool_calls]


def _kicad_line(session: Session, kicad: dict[str, Any], library_note: str = "") -> str:
    """The "came out" line's KiCad part, every number from KiCad's own output or the session."""
    calls = _calls(session)
    added = next(
        (
            m.group(1)
            for c in calls
            if c.name == "route_board"
            for m in [re.search(r"(\d+) added", c.answer)]
            if m
        ),
        "?",
    )
    ours = next((drc_counts(c.answer) for c in reversed(calls) if c.name == "check_drc"), {})
    theirs = {k: n for k, n in kicad["by_type"].items() if not k.startswith("lib_footprint_")}
    same = "the same" if theirs == ours else "other"
    library = kicad["library"]
    counts = kicad["counts"]
    return (
        f" KiCad {kicad['version']} {'opened' if kicad['opens'] else 'did NOT open'} it: "
        f"{counts['footprints']} "
        f"parts, {counts['tracks']} tracks and {counts['vias']} vias ({counts['tracks']} + {counts['vias']} "
        f"against the route's “{added} added”). Its own DRC: {kicad['errors']} errors, "
        f"{kicad['unconnected']} "
        f"connections left, {same} {sum(theirs.values())} warnings as perfboard's last check, plus {library} "
        f"library warnings ({library_note or 'see the list below'})."
    )


def _route_note(calls: list[ToolCall]) -> str:
    routes = [call for call in calls if call.name == "route_board"]
    if not routes:
        return "no route"
    own = re.search(r"in ([\d.]+) s", routes[0].answer)
    inside = f"the router's own {own.group(1)} s, " if own else ""
    return (
        f"the route call: {_seconds(routes[0].seconds)}, which holds {inside}the pours' refill, "
        "KiCad's count "
        "and the pipe to the image"
    )


def _header(session: Session, facts: dict[str, Any], earlier: int = 0) -> str:
    times = {1: "once", 2: "twice"}.get(earlier, f"{earlier} times")
    runs = "that run is" if earlier == 1 else "those runs are"
    before = (
        f' The demo ran {times} before; {runs} <a href="#earlier">folded further down</a>, with what changed.'
        if earlier
        else ""
    )
    image_id = f" (image ID <code>{_e(facts['image_id'][:12])}</code>)" if facts.get("image_id") else ""
    end = session.turns[-1].ended_s if session.turns else None
    took = "" if end is None else f" It took {end:.1f} s from the first sentence to the last answer"
    cost = (
        ""
        if not took or session.cost_usd is None
        else f" and cost ${session.cost_usd:.2f} by Claude Code's own estimate"
    )
    return (
        "<h1>perfboard demo: KiCad's multichannel board, one real session</h1><p class='lede'>"
        f"One real Claude Code session ran the 10-minute demo on {facts['ran_utc'][:10]} at "
        f"{facts['ran_utc'][11:16]} UTC: perfboard commit <code>{_e(facts['commit'][:8])}</code>, "
        f"image <code>{_e(facts['image'])}</code>{image_id}, "
        f"Claude model <code>{_e(session.model)}</code> (Claude Code {_e(session.claude_code_version)})."
        f"{took}{cost}{'.' if took else ''}{before}</p>"
    )


def _result(
    session: Session,
    facts: dict[str, Any],
    kicad: dict[str, Any],
    heading: str = "<h2>The result in five lines</h2>",
    notes_at: str = '<a href="#notes">listed below</a>',
    kicad_list: str = "",
) -> str:
    """The five result lines. `kicad_list`: where KiCad's list of findings is when it is not the one below
    (a folded earlier run's own kept report)."""
    turns = session.turns
    kicad_line = _kicad_line(session, kicad, facts.get("library_note", ""))
    if kicad_list:
        kicad_line = kicad_line.replace("see the list below", kicad_list)
    end = turns[-1].ended_s or 0.0
    calls = _calls(session)
    # Summed from the exact times, then rounded once (each call's own time is shown rounded).
    tool_s = sum(call.answered_s - call.asked_s for call in calls if call.answered_s is not None)
    cost = "unknown" if session.cost_usd is None else f"${session.cost_usd:.2f}"
    wrong = sum(1 for note in facts["notes"] if note["kind"] == "wrong")
    other = (
        ""
        if not session.other_tools
        else f" Tools that are not perfboard's: {', '.join(session.other_tools)}."
    )
    ready = (
        ""
        if session.ready_s is None
        else f", and {session.ready_s:.1f} s at the start to start Claude Code and the image"
    )
    return (
        f'{heading}<ul class="result">'
        f"<li><b>Asked:</b> {_e(facts['asked'])}.</li>"
        f"<li><b>Came out:</b> {_e(facts['came_out'])}{_e(kicad_line)}</li>"
        f"<li><b>Took:</b> {end:.1f} s from the first sentence to the last answer. Of that, {tool_s:.1f} s "
        f"went to {_plural(len(calls), 'tool call')} ({_route_note(calls)}){ready}; the rest is Claude "
        "reading "
        "and writing.</li>"
        f"<li><b>Cost:</b> {cost} as Claude Code reports it (tokens: {_tokens(session.tokens)}). The "
        "session ran on a Claude subscription login, so this is Claude Code's own estimate, not a bill.</li>"
        f"<li><b>Went wrong:</b> {_plural(wrong, 'thing')} Claude or perfboard said were wrong, and some "
        f"surprises and gaps, {notes_at}, each with its turn. {_e(facts.get('as_expected', _AS_EXPECTED))}"
        f"{other}</li></ul>"
    )


def _commands(facts: dict[str, Any]) -> str:
    out = [
        "<h2>The commands that made the folder</h2><p>From a new, empty folder, as steps 1 and 2 of the "
        "demo page (<code>demo.md</code>) say (<code>IMAGE</code> is "
        f"<code>{_e(facts['image'])}</code>), with their real output:</p>"
    ]
    for step in facts["folder_steps"]:
        timing = "" if step["seconds"] is None else f" (exit {step['exit']}, {step['seconds']} s)"
        shown = f"$ {step['line']}{timing}\n{step['output']}".rstrip()
        out.append(f"<pre>{_e(shown)}</pre>")
    out.append(
        "<p>Claude Code was connected the way the install page says: the image started by Podman with these "
        "options, the folder mounted at <code>/boards</code>:</p>"
        '<pre>claude mcp add perfboard -- podman run -i --rm --init --network none -v "$PWD":/boards IMAGE\n'
        "MCP_TOOL_TIMEOUT=1800000 claude</pre>"
        "<p>Here the same <code>podman run -i ...</code> line ran on the build machine, through ssh, and "
        "Claude Code ran headless (<code>claude -p</code> with streaming input, one message per sentence, so "
        "the image and the open board lived through all five sentences). The session was run by "
        "<code>python -m d1demo.l1session</code> and this page made by <code>python -m d1demo.l1page</code> "
        "(in <code>adapters/mcp</code>).</p>"
        f"<p>The image: {facts['image_bytes']:,} bytes unpacked, {facts['image_pull_gzip_bytes']:,} bytes "
        "as a compressed copy (about what a download carries). Its check: "
        f"<code>{_e(facts['image_check'])}</code>.</p>"
    )
    return "".join(out)


def _kicad(kicad: dict[str, Any]) -> str:
    counted = ", ".join(f"{name}: {value}" for name, value in kicad["counts"].items())
    rows = "".join(
        f"<tr><td class='mono'>{_e(kind)}</td><td>{count}</td></tr>"
        for kind, count in kicad["by_type"].items()
    )
    spots = "".join(f"<li>{_e(line)}</li>" for line in kicad["connection_width_spots"])
    return (
        f"<h2>Opened in KiCad</h2><p>KiCad {_e(kicad['version'])} (KiCad's own container image, its command "
        "line, no network) "
        f"{'opened' if kicad['opens'] else 'did NOT open'} "
        "<code>perfboard-out/multichannel_mixer-1/multichannel_mixer-1.kicad_pcb</code>: "
        f"{_e(counted)}, filled polygons: {kicad['filled_polygons']}. Its DRC: {kicad['errors']} errors, "
        f"{kicad['unconnected']} connections left, and these findings:</p>"
        '<table class="facts"><thead><tr><th>KiCad finding (severity)</th><th>count</th></tr></thead>'
        f"<tbody>{rows}</tbody></table>"
        "<p>The connection_width warnings, with the item KiCad names. The place is the one KiCad's report "
        "gives for that item: for a copper pour it is the first corner of the pour's outline, not the narrow "
        f"spot (perfboard's DRC answer gives the spots):</p><ul>{spots}</ul>"
        f"<p>The first library warning says: “{_e(kicad['library_message'])}” "
        "(how many of each kind: the list above; why: the list of what went wrong).</p>"
        "<p>KiCad's own output is kept beside the session: <code>session/kicad-drc.json</code> (kicad-cli's "
        "DRC report, as it wrote it) and <code>session/kicad-open.json</code> (what KiCad's Python counted "
        "when it opened the board). The numbers here are read from those files.</p>"
    )


def _end(folder: Path, not_shown: list[str]) -> str:
    error_text = (folder / "claude-err.txt").read_text()
    exit_text = (folder / "exit.json").read_text().strip()
    error_shown = _e(error_text) if error_text else "(empty: Claude Code wrote nothing there)"
    return (
        "<h2>What this demo does not show</h2><ul>"
        + "".join(f"<li>{_e(line)}</li>" for line in not_shown)
        + "</ul><h2>About this page</h2><p>Made from <code>docs/demo/l1/session/</code>: the session's "
        "transcript as Claude Code wrote it, with each line's time; <code>turns.json</code>; Claude Code's "
        "error output and exit record (below); KiCad's own output; and <code>facts.json</code>, which holds "
        "the "
        "commands' output and the lists above (written by hand from the real outputs). Left out of the kept "
        "transcript: the session's IDs (calls and messages have short stand-ins), the account's rate-limit "
        "lines, the sealed thinking blocks, and the second copy of each picture that Claude Code repeats in "
        "each tool answer. Not kept at all: the MCP server's own error output (ssh's and the image's notes), "
        "which Claude Code keeps in its own logs, not in the transcript or its error output.</p>"
        f"<details><summary>Claude Code's error output: open</summary><pre>{error_shown}</pre></details>"
        f"<details><summary>Claude Code's exit record: open</summary><pre>{_e(exit_text)}</pre></details>"
    )


def _kicad_of(folder: Path) -> dict[str, Any]:
    return kicad_check(
        json.loads((folder / "kicad-drc.json").read_text()),
        json.loads((folder / "kicad-open.json").read_text()),
    )


def _one_earlier(folder: Path) -> str:
    """One earlier run, kept in `folder`: when and from which commit, then its five result lines and its
    "went wrong" list, folded."""
    session, facts = load(folder)
    kicad = _kicad_of(folder)
    when = f"{facts['ran_utc'][:10]} at {facts['ran_utc'][11:16]} UTC"
    kept = f"docs/demo/l1/{folder.name}/"
    result = _result(
        session,
        facts,
        kicad,
        heading="",
        notes_at="listed in the next fold",
        kicad_list=f"KiCad's list of that run: kicad-drc.json in {kept}",
    )
    since = facts.get("since_earlier", [])
    changed = (
        "<p>What changed since the run before it, and what that did:</p>"
        f"<ul>{''.join(f'<li>{_e(line)}</li>' for line in since)}</ul>"
        if since
        else ""
    )
    return (
        f"<h3>The run of {when}</h3><p>perfboard commit <code>{_e(facts['commit'][:8])}</code>; its kept "
        f"files are in <code>{_e(kept)}</code>. In that run's notes, <code>session/</code> means "
        f"<code>{_e(kept)}</code>.</p>"
        f"<details><summary>That run's result in five lines: open</summary>{result}</details>"
        "<details><summary>That run's “went wrong” list: open</summary>"
        f"{_notes(facts['notes'], link_turns=False)}</details>"
        + (
            f"<details><summary>What changed since the run before it: open</summary>{changed}</details>"
            if since
            else ""
        )
    )


def _earlier(folders: Sequence[Path], changed: list[str]) -> str:
    """L1-D2: the earlier runs of the same demo, newest first: what changed in perfboard since the run before
    this one (written by hand in this run's facts), then each run folded. Nothing when there is none."""
    if not folders:
        return ""
    return (
        '<h2 id="earlier">The runs before this one, and what changed</h2>'
        "<p>What changed in perfboard since the run before this one, and what that did:</p>"
        f"<ul>{''.join(f'<li>{_e(line)}</li>' for line in changed)}</ul>"
        + "".join(_one_earlier(folder) for folder in folders)
    )


def page(folder: Path, earlier: Sequence[Path] = ()) -> str:
    """The whole page from the kept files in `folder`, with the runs before it (`earlier`, newest first)
    folded."""
    session, facts = load(folder)
    kicad = _kicad_of(folder)
    pictures = Pictures()
    turns = "".join(_turn(number, turn, pictures) for number, turn in enumerate(session.turns, 1))
    before_after = _before_after(session, pictures)  # after the turns: it names the turn each picture is from
    body = "".join(
        [
            "<main>",
            _header(session, facts, len(earlier)),
            _result(session, facts, kicad),
            f'<h2 id="notes">What went wrong or surprised</h2>{_notes(facts["notes"])}',
            _earlier(earlier, facts.get("since_earlier", [])),
            f"<h2>The board before and after</h2>{before_after}",
            "<h2>The session</h2><p>Each sentence was said word for word as the demo page has it, and "
            "nothing else. Claude had only perfboard's tools (no files, no shell). Times are seconds from "
            "the start of the session, as the lines came from Claude Code; a tool's time is from Claude's "
            "call to the tool's answer, and includes the pipe to the image. Claude's thinking is not shown: "
            "Claude Code's transcript says only that it thought, not what.</p>",
            turns,
            _commands(facts),
            _kicad(kicad),
            _end(folder, facts["not_shown"]),
            "</main>",
        ]
    )
    return (
        '<!doctype html>\n<html lang="en">\n<head>\n<meta charset="utf-8">\n'
        '<meta name="viewport" content="width=device-width, initial-scale=1">\n'
        f"<title>{_e(TITLE)}</title>\n<style>{_STYLE}</style>\n<style>\n{pictures.style()}\n</style>\n"
        f"</head>\n<body>\n{body}\n</body>\n</html>\n"
    )


def earlier_runs(page_dir: Path) -> list[Path]:
    """The kept earlier runs beside the newest: `session-N/`, the highest N (the newest) first."""
    found = [
        folder
        for folder in page_dir.glob(f"{EARLIER_PREFIX}*")
        if folder.is_dir() and folder.name.removeprefix(EARLIER_PREFIX).isdecimal()
    ]
    return sorted(found, key=lambda folder: -int(folder.name.removeprefix(EARLIER_PREFIX)))


def load(folder: Path) -> tuple[Session, dict[str, Any]]:
    events = [json.loads(line) for line in (folder / "transcript.jsonl").read_text().splitlines() if line]
    turns = json.loads((folder / "turns.json").read_text())
    facts = json.loads((folder / "facts.json").read_text())
    return l1transcript.read(events, turns), facts


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="l1page", description="The demo page from the kept session.")
    parser.add_argument("--session", type=Path, default=SESSION_DIR, help="the kept session's folder")
    parser.add_argument(
        "--earlier",
        type=Path,
        nargs="*",
        default=None,
        help="the runs before it, newest first, folded on the page (default: session-N/ beside it)",
    )
    parser.add_argument("--out", type=Path, default=PAGE_DIR / "index.html", help="where the page goes")
    args = parser.parse_args(argv)
    earlier = earlier_runs(args.session.parent) if args.earlier is None else args.earlier
    args.out.write_text(page(args.session, earlier))
    print(f"page: {args.out} ({args.out.stat().st_size / 1e6:.2f} MB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
