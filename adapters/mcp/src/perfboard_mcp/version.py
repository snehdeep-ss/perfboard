"""`perfboard-mcp --version` (L1-T10): the adapter's version, and the facts of the engine it would start.

    run.sh --version [--engine-binary <file>] [--container]
    <image> --version                                 (the container's entry point; see packaging/README.md)

The adapter's own line comes first. Then it asks the engine it would start (`perfboard-engine --version`,
which starts no KiCad and opens no board) and prints the engine's lines as they come: the engine's version and
commit, the KiCad it is built on, the board file versions it reads and writes, and where the source is
published. Last, whether the schematic part is here (the worker beside the engine, `schematicpart.py`).
If there is no engine, or it does not answer, a plain line says so, with what to do, and the exit code is 1.
The output holds no clock, no host name and no path of this machine (BACKLOG B495): the engine is named as the
user typed it, or in plain words.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from collections.abc import Sequence
from pathlib import Path

from perfboard_mcp import __version__, schematicpart
from perfboard_mcp.engine import chosen_engine_binary

# `perfboard-engine --version` starts no KiCad: a second is plenty, a cold disk aside.
ENGINE_TIMEOUT_S = 30.0
# Each engine line is printed under the adapter's, set in by this.
_INDENT = "  "
_ENGINE_PROGRAM = "perfboard-engine "


def adapter_line() -> str:
    return f"perfboard-mcp {__version__} (the MCP adapter)"


_BUILD_FIX = "build it with scripts/build.sh in the repo, or name one with --engine-binary."
_REBUILD_FIX = "it is older than this adapter or not perfboard's: build it again with scripts/build.sh."
_IMAGE_FIX = "pull the image again."


def engine_lines(binary: Path, binary_text: str, in_container: bool = False) -> tuple[list[str], bool]:
    """What the engine says of itself, set in under one line that names it; and whether it answered.

    `in_container`: say the fixes in the image's words (there is no `scripts/build.sh` in it).
    """
    if not binary.is_file():
        return [
            f"no engine found: {binary_text} is not there.",
            f"Fix: {_IMAGE_FIX if in_container else _BUILD_FIX}",
        ], False
    try:
        answer = subprocess.run(
            [str(binary), "--version"],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            errors="replace",  # a foreign program's bytes that are not text don't stop us
            timeout=ENGINE_TIMEOUT_S,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        return [f"the engine ({binary_text}) could not be asked: {error.__class__.__name__}."], False
    said = answer.stdout.strip().splitlines()
    if answer.returncode != 0 or not said or not said[0].startswith(_ENGINE_PROGRAM):
        return [
            f"the engine ({binary_text}) did not answer --version (exit {answer.returncode}).",
            f"Fix: {_IMAGE_FIX if in_container else _REBUILD_FIX}",
        ], False
    lines = [f"the engine it starts ({binary_text}):", *(_INDENT + line for line in said)]
    engine_version = said[0].removeprefix(_ENGINE_PROGRAM).strip()
    if engine_version != __version__:
        lines.append(f"note: the engine is version {engine_version}, the adapter {__version__}.")
    lines.append(schematicpart.words(schematicpart.find(binary), in_container) + ".")
    return lines, True


def parse_args(argv: Sequence[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(prog="perfboard-mcp --version", description=__doc__.split("\n\n")[0])
    parser.add_argument("--engine-binary", default=None, help="perfboard-engine (default: the repo's build)")
    parser.add_argument(
        "--container",
        action="store_true",
        help="say the fixes in the container's words (the image's entry point)",
    )
    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> int:
    """Print the lines; 0 when the engine answered, else 1."""
    args = parse_args(sys.argv[1:] if argv is None else argv)
    binary, binary_text = chosen_engine_binary(args.engine_binary)
    lines, answered = engine_lines(binary, binary_text, args.container)
    print("\n".join([adapter_line(), *lines]))
    return 0 if answered else 1
