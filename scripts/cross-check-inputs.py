#!/usr/bin/env python3
"""Makes the input file of LoomCrossCheckTraceTest (M7b-T7's check run; the test's header says how it is
used).

  scripts/cross-check-inputs.py <board.kicad_pcb> <run-output.jsonl>   >> tracks.txt
      The last route's tracks from a `perfboard-engine run` output (its journal line): "board <path>", then
      "track <segment|via> <net> <layer> <end layer> <sx> <sy> <ex> <ey> <width> <drill>" (layers by name).

The board is the one the route ran on: a placed board is saved with `perfboard-engine run <board>
<placement requests> --save-copy build/<name>.kicad_pcb`. Net names may not hold spaces (none of ours do).
Its "pieces" mode went in M7b-T8: it read Loom 1.0's trace lines of paths that collided, which no longer
exist.
"""

import json
import sys


def tracks(board: str, output: str) -> None:
    journal = None
    for line in open(output, encoding="utf-8"):
        entry = json.loads(line)
        if "journal" in entry:
            journal = entry["journal"]
    if journal is None:
        sys.exit("no journal line in " + output)
    route = [entry for entry in journal["entries"] if entry.get("kind") == "ROUTE"][-1]
    print("board", board)
    for track in route["tracks"]:
        if track["kind"] == "arc":
            sys.exit("an arc: Loom draws none, and the test reads none")
        layer = track["layer"]
        start = track["start"]
        end = track.get("end", start)
        print("track", track["kind"], track["net"], layer, track.get("end_layer", layer), start[0], start[1],
              end[0], end[1], track["width"], track.get("drill", 0))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    tracks(sys.argv[1], sys.argv[2])
