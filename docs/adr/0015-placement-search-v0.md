# ADR-0015: Placement search v0: search in our model, commit only the winner
- Status: accepted (2026-10-24, D1-T11, D1a's close-out); proposed 2026-10-23 (D1-T7); amended 2026-11-03
  (D1c: point 9, room between parts)
- Date: 2026-10-23

## Context
D1 must place a real board well in seconds (D1 exit checks 3–6): every part legal, short wires, the engineer's
rules kept ("this connector on that edge", user 2026-10-22), and the same answer every time. The placement spike
(2026-10-21) showed that a simple search over our board model (ADR-0014) already beats the engineers' wirelength
by about a third, but it used the clock as its budget, re-scored the whole board on every move and ignored legality.
D1-T4 to D1-T7 turned it into the engine's first solver.

## Decision
1. **Search in the model, change the board once.** The search (`src/perfboard/solvers`) works only on
   `model::Board` and `model::Scorer` (no KiCad, no files, no network). `Session::OptimizePlacement` runs it on the
   Session's model and applies the winner as ONE normal transaction of `PlaceAt` ops
   (`kernel::MakePlacementTransaction`) through `Apply`: one journal entry, locks, range checks, undo and the
   fingerprint as for any edit. Replay applies the ops again; it never runs the search again.
2. **One seed = annealing, then a legaliser.** Simulated annealing (shifts on a 0.05 mm grid with a shrinking
   radius, ±90° turns, side changes only if asked) over the scorer's terms, with weights that grow through the run
   (overlaps and rules soft early, firm late; placement areas firm from the start). Then a deterministic legaliser
   moves each part that still breaks a rule to the cheapest legal spot on the first ring of a spiral that has one.
3. **Repeatable by construction.** The budget is a number of tries, never the clock (the clock is only a safety
   stop, and a stopped run says `repeatable: false`). Our own random numbers (SplitMix64 to seed, xoshiro256** to
   draw, our own draws), `exp` from a table built once, no standard-library distributions. Seed i of a job is the
   (i + 1)-th number SplitMix64 gives from the job's seed.
4. **Many seeds, one winner, any thread count.** `solvers::PlacementSearch` runs the seeds on as many threads as
   asked, each with its own scorer and placement copy; the board is shared and only read. The winner is the legal
   seed with the lowest cost, ties to the lowest seed index, so the journal is the same with 1 or 8 threads.
5. **Legal means the moved parts break no rule.** Each movable part: no courtyard overlap, wholly on the board,
   inside its placement areas, in no "no footprints" keepout, its edge rule met. Fixed parts that already break a
   rule are reported apart (`illegal_fixed_parts`): the search can't move them. A winner that is not legal is never
   committed: `PLACEMENT_NOT_LEGAL`, naming the parts.
6. **What stays put is explained.** Locked parts, parts without pads, parts with Edge.Cuts lines and parts at angles
   off the 0.1° grid never move; connectors, mounting holes, test points and keepout owners stay unless the job says
   (library-ID words and refdes letters: heuristics). Every fixed part comes back with its reason, so the AI can
   correct the job (`movable`, `fixed`, `move_connectors`, an edge rule).
7. **Bad jobs are answered, not crashed on.** Part names go through the planner's own lookup (`UNKNOWN_REF`,
   `AMBIGUOUS_REF`, `REF_KIND_NOT_ALLOWED`); numbers and rules that can't hold come back as `INVALID_JOB` with the
   problem named; the branch and revision are checked before any search (`STALE_REVISION`).
8. **Decoupling capacitors sit at their pins** (D1-T10). The score adds the lengths of pad pairs: each detected
   decoupling capacitor's power pad to its IC power pin and its ground pad to the IC ground pin (`analysis`'s pairs
   from the board as opened, guesses left out; weight `decap_distance`, 2 per mm, chosen on One-Air-Max). The AI can
   give its own pairs instead (`decoupling_pairs`). It is a length proxy; the real loop area is M5's.
