"""L1-D1, the demo page: one real Claude Code session says the five sentences of the public demo page
(`demo.md`, step 3), one at a time, in one conversation, and everything it does is kept.

It is one `claude -p` process with streaming input (`--input-format stream-json`): each sentence is sent as a
user message once the answer to the one before has ended (its `result` line). So the MCP server (the image) is
started once and keeps the open board between the sentences, as in a user's own Claude Code session. Claude
gets only perfboard's tools (no built-in tools, no settings, no skills), as in the head-to-head
(`headtohead.runs`), and the model is the CLI's default (not named on the command line).

What a run leaves in its folder:
- transcript.jsonl: Claude Code's stream-json lines, as they came;
- arrivals.json: for each of those lines, the seconds from the start when it came (the stream has no times);
- turns.json: each sentence, when it was sent and when its answer ended (or why it did not);
- claude.err: Claude Code's error output, and with it the MCP server's (the ssh line's) own notes.
These hold IDs and paths of this machine: `l1transcript.keep` makes the copy that is kept in the repo.

    python -m d1demo.l1session FOLDER --mcp-config MCP_JSON
"""

from __future__ import annotations

import argparse
import json
import os
import queue
import re
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path
from typing import IO, Any

from d1demo import publicpages

DEMO_PAGE = publicpages.page("demo.md")
# A turn that takes longer is cut off and the session ends there (a route of the demo takes seconds).
TURN_LIMIT_S = 30 * 60
# The most the whole session may spend (the demo costs well under this).
BUDGET_USD = 10.0
# A route on a 4-layer board can take minutes: the public install page's tool time-out (milliseconds).
TOOL_TIMEOUT_MS = 1_800_000
# The image is started over ssh on another machine: more time to start than Claude Code's default.
START_TIMEOUT_MS = 60_000
# Variables the session must not take from the calling session (as the head-to-head).
_NOT_INHERITED = ("CLAUDE", "ANTHROPIC", "MCP_")
_SENTENCE = re.compile(r'^\*\*"(.+)"\*\*$')


class DemoPageError(Exception):
    """The demo page does not hold the five sentences where they are expected."""


def demo_sentences(page: str) -> list[str]:
    """The sentences a user says to Claude, word for word: each line of step 3 that is only a bold quote."""
    found: list[str] = []
    in_step = False
    for line in page.splitlines():
        if line.startswith("## "):
            in_step = line.startswith("## 3.")
            continue
        match = _SENTENCE.match(line.strip())
        if in_step and match:
            found.append(match.group(1))
    if not found:
        raise DemoPageError("no bold quoted sentence found in step 3 of the demo page")
    return found


def user_message(text: str) -> str:
    """One line of Claude Code's streaming input: the user says `text`."""
    content = [{"type": "text", "text": text}]
    return json.dumps({"type": "user", "message": {"role": "user", "content": content}})


def claude_command(mcp_config: Path) -> list[str]:
    return [
        "claude", "-p",
        "--input-format", "stream-json", "--output-format", "stream-json", "--verbose",
        "--tools", "",  # no built-in tools: only perfboard's
        "--strict-mcp-config", "--mcp-config", str(mcp_config),
        "--allowedTools", "mcp__perfboard",
        "--setting-sources", "",  # no user, project or local settings
        "--disable-slash-commands",
        "--max-budget-usd", f"{BUDGET_USD:g}",
        "--no-session-persistence",
    ]  # fmt: skip


def session_environment() -> dict[str, str]:
    environment = {k: v for k, v in os.environ.items() if not k.startswith(_NOT_INHERITED)}
    environment["MCP_TOOL_TIMEOUT"] = str(TOOL_TIMEOUT_MS)
    environment["MCP_TIMEOUT"] = str(START_TIMEOUT_MS)
    environment["DISABLE_AUTOUPDATER"] = "1"
    return environment


def _read_lines(stream: IO[bytes], lines: queue.Queue[tuple[float, bytes | None]], start: float) -> None:
    for line in stream:
        lines.put((time.monotonic() - start, line))
    lines.put((time.monotonic() - start, None))


def run_session(folder: Path, mcp_config: Path, sentences: list[str]) -> list[dict[str, Any]]:
    """Says each sentence in turn and keeps everything (the module's docstring). Returns the turns."""
    folder.mkdir(parents=True, exist_ok=False)
    workdir = Path(tempfile.mkdtemp(prefix="perfboard-l1-demo-"))  # outside any repo: nothing to find
    arrivals: list[float] = []
    turns: list[dict[str, Any]] = []
    lines: queue.Queue[tuple[float, bytes | None]] = queue.Queue()
    with (folder / "transcript.jsonl").open("wb") as out, (folder / "claude.err").open("wb") as err:
        start = time.monotonic()
        child = subprocess.Popen(
            claude_command(mcp_config), cwd=workdir, env=session_environment(),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err,
        )  # fmt: skip
        assert child.stdin is not None and child.stdout is not None
        threading.Thread(target=_read_lines, args=(child.stdout, lines, start), daemon=True).start()
        ended = "ended"
        for sentence in sentences:
            turn: dict[str, Any] = {"sentence": sentence, "sent_s": round(time.monotonic() - start, 3)}
            turns.append(turn)
            child.stdin.write((user_message(sentence) + "\n").encode())
            child.stdin.flush()
            ended = _until_result(lines, out, arrivals, start + turn["sent_s"] + TURN_LIMIT_S, start)
            turn["ended"] = ended
            turn["ended_s"] = round(time.monotonic() - start, 3)
            print(f"turn {len(turns)}: {ended} at {turn['ended_s']:.1f} s", flush=True)
            if ended != "result":
                break
        child.stdin.close()
        try:
            child.wait(timeout=60)
        except subprocess.TimeoutExpired:
            child.kill()
            child.wait()
        while not lines.empty():  # what came after the last result
            at, line = lines.get()
            if line is not None:
                out.write(line)
                arrivals.append(round(at, 3))
    (folder / "arrivals.json").write_text(json.dumps(arrivals) + "\n")
    (folder / "turns.json").write_text(json.dumps(turns, indent=1) + "\n")
    (folder / "exit.json").write_text(json.dumps({"claude_exit_code": child.returncode}) + "\n")
    return turns


def _until_result(
    lines: queue.Queue[tuple[float, bytes | None]],
    out: IO[bytes],
    arrivals: list[float],
    deadline: float,
    start: float,
) -> str:
    """Copies lines until this turn's `result` line. Returns "result", or "closed" (Claude Code ended) or
    "time limit"."""
    while True:
        try:
            at, line = lines.get(timeout=max(0.1, deadline - time.monotonic()))
        except queue.Empty:
            return "time limit"
        if line is None:
            return "closed"
        out.write(line)
        out.flush()
        arrivals.append(round(at, 3))
        try:
            event = json.loads(line)
        except json.JSONDecodeError:
            continue
        if event.get("type") == "result":
            return "result"
        if time.monotonic() > deadline:
            return "time limit"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="l1session", description=__doc__)
    parser.add_argument("folder", type=Path, help="a new folder for the run's files")
    parser.add_argument("--mcp-config", type=Path, required=True)
    args = parser.parse_args(argv)
    sentences = demo_sentences(DEMO_PAGE.read_text())
    turns = run_session(args.folder, args.mcp_config.resolve(), sentences)
    return 0 if len(turns) == len(sentences) and all(t["ended"] == "result" for t in turns) else 1


if __name__ == "__main__":
    sys.exit(main())
