"""`perfboard-engine`'s command-line runs the head-to-head scores with (run, replay, hello): the same engine
the AI used, but in its own processes, after the AI has gone (D1-T17)."""

from __future__ import annotations

import json
import subprocess
from pathlib import Path
from typing import Any

from perfboard_mcp.engine import default_engine_binary

# A route on One-Air-Max takes minutes; the judgement's route stops itself at 60 (settings.JUDGE_ROUTE).
_TIMEOUT_S = 75 * 60


class EngineCliError(RuntimeError):
    """A perfboard-engine command that failed, with its own error text."""


def _engine(*args: str) -> str:
    command = [str(default_engine_binary()), *args]
    done = subprocess.run(
        command, capture_output=True, text=True, timeout=_TIMEOUT_S, stdin=subprocess.DEVNULL, check=False
    )
    if done.returncode != 0:
        raise EngineCliError(f"{' '.join(args[:2])} exited {done.returncode}: {_reason(done)}")
    return done.stdout


def _reason(done: subprocess.CompletedProcess[str]) -> str:
    """Why the engine failed: an error on stdout, on its own or inside an answer (`replay` and `run` say it
    there), or else stderr's last line, which for those two is only a timing. Skips what isn't whole JSON: a
    crash can cut a line off, and `hello` prints over many lines."""
    for text in reversed(done.stdout.splitlines()):
        try:
            line = json.loads(text)
        except json.JSONDecodeError:
            continue
        if isinstance(line, dict):
            for answer in (line, *line.values()):
                error = answer.get("error") if isinstance(answer, dict) else None
                if isinstance(error, dict):
                    return f"{error.get('code')}: {error.get('message')}"
    return (done.stderr.strip().splitlines() or ["no error text"])[-1]


def _lines(text: str) -> list[dict[str, Any]]:
    return [json.loads(line) for line in text.splitlines() if line.startswith("{")]


def _save(save_copy: Path | None) -> list[str]:
    return [] if save_copy is None else ["--save-copy", str(save_copy)]


def run(board: Path, requests: Path, save_copy: Path | None = None) -> list[dict[str, Any]]:
    """`run` the requests on `board`, and save the result as `save_copy` if given; one dict per output
    line."""
    return _lines(_engine("run", str(board), str(requests), *_save(save_copy)))


def replay(board: Path, journal: Path, save_copy: Path | None = None) -> dict[str, Any]:
    """`replay --score` (and `--save-copy`): the journal's board rebuilt on `board`, scored, and saved if
    asked. Raises EngineCliError if the replay doesn't match the journal (then nothing is scored or saved)."""
    found: dict[str, Any] = {}
    for line in _lines(_engine("replay", str(board), str(journal), "--score", *_save(save_copy))):
        found.update(line)
    if not found.get("replay", {}).get("fingerprint_match"):
        raise EngineCliError(f"the journal {journal} doesn't replay on {board}")
    return found


def hello(board: Path) -> dict[str, Any]:
    """`hello`: the board's counts, unrouted connections and full DRC by type."""
    found: dict[str, Any] = json.loads(_engine("hello", str(board)))
    return found
