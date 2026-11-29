"""D1's demo (D1-T18): `scripts/d1-cycle.sh <board> [runs]` and `scripts/d1-demo.sh`.

cycle <board> [runs] [--router loom|freerouting]
                       one cycle (or several, each in a fresh engine) over gRPC: one JSON line per run (its
                       time, every step's time, the machine's load), then the median (exit check 14).
                       Boards: multichannel, one-air-max. The router: Loom, the engine's default since
                       M7b-T16; D1's page used Freerouting.
demo                   everything: the three rows per board, the timed cycles, the saved boards and their
                       kicad-cli check, results.json and the page in docs/demo/d1/ (exit checks 13, 14, 20);
                       the pictures are kept in build/demo/d1/pictures/
page                   the page again from docs/demo/d1/results.json and the kept pictures (no engine)
"""

from __future__ import annotations

import argparse
import asyncio
import json
import sys

from d1demo import demo, page
from d1demo.boards import BOARDS


def _print_run(record: dict[str, object]) -> None:
    print(json.dumps(record), flush=True)


def _cycles(parser: argparse.ArgumentParser, rest: list[str], router: str) -> None:
    if not rest or rest[0] not in BOARDS:
        parser.error(f"cycle <board> [runs]: a board is one of {', '.join(BOARDS)}")
    runs = rest[1] if len(rest) > 1 else "1"
    if not runs.isdigit() or int(runs) < 1:
        parser.error(f"cycle <board> [runs]: runs is a whole number from 1, not {runs!r}")
    timing = asyncio.run(demo.timed_cycles(BOARDS[rest[0]], int(runs), _print_run, router))
    print(f"median of {runs}: {timing['median_s']:.2f} s", flush=True)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="d1-demo", description=__doc__)
    parser.add_argument("command", choices=("cycle", "demo", "page"))
    parser.add_argument("rest", nargs="*")
    parser.add_argument("--router", choices=("loom", "freerouting"), default="loom", help="cycle only")
    args = parser.parse_args(argv)
    if args.command == "cycle":
        _cycles(parser, args.rest, args.router)
        return 0
    if args.command == "demo":
        results, pictures = asyncio.run(demo.run_demo())
        demo.PAGE_DIR.mkdir(parents=True, exist_ok=True)
        (demo.PAGE_DIR / "results.json").write_text(json.dumps(results, indent=1) + "\n")
        demo.keep_pictures(pictures)
    else:
        results = json.loads((demo.PAGE_DIR / "results.json").read_text())
        try:
            pictures = demo.kept_pictures([name for name, _ in page.PICTURES])
        except demo.MissingPicturesError as error:
            print(f"d1-demo page: {error}", file=sys.stderr)
            return 1
    written = page.write(results, pictures, demo.PAGE_DIR, demo.BUILD_DIR)
    print(f"page: {written} ({written.stat().st_size / 1e6:.2f} MB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
