"""perfboard's MCP adapter over stdio (D1-T16).

`run.sh [--board-root <folder>] [--engine <address>] [--tools plain] [--journal-out <file>] [--no-save]
[--no-freerouting] [--schematic]`; or `run.sh doctor [--board-root <folder>]` (L1-T6: a self-check that
prints its own lines and ends; `doctor.py`); or `run.sh demo [--board-root <folder>]` (B686: copies KiCad's
multichannel demo board into a new `perfboard-demo/` folder in yours; `demo.py`); or `run.sh --version
[--engine-binary <file>]` (L1-T10: the adapter's version and the engine's own facts; `version.py`).

stdout carries the MCP messages, so nothing else may print there; the engine logs to a file of its own.
"""

from __future__ import annotations

import argparse
import asyncio
import contextlib
import os
import signal
import sys
from pathlib import Path

from perfboard_mcp import demo, doctor, version
from perfboard_mcp.engine import default_engine_binary, repo_root
from perfboard_mcp.server import build_server
from perfboard_mcp.tools import Workbench


def default_board_root() -> Path:
    """The repo's demo boards (the user's answer to D1-T16 Q1)."""
    return repo_root() / "third_party" / "kicad" / "demos"


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(prog="perfboard-mcp", description=__doc__)
    parser.add_argument(
        "--board-root", type=Path, default=default_board_root(), help="the boards the AI may open"
    )
    parser.add_argument("--engine", default=None, help="a running serve's address (default: start one)")
    parser.add_argument(
        "--engine-binary", type=Path, default=default_engine_binary(), help="perfboard-engine"
    )
    parser.add_argument(
        "--tools",
        choices=("full", "full-no-playbook", "plain"),
        default="full",
        help="plain: no search, router, pictures, calculators; full-no-playbook: all but the layout playbook",
    )
    parser.add_argument(
        "--journal-out",
        type=Path,
        default=None,
        help="write the open board's journal here after every change (for perfboard-engine replay)",
    )
    parser.add_argument(
        "--no-save",
        action="store_true",
        help="leave save_board and bug_report out, the tools that write into perfboard-out/ (the "
        "head-to-head's runs keep the tools they were measured with)",
    )
    parser.add_argument(
        "--no-freerouting",
        action="store_true",
        help="offer perfboard's own router only (the container image has no Freerouting)",
    )
    parser.add_argument(
        "--schematic",
        action="store_true",
        help="add the schematic tools (off by default; the image: `mcp --schematic`): open, change, lay out, "
        "ERC, sheets, pictures, save",
    )
    return parser.parse_args(argv)


async def serve(args: argparse.Namespace) -> None:
    bench = Workbench(
        args.board_root, args.engine_binary, args.engine, args.journal_out, args.tools != "plain"
    )

    def stop_now() -> None:
        """SIGTERM: the stdin reader can't be cancelled, so stop our engine (and remove its folder) and leave
        at once; a client that closes stdin first gets the normal shutdown below."""
        bench.stop_engine_now()
        os._exit(128 + signal.SIGTERM)

    asyncio.get_running_loop().add_signal_handler(signal.SIGTERM, stop_now)
    try:
        await build_server(
            bench,
            args.tools,
            save=not args.no_save,
            freerouting=not args.no_freerouting,
            schematics=args.schematic,
        ).run_stdio_async()
    finally:
        await bench.shutdown()


def main() -> None:
    if sys.argv[1:2] == ["doctor"]:  # a sub-command with its own options and its own output (L1-T6)
        raise SystemExit(doctor.main(sys.argv[2:]))
    if sys.argv[1:2] == ["demo"]:  # the same: its own options and output (B686)
        raise SystemExit(demo.main(sys.argv[2:]))
    if sys.argv[1:2] == ["--version"]:  # the same: asks the engine it would start, prints and ends (L1-T10)
        raise SystemExit(version.main(sys.argv[2:]))
    args = parse_args()
    if not args.board_root.is_dir():
        raise SystemExit(f"perfboard-mcp: no board folder {args.board_root}")
    if args.journal_out is not None and args.journal_out.exists():  # never over a file (D1-T17 review)
        raise SystemExit(f"perfboard-mcp: {args.journal_out} exists; give --journal-out a new file")
    with contextlib.suppress(asyncio.CancelledError, KeyboardInterrupt):
        asyncio.run(serve(args))


if __name__ == "__main__":
    main()
