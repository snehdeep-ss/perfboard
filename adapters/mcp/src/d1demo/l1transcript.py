"""L1-D1, the demo page: what a demo session's transcript says, and the copy of it that is kept in the repo.

`keep` turns a run's raw files (`l1session`) into one file that may be shared: every stream-json line with
the seconds from the start when it came (`at_s`), without the IDs of the Claude session, the account's rate
limits, a second copy of each picture, or this machine's paths and names. `read` turns that kept file into the
conversation the page shows: for each sentence the user said, Claude's words and each tool call (its name,
arguments and the tool's answer, as the tool gave it), with their times, and what the turn cost.

    python -m d1demo.l1transcript RUN_DIR OUT_DIR [--words-file F] [--kicad-drc F --kicad-open F]
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from collections import Counter
from collections.abc import Iterable
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from perfboard_mcp import privacy

OUR_TOOLS = "mcp__perfboard__"
# Keys whose values name the Claude session, the request or this machine: never kept. A thinking block's
# `signature` is a sealed blob with no text a reader can use (the CLI gives no thinking text): left out too.
# Inside a tool's arguments nothing is dropped: an argument may be called `id` or `signature`.
_DROPPED_KEYS = frozenset(
    {"session_id", "uuid", "parent_uuid", "request_id", "cwd", "memory_paths", "signature"}
)
# The subtrees that hold a tool's own arguments (never renamed or dropped, only scrubbed for private names).
_ARGUMENT_KEYS = frozenset({"input", "wire_tool_inputs"})
# What of Claude Code's start line is kept (the rest names this machine's setup, not the session).
_INIT_KEPT = ("type", "subtype", "model", "claude_code_version", "tools", "mcp_servers", "permissionMode")
# Lines about the account, not the session.
_DROPPED_TYPES = frozenset({"rate_limit_event"})
# The API's IDs of a message, a tool call or a request, as a value or as a key: kept as short stand-ins, so a
# call still pairs with its answer but names nothing.
_API_ID = re.compile(r"^(?:toolu|srvtoolu|msg|req)_[A-Za-z0-9]+$")
# The second copy of a picture: Claude Code repeats a tool's answer in `tool_use_result`.
_PICTURE_LEFT_OUT = "(left out: the same picture is in this line's message content)"
_TOKEN_KEYS = ("input_tokens", "output_tokens", "cache_read_input_tokens", "cache_creation_input_tokens")


def scrub_text(text: str, words: Iterable[str] = ()) -> str:
    """`privacy.scrub`, and each of `words` (a machine's or a cloud project's name) as `<private>`."""
    text = privacy.scrub(text)
    for word in words:
        if word:
            text = text.replace(word, "<private>")
    return text


class _Scrubber:
    def __init__(self, words: Iterable[str]) -> None:
        self.words = [w for w in words if w]
        self.aliases: dict[str, str] = {}
        self.counts: Counter[str] = Counter()

    def alias(self, value: str) -> str:
        if value not in self.aliases:
            self.aliases[value] = f"id-{len(self.aliases) + 1}"
        self.counts["IDs given a stand-in"] += 1
        return self.aliases[value]

    def text(self, value: str) -> str:
        if _API_ID.match(value):
            return self.alias(value)
        scrubbed = scrub_text(value, self.words)
        if scrubbed != value:
            self.counts["texts with a private name or path replaced"] += 1
        return scrubbed

    def value(self, key: str, value: Any, in_arguments: bool = False, in_copy: bool = False) -> Any:
        if isinstance(value, dict):
            return self._dict(key, value, in_arguments, in_copy)
        if isinstance(value, list):
            return [self.value(key, item, in_arguments, in_copy) for item in value]
        if isinstance(value, str):
            if key == "data" and not in_arguments:  # a picture's bytes
                if in_copy:
                    self.counts["second copies of a picture left out"] += 1
                    return _PICTURE_LEFT_OUT
                return value
            return self.text(value)
        return value

    def _dict(self, key: str, value: dict[str, Any], in_arguments: bool, in_copy: bool) -> dict[str, Any]:
        out: dict[str, Any] = {}
        for name, item in value.items():
            if name in _DROPPED_KEYS and not in_arguments:
                self.counts["keys dropped (session IDs, paths, thinking signatures)"] += 1
                continue
            arguments = in_arguments or name in _ARGUMENT_KEYS
            copy = in_copy or name == "tool_use_result"
            out[self.text(name) if _API_ID.match(name) else name] = self.value(name, item, arguments, copy)
        return out


def keep(
    lines: Iterable[str], arrivals: list[float], words: Iterable[str] = ()
) -> tuple[list[dict[str, Any]], dict[str, int]]:
    """The kept copy of a transcript: each line parsed, with `at_s` (its arrival), scrubbed (the module's
    docstring); and how many replacements of each kind were made. `arrivals` holds one time per line, in
    order. A line that is not JSON is kept as text."""
    scrubber = _Scrubber(words)
    kept: list[dict[str, Any]] = []
    for line, at in zip(lines, arrivals, strict=True):
        try:
            event = json.loads(line)
        except json.JSONDecodeError:
            kept.append({"type": "not-json", "text": scrubber.text(line), "at_s": at})
            continue
        if event.get("type") in _DROPPED_TYPES:
            scrubber.counts["rate-limit lines dropped"] += 1
            continue
        if event.get("type") == "system" and event.get("subtype") == "init":
            event = {key: event[key] for key in _INIT_KEPT if key in event}
        cleaned = scrubber.value("", event)
        cleaned["at_s"] = at
        kept.append(cleaned)
    return kept, dict(scrubber.counts)


@dataclass
class ToolCall:
    """One call of a perfboard tool, and the tool's answer."""

    name: str  # the tool's own name (without Claude Code's `mcp__perfboard__`)
    arguments: dict[str, Any]
    asked_s: float
    answer: str = ""  # the answer's text parts, as the tool gave them
    pictures: list[tuple[str, str]] = field(default_factory=list)  # (media type, base64)
    is_error: bool = False
    answered_s: float | None = None  # None: no answer came

    @property
    def seconds(self) -> float | None:
        return None if self.answered_s is None else round(self.answered_s - self.asked_s, 1)