9. **Amended (D1c, 2026-11-03): room between parts, when the job asks.** A job may keep a gap between parts for
   tracks and vias (`PlacementJob.gap_nm` for every part, moved or fixed, and `part_gaps` for some parts' own; 0 to
   10 mm). It is a hard rule like a courtyard overlap: in the overlap test only, each courtyard box grows by half
   its own part's gap (rounded down), so two parts on one side must stay apart by more than half of one gap plus
   half of the other;
   the outline, placement areas, keepouts, edge rules and holes keep the true box (`model::Scorer`, D1c-T4). The
   report counts the pairs that meet only through the gaps (`gap_pairs`) and names the illegal parts whose only
   broken rule is the gap (`gap_only_parts`, D1c-T5); fixed parts already closer than the gap show there and are
   never moved. **The engine's default stays 0**, so every job without a gap places exactly as before. The demo
   passes 1 mm (with it One-Air-Max routes 1 connection more than the engineer's placement under the same
   Freerouting, median of 3 seeds, D1c-T3 and T5); the MCP adapter's `place_parts` passes none unless the AI asks
   (D1c decision 9: on the whole multichannel board 1 mm routed worse). A default for every board waits for more
   boards and a softer gap (BACKLOG B200, M6).

## Consequences
- D1-T7 numbers (8 seeds on 8 threads, the default budget of 20,000 tries per movable part): One-Air-Max from a heap
  left of the board, connectors on the engineer's edges, 191 parts moved: HPWL 2,130.9 mm (−36 % against the
  engineer's 3,306.5 mm) in 7.6 s; cm5 from a scramble −34 % in 3.0 s; KiCad's unfinished multichannel demo finished
  4 % below KiCad's own finished board in 0.4 s; ecc83 238.5 mm (engineer 243 mm). The same journal from two
  processes and with 1 or 8 threads.
- Repeatable only within one build: another compiler or machine may round a double differently (BACKLOG B92).
- Parts are boxes, not shapes; edges on curves and round courtyards are rough (B130). The legaliser moves one part
  at a time and can't make room for a big part (B125). Part kinds and keepout owners are guesses (B127).
- The search is CPU-bound: about 0.5 M tries per second per thread on One-Air-Max with 8 threads on 4 cores. Faster
  search (an in-place overlap grid, B120) and better moves (swaps, groups, B89, B90) are M6.
- The proto's `OptimizePlacement` (D1-T8) streams progress and reports the same placement report; the command line's
  `optimize_placement` request uses the proto's names already.
- At D1a's close (D1-T11, the decoupling term on): One-Air-Max from the heap 2,106.2 mm (−36 % against the
  engineer's) with a median decoupling loop of 4.1 mm (the engineer's 7.2 mm), 8 of 8 seeds legal, in about 8 s;
  cm5 1,825.0 mm; multichannel 1,992.6 mm; ecc83 238.5 mm. The term costs about 1 % of search speed. The weight
  was chosen on one job (BACKLOG B140), and the pairs the AI gives replace the detected ones rather than adding to
  them (B141).
- At D1c's close (point 9): with a 1 mm gap One-Air-Max's placement wires about 40 % longer than without it (HPWL
  3,316–3,413 mm over job seeds 1–3, about level with the engineer's 3,306.5 mm); under Freerouting it uses 16–25 %
  more track and 227–247 vias (the engineer's placement 130), keeps the decoupling median at 6.1–6.6 mm (≤ the engineer's 7.2 mm), and leaves 2 / 8 / 15
  connections unrouted against the engineer's placement's 9: the bar by exactly 1. Only 3 to 6 of 8 search seeds end
  legal: a hard gap brings a full job near its limit. Search speed with the gap: 0.770 M tries/s on one thread
  (0.826 without). A route-and-check step after the route was tried and dropped (D1c-T6); room has to come from
  the score (a congestion map, B88, M6).
