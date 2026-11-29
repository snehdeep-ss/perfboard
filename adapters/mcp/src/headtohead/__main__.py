"""The head-to-head runner (D1-T17): `scripts/head-to-head.sh <command> [series]`.

  start                 make both start boards (once) and print their scores
  pilot [series]        run 1 of each board and arm (4 runs), scored; then the cost, and the estimate for
                        the other runs
  rest [series]         runs 2 and 3 of each board and arm (8 runs), scored
  one <board> <arm> <n> [series]   one run, scored
  playbook [series] [pairs] [board]   SK-T10: a board (default multichannel) with and without the layout
                        playbook, a pair at a time (default 3 pairs); skips what is made, so run it again
                        for the rest
  score [series]        score every run of the series that has no score yet
  table [series]        results.json and table.md, made again from the series' saved files

A series is a folder under build/head-to-head/ (default: today's date). Runs go one at a time: each uses the
whole machine (the engine's search and Freerouting), and the user's plan limits apply: a run Claude Code
refuses (a limit reached) stops the series with its reason (B176). Run `pilot` or `rest` again later: it skips
the runs already made and goes on from the refused one.
"""

from __future__ import annotations

import argparse
import dataclasses
import datetime
import json
import sys
from pathlib import Path

from headtohead import runs, settings, table


def _run_and_score(
    series: str, board: settings.Board, arm: str, number: int, skip_made: bool = False
) -> None:
    if skip_made and runs.run_folder(series, board, arm, number).exists():
        print(f"{board.key}-{arm}-{number}: already made, skipped", flush=True)
        return
    folder = runs.run_claude(series, board, arm, number)
    facts = json.loads((folder / "run.json").read_text())
    print(
        f"{folder.name}: {table.ended(facts)}, {facts['wall_s'] / 60:.1f} min, cost {facts['cost_usd']}",
        flush=True,
    )
    if facts["other_tools"]:
        print(f"  WARNING: tools other than perfboard's were called: {facts['other_tools']}", flush=True)
    _score(folder, board)


def _score(folder: Path, board: settings.Board) -> None:
    """The run judged; a run that can't be stays unscored and says why (score-error.txt), and the rest go
    on."""
    try:
        runs.score_run(folder, board)
        print(f"  scored {folder.name}", flush=True)
    except Exception as error:
        (folder / "score-error.txt").write_text(f"{error}\n")
        print(f"  {folder.name} not scored: {error}", flush=True)


def _playbook_pairs(series: str, pairs: int, board_key: str) -> None:
    """SK-T10: `pairs` pairs of runs on one board, one at a time. Which arm goes first alternates, so prompt
    caching between runs favours neither."""
    board = dataclasses.replace(
        settings.BOARDS[board_key], budget_usd=settings.PLAYBOOK_RUN_BUDGET_USD[board_key]
    )
    for number in range(1, pairs + 1):
        arms = settings.PLAYBOOK_ARMS if number % 2 == 0 else tuple(reversed(settings.PLAYBOOK_ARMS))
        for arm in arms:
            _run_and_score(series, board, arm, number, skip_made=True)


def _cost_note(series: str) -> str:
    rows = table.collect(runs.OUT / series)
    pilots = [row for row in rows if row["run"] == 1]
    costs = {f"{row['board']} {row['arm']}": row.get("cost_usd") for row in pilots}
    known = [cost for cost in costs.values() if cost is not None]
    lines = [
        f"pilot runs: {', '.join(f'{name} ${cost:.2f}' for name, cost in costs.items() if cost is not None)}"
    ]
    if len(known) == len(costs) and known:
        each = sum(known)
        lines.append(f"pilot total ${each:.2f}; the other {2 * len(costs)} runs: about ${2 * each:.2f}")
    else:
        lines.append("some pilot runs have no cost (stopped from outside): no estimate")
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    try:
        return _main(argv)
    except runs.RunRefusedError as refused:
        print(f"stopped: {refused}", flush=True)
        return 3  # (2 is argparse's own: a wrong command line)


def _main(argv: list[str] | None) -> int:
    parser = argparse.ArgumentParser(prog="head-to-head", description=__doc__)
    parser.add_argument("command", choices=("start", "pilot", "rest", "one", "playbook", "score", "table"))
    parser.add_argument("rest", nargs="*")
    args = parser.parse_args(argv)
    today = datetime.date.today().isoformat()

    if args.command == "start":
        for board in settings.BOARDS.values():
            start = runs.start_board(board)
            score = json.loads((start.parent / "start-score.json").read_text())
            print(
                f"{board.key}: {start} (HPWL {score['hpwl_nm'] / 1e6:.1f} mm, "
                f"outside {score['parts_outside']})"
            )
        return 0
    if args.command == "one":
        if (
            len(args.rest) not in (3, 4)
            or args.rest[0] not in settings.BOARDS
            or args.rest[1] not in settings.ALL_ARMS
        ):
            parser.error("one <board> <arm> <n> [series]")
        series = args.rest[3] if len(args.rest) == 4 else today
        _run_and_score(series, settings.BOARDS[args.rest[0]], args.rest[1], int(args.rest[2]))
        return 0

    series = args.rest[0] if args.rest else today
    if args.command == "playbook":
        board_key = args.rest[2] if len(args.rest) > 2 else settings.PLAYBOOK_BOARD
        if board_key not in settings.PLAYBOOK_RUN_BUDGET_USD:
            parser.error(f"playbook [series] [pairs] [board]: no board '{board_key}'")
        pairs = int(args.rest[1]) if len(args.rest) > 1 else settings.RUNS_PER_ARM
        _playbook_pairs(series, pairs, board_key)
        print(table.write(runs.OUT / series))
    elif args.command == "pilot":
        for board in settings.BOARDS.values():
            for arm in settings.ARMS:
                _run_and_score(series, board, arm, 1, skip_made=True)
        print(table.write(runs.OUT / series))
        print(_cost_note(series))
    elif args.command == "rest":
        for number in range(2, settings.RUNS_PER_ARM + 1):
            for board in settings.BOARDS.values():
                arms = settings.ARMS if number % 2 == 0 else tuple(reversed(settings.ARMS))
                for arm in arms:
                    _run_and_score(series, board, arm, number, skip_made=True)
        print(table.write(runs.OUT / series))
    elif args.command == "score":
        for folder in sorted((runs.OUT / series).iterdir()):
            if (folder / "run.json").is_file() and not (folder / "score.json").is_file():
                facts = json.loads((folder / "run.json").read_text())
                _score(folder, settings.BOARDS[facts["board"]])
    else:
        print(table.write(runs.OUT / series))
    return 0


if __name__ == "__main__":
    sys.exit(main())
