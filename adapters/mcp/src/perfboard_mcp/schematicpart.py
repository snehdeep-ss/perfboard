"""Whether the schematic part is here: the worker program `perfboard-schematic` beside the engine.

The engine starts the worker from its own folder for each schematic session (ADR-0030), so the worker is
looked for there, never on a path of its own. It is asked nothing: started with no words, a working worker
prints its usage and ends with exit 2, before KiCad starts. That shows the program is there and its libraries
load. The schematic tools stay off unless the adapter is started with `--schematic` (the image:
`mcp --schematic`).

`doctor` and `--version` say what this finds (doctor.py, version.py). No path of this machine is printed.
"""

from __future__ import annotations

import subprocess
from dataclasses import dataclass
from pathlib import Path
from typing import Literal

WORKER_NAME = "perfboard-schematic"
# A worker started with no words prints its usage and ends with this code (apps/schematic/Main.cpp).
_USAGE_EXIT = 2
_USAGE_START = "usage:"
# Loading KiCad's libraries takes well under a second; a cold disk can take longer.
WORKER_TIMEOUT_S = 30.0

State = Literal["here", "missing", "broken"]


@dataclass(frozen=True)
class SchematicPart:
    """What was found: the worker works ("here"), is not there ("missing"), or did not start ("broken")."""

    state: State
    why: str = ""  # for "broken": what went wrong, in a few words


def worker_beside(engine_binary: Path) -> Path:
    """The worker the engine starts: in the engine's own folder (apps/engine/Main.cpp)."""
    return engine_binary.parent / WORKER_NAME


def find(engine_binary: Path) -> SchematicPart:
    """Whether the worker beside `engine_binary` is there and starts."""
    worker = worker_beside(engine_binary)
    if not worker.is_file():
        return SchematicPart("missing")
    try:
        answer = subprocess.run(
            [str(worker)],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            errors="replace",
            timeout=WORKER_TIMEOUT_S,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        return SchematicPart("broken", f"it could not be run ({error.__class__.__name__})")
    if answer.returncode != _USAGE_EXIT or not answer.stderr.lstrip().startswith(_USAGE_START):
        return SchematicPart("broken", f"it did not start (exit {answer.returncode})")
    return SchematicPart("here")


def switch_words(in_container: bool) -> str:
    """How the user turns the schematic tools on."""
    return "start the image as `mcp --schematic`" if in_container else "start the adapter with --schematic"


def words(part: SchematicPart, in_container: bool) -> str:
    """One plain sentence on the schematic part, for `--version` and doctor."""
    if part.state == "here":
        return (
            f"the schematic part is here ({WORKER_NAME}); its tools are off unless you "
            f"{switch_words(in_container)}"
        )
    if part.state == "missing":
        return f"the schematic part is not in this install (no {WORKER_NAME} beside the engine)"
    return f"the schematic part is broken: {WORKER_NAME} is beside the engine, but {part.why}"


def fix(in_container: bool) -> str:
    """What to do about a broken worker."""
    if in_container:
        return "pull the image again."
    return f"build it again: cmake --build build/Release --target {WORKER_NAME}."
