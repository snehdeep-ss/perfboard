#!/usr/bin/env python3
"""The edits an AI made in a saved head-to-head run, as request lines (M5-T11, exit check 7).

Reads a run's journal (build/head-to-head/<series>/<run>/journal.jsonl, saved by the MCP adapter after each
change) and prints its edits as `perfboard-engine run` request lines: each APPLY as an `apply` with the ops
the AI sent, each UNDO as an `undo` to the revision the AI went back to. These are the AI's own ops, not a
replay: the journals' file version has moved since, so old journals no longer replay.
`perfboard-scoped-drc-check --recorded FILE --start START` makes them again one by one and judges each
(scripts/scoped-drc-check.sh ai-runs).

Revisions in the undo lines are the AI session's own (0: the board it was given); the check program maps
them onto its session. Only runs of placement edits can be written: a run with a route (ROUTE entries, the
full arm) or a placement job is refused, since the check program can't make those again as the AI did.

Usage: scripts/ai-run-edits.py <journal.jsonl> <board stem> <start requests> > <name>.jsonl
       (the files live in tests/integration/kernel/ai-runs/)
"""

import json
import sys


def main() -> int:
    if len(sys.argv) != 4:
        print("\n".join(__doc__.strip().splitlines()[-2:]), file=sys.stderr)
        return 1
    path, board, start = sys.argv[1:]
    with open(path) as file:
        journal = json.load(file)["journal"]
    lines = [
        "# M5-T11 (exit check 7): the edits an AI made in a saved head-to-head run, for",
        "# perfboard-scoped-drc-check --recorded (scripts/scoped-drc-check.sh ai-runs). Made by",
        f"# scripts/ai-run-edits.py from {path}.",
        f"# board: {board}",
        f"# start: {start}",
        "# The undo lines' revisions are the AI session's own (0: the board it was given).",
    ]
    for entry in journal["entries"]:
        kind = entry["kind"]
        if kind == "APPLY":
            ops = [step["op"] for step in entry["ops"]]
            lines.append(
                json.dumps({"apply": {"intent": entry["intent"], "ops": ops}}, separators=(",", ":"))
            )
        elif kind == "UNDO":
            undo = {"to_revision": entry["undone_to_revision"], "intent": entry["intent"]}
            lines.append(json.dumps({"undo": undo}, separators=(",", ":")))
        else:
            print(
                f"ai-run-edits: a {kind} entry (revision {entry['revision']}) can't be made again",
                file=sys.stderr,
            )
            return 1
    print("\n".join(lines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
