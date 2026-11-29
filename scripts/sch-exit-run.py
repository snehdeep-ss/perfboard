#!/usr/bin/env python3
"""M8b2-T9: the exit run's own measuring and the review pack (docs/plan/milestones/M8b2-readable-drawing.md,
"Exit checks" 1 to 3 and the row M8b2-T9). scripts/sch-exit-run.sh calls this with its folders. Four steps:

  designs  each of the 3 review designs and the 10 designs of exit check 1's second half, from the design
           folders scripts/sch-readability.sh makes (with --unnamed, Q99), drawn twice by the worker in two new
           processes: `run new` with its transactions alone (the step-by-step drawing), and `run new` with its
           transactions and then one {"layout": {}} (every sheet laid out again: the tidy sheet), each with
           --check-overlaps, a journal and a saved copy. The worker's `readability` measures both saved copies
           with Q98's list (the design folder's signal-nets.txt) and --overlaps. Then, from the files only:
             - check 1: the 15 checks of the review designs, each R by T2.2's rule (the bar, or no worse than
               the engineer's own sheet, by whole numbers), the engineer's counts from the `reference` step's
               summary.json (the worker's counts of the engineers' sheets; the beacon-like design is nRF54L15
               and nPM1300 added); the second half's 50 pairs by the same rule (a design with any refusal
               counts its 5 pairs as misses; a pair with no value is "not judged" and listed); the KiCad-free
               runner's counts (layout.jsonl) against the worker's from the tidy copy, page by page;
             - check 2's part from the runs: refusals by code, H1 pairs (the answers' `overlaps` and
               `readability --overlaps` on both copies);
             - check 3's part from the runs: every accepted answer is a proved one (the session proves each
               transaction and re-layout before it stays).
  pack     the review pack's pictures: KiCad's plotter (`kicad-cli sch export png --dpi N`, the pinned build,
           one DPI for every picture, so one scale) on the 3 review designs' tidy copies, step-by-step copies
           and the engineers' own projects (the copies `prepare` made), each page with parts kept.
  index    the pack's index.html (plain HTML, no outside script or font): each pair side by side at one
           scale with its names and score table, the step-by-step pictures, and the pictures of the fair
           200-run's moved labels (a folder of SVG files made on the laptop, if given).
  quiet    exit check 6's same-bytes part: each review design drawn by `run new` (transactions, one re-layout,
           an undo to before it, an undo to it again) in process A alone and in process B beside 8 busy
           loops (the shell script starts them), then `replay` of A's journal in process C: the same journal
           and the same saved files, byte for byte; and the undo across the re-layout exact (A's files equal
           a run that ends at the re-layout; a run that ends with an undo to before it equals the plain one).

Each step writes summary.md and summary.json into its output folder. Exit 0 when every step ran (designs:
every run and measure was made, whatever the checks found: the lead judges); 1 when a run or a measure could
not be made; 2 on a bad command line.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # the steps' modules beside this file (run with -I)
from sch_exit_designs import cmd_designs, cmd_quiet
from sch_exit_pack import cmd_index, cmd_pack


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="step", required=True)
    d = sub.add_parser("designs")
    d.add_argument("--work", required=True)
    d.add_argument("--worker", type=Path, required=True)
    d.add_argument("--layout", required=True)
    d.add_argument("--reference", required=True)
    d.add_argument("--out", required=True)
    d.set_defaults(run=cmd_designs)
    p = sub.add_parser("pack")
    p.add_argument("--work", required=True)
    p.add_argument("--runs", required=True)
    p.add_argument("--kicad-cli", required=True)
    p.add_argument("--dpi", type=int, default=150)
    p.add_argument("--out", required=True)
    p.set_defaults(run=cmd_pack)
    i = sub.add_parser("index")
    i.add_argument("--pack", required=True)
    i.add_argument("--label", required=True)
    i.add_argument("--moves")
    i.add_argument("--scale", type=float, default=0.5)
    i.set_defaults(run=cmd_index)
    q = sub.add_parser("quiet")
    q.add_argument("--work", required=True)
    q.add_argument("--worker", type=Path, required=True)
    q.add_argument("--tag", choices=("A", "B"), required=True)
    q.add_argument("--out", required=True)
    q.set_defaults(run=cmd_quiet)
    args = parser.parse_args()
    return int(args.run(args))


if __name__ == "__main__":
    sys.exit(main())