@dataclass
class Said:
    """Something Claude wrote to the user."""

    text: str
    at_s: float


@dataclass
class Turn:
    """One sentence of the user and everything up to the end of its answer."""

    sentence: str
    sent_s: float
    steps: list[ToolCall | Said] = field(default_factory=list)
    ended: str = "no answer"  # "result", or why not ("time limit", "closed")
    ended_s: float | None = None
    cost_usd: float | None = None  # this turn's cost (Claude Code reports the session's total so far)
    tokens: dict[str, int] = field(default_factory=dict)
    is_error: bool = False
    subtype: str = ""

    @property
    def tool_calls(self) -> list[ToolCall]:
        return [step for step in self.steps if isinstance(step, ToolCall)]


@dataclass
class Session:
    model: str
    claude_code_version: str
    turns: list[Turn]
    other_tools: list[str]  # any tool called that is not perfboard's (there should be none)
    ready_s: float | None = None  # when Claude Code's first start line came: its MCP server had started

    @property
    def cost_usd(self) -> float | None:
        costs = [turn.cost_usd for turn in self.turns if turn.cost_usd is not None]
        return round(sum(costs), 4) if costs else None

    @property
    def tokens(self) -> dict[str, int]:
        return {key: sum(turn.tokens.get(key, 0) for turn in self.turns) for key in _TOKEN_KEYS}


def _answer_parts(content: Any) -> tuple[str, list[tuple[str, str]]]:
    if isinstance(content, str):
        return content, []
    texts: list[str] = []
    pictures: list[tuple[str, str]] = []
    for block in content or []:
        if block.get("type") == "text":
            texts.append(block.get("text", ""))
        elif block.get("type") == "image":
            source = block.get("source") or {}
            pictures.append((source.get("media_type", "image/png"), source.get("data", "")))
    return "\n".join(texts), pictures


class _Reader:
    """Reads a kept transcript's lines in order into a Session (`read`)."""

    def __init__(self, turns: list[dict[str, Any]]) -> None:
        self.session = Session(
            model="",
            claude_code_version="",
            turns=[
                Turn(t["sentence"], t["sent_s"], ended=t.get("ended", "no answer"), ended_s=t.get("ended_s"))
                for t in turns
            ],
            other_tools=[],
        )
        self.calls: dict[str, ToolCall] = {}
        self.index = 0
        self.previous_total = 0.0

    def line(self, event: dict[str, Any]) -> None:
        if self.index >= len(self.session.turns):
            return
        kind = event.get("type")
        at = float(event.get("at_s", 0.0))
        if kind == "system" and event.get("subtype") == "init" and not self.session.model:
            self.session.model = event.get("model", "")
            self.session.claude_code_version = event.get("claude_code_version", "")
            self.session.ready_s = at
        elif kind == "assistant":
            self._assistant(event, at)
        elif kind == "user":
            self._user(event, at)
        elif kind == "result":
            self._result(event)

    def _assistant(self, event: dict[str, Any], at: float) -> None:
        turn = self.session.turns[self.index]
        for block in event.get("message", {}).get("content", []):
            if block.get("type") == "text" and block.get("text", "").strip():
                turn.steps.append(Said(text=block["text"], at_s=at))
            elif block.get("type") == "tool_use":
                name = block.get("name", "?")
                if not name.startswith(OUR_TOOLS) and name not in self.session.other_tools:
                    self.session.other_tools.append(name)
                call = ToolCall(
                    name=name.removeprefix(OUR_TOOLS), arguments=block.get("input") or {}, asked_s=at
                )
                self.calls[block.get("id", "")] = call
                turn.steps.append(call)

    def _user(self, event: dict[str, Any], at: float) -> None:
        content = event.get("message", {}).get("content", [])
        for block in content if isinstance(content, list) else []:
            if block.get("type") == "tool_result" and block.get("tool_use_id") in self.calls:
                call = self.calls[block["tool_use_id"]]
                call.answer, call.pictures = _answer_parts(block.get("content"))
                call.is_error = bool(block.get("is_error"))
                call.answered_s = at

    def _result(self, event: dict[str, Any]) -> None:
        turn = self.session.turns[self.index]
        total = event.get("total_cost_usd")
        if isinstance(total, (int, float)):
            turn.cost_usd = round(float(total) - self.previous_total, 4)
            self.previous_total = float(total)
        usage = event.get("usage") or {}
        turn.tokens = {key: int(usage.get(key) or 0) for key in _TOKEN_KEYS}
        turn.is_error = bool(event.get("is_error"))
        turn.subtype = str(event.get("subtype", ""))
        self.index += 1


def read(events: list[dict[str, Any]], turns: list[dict[str, Any]]) -> Session:
    """The conversation in a kept transcript. `turns` is the run's turns.json (each sentence and when it was
    sent and ended). A turn's lines are those after the previous turn's `result` line."""
    reader = _Reader(turns)
    for event in events:
        reader.line(event)
    reader.session.other_tools.sort()
    return reader.session


def keep_run(run: Path, out: Path, words: list[str]) -> dict[str, int]:
    """The kept copy of a run's folder (`l1session`) in `out`: transcript.jsonl (`keep`), turns.json,
    claude-err.txt (Claude Code's error output, scrubbed) and exit.json. Returns the replacements made."""
    lines = (run / "transcript.jsonl").read_text().splitlines()
    arrivals = json.loads((run / "arrivals.json").read_text())
    out.mkdir(parents=True, exist_ok=True)
    kept, counts = keep(lines, arrivals, words)
    (out / "transcript.jsonl").write_text("".join(json.dumps(event) + "\n" for event in kept))
    for name in ("turns.json", "exit.json"):
        (out / name).write_text(json.dumps(json.loads((run / name).read_text()), indent=1) + "\n")
    (out / "claude-err.txt").write_text(scrub_text((run / "claude.err").read_text(errors="replace"), words))
    return counts


def keep_kicad(drc: Path, opened: Path, out: Path, words: list[str]) -> None:
    """KiCad's own check of the saved board, kept as KiCad wrote it (strings scrubbed): kicad-cli's DRC report
    as kicad-drc.json, and the line `scripts/kicad_board_facts.py` printed as kicad-open.json."""
    report = _Scrubber(words).value("", json.loads(drc.read_text()))
    (out / "kicad-drc.json").write_text(json.dumps(report, indent=1) + "\n")
    line = next(text for text in opened.read_text().splitlines() if text.startswith("{"))
    (out / "kicad-open.json").write_text(json.dumps(json.loads(scrub_text(line, words)), indent=1) + "\n")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="l1transcript", description="The kept copy of a demo run.")
    parser.add_argument("run", type=Path, help="the run's folder (l1session)")
    parser.add_argument("out", type=Path, help="where the kept copy goes")
    parser.add_argument("--words-file", type=Path, help="private words to replace, one per line")
    parser.add_argument("--kicad-drc", type=Path, help="kicad-cli's DRC report (JSON) of the saved board")
    parser.add_argument("--kicad-open", type=Path, help="the output of kicad_board_facts.py on it")
    args = parser.parse_args(argv)
    words = args.words_file.read_text().split() if args.words_file else []
    counts = keep_run(args.run, args.out, words)
    if args.kicad_drc and args.kicad_open:
        keep_kicad(args.kicad_drc, args.kicad_open, args.out, words)
    for kind, count in sorted(counts.items()):
        print(f"{kind}: {count}")
    return 0


_PRIVATE_ID = re.compile(r"\b[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\b")
_API_ID_IN_TEXT = re.compile(r"\b(?:toolu|srvtoolu|msg|req)_[A-Za-z0-9]{8,}")


def private_hits(text: str, words: Iterable[str]) -> dict[str, int]:
    """How often `text` (a finished page or kept file) still holds a private word, a home folder, a
    session-like ID (a UUID) or an API ID, by what it holds; kinds with no hit are left out. The words
    themselves are not in the answer. A word counts only as a whole word (a short name can stand by chance
    inside a picture's base64 letters)."""
    found = {
        f"word {n + 1}": len(re.findall(rf"(?<![\w.+/-]){re.escape(word)}(?![\w.+/-])", text))
        for n, word in enumerate(w for w in words if w)
    }
    found["a home folder"] = len(re.findall(r"/home/[^/\s<\"']+|/Users/[^/\s<\"']+", text))
    found["a UUID"] = len(_PRIVATE_ID.findall(text))
    found["an API ID"] = len(_API_ID_IN_TEXT.findall(text))
    return {kind: count for kind, count in found.items() if count}


if __name__ == "__main__":
    sys.exit(main())
