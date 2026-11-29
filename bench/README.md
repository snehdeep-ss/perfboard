# bench

Repeatable engine timings. Run with `scripts/bench.sh [boards...]`; results go to
`build/bench/<board>.json`. Change the run counts with `RUNS=50 WARMUP=5 EDITS=2000 EDIT_RUNS=7 API_RUNS=7 scripts/bench.sh`.
The script runs the edits `EDIT_RUNS` times (default 5), each in its own process, and reports the
median of the runs' p50 / p95 / p99 for the edit steps (one run's p99 swings with random spikes); each
run's full summary, every sample included, is kept under `per_run`.
The script exits non-zero if any board fails or its runs find different results, and refuses two
boards with the same file name (their reports would overwrite each other).

## Was the machine quiet? (M5's timing rule, B29)
This laptop is shared, and other sessions run on it. `scripts/timing-rule.py` measures that, and every report carries the result:
`machine` (CPU, threads, kernel), `yardsticks` (the model's one-part score rate on cm5, and a warm full DRC of One-Air-Max, at the
start and the end, and that first run to compare them with) and `quiet` (the load at the start and the end, busy programs
seen, and `disturbed` with the reasons). Quiet means: a 1-minute load of at most 1.0 at the start and the end, no `ninja`, `cc1plus`,
`java`, Freerouting, other benches or `claude -p` running at any moment (a watcher looks every 5 s), and both yardsticks within 10 % of the day's first quiet run of this binary. **A disturbed run can't pass an exit check.** To compare
two builds, use `scripts/upgrade-ab.sh`, never an old number. `scripts/vs-kicad.sh` compares us with `kicad-cli`, each row with a note on what's fair.

## perfboard-bench (the program)
`perfboard-bench <board.kicad_pcb> [--runs N] [--warmup W] [--edits E]` loads the board, computes the
ratsnest and runs a full DRC, all in one process: W warm-up runs (thrown away), then N measured runs
(defaults: N = 20, W = 2). For each step it reports min, median, p95 (the time 95 % of runs beat),
p99, max, mean and every sample.
- Then E one-op edits (default 1,000; 0 skips them), each followed by a one-step undo, through the
  kernel's real `Session` (`EditBench.hpp`): steps `edit_apply_1op` and `edit_undo_1op`. Each edit moves
  one unlocked footprint 1 mm to the right (footprints in ID order, round and round, after one warm-up
  pass over all of them). The time is the whole call: plan, KiCad commit, ratsnest, metrics, journal.
  `model_sync_1op` (M4-T6): the model sync inside each of those edits and undos, by its own timer
  (`ApplyResult::modelSyncMs`; two samples per edit), so it is not lost in the edit's noise.
  The `edits` block says what was edited and checks it: every edit committed, every undo back to the
  loaded board's metrics with no net left changed (`problems` must be 0), the board's fingerprint
  the loaded one at the end, and a `results_digest` that must be the same in every run of the same build.
- `perfboard-bench <board.kicad_pcb> --model` (M4-T9, `ModelBench.hpp`) instead measures our board model, in
  one thread: the time to build it from the loaded board, its size (`search_bytes`: the search arrays;
  `total_bytes`: everything), one-part scores per second (`model::Scorer::MoveChange` for 4,096 seeded moves of
  up to 1 mm), accepted moves per second (a try kept, as the search makes it: `MoveChange`, then `ApplyMove`
  for the same move, which reuses the try's work; D1-T4) and whole candidates per second (`ScoreCandidate`, 16
  seeded placements), each the median of 5 repeats of about 50 ms, a `scores_digest` that must be the same in
  every run, `scorer_bytes` (what a `Scorer` adds), the outline's rings and edges, and the score terms of the
  board as placed (`as_placed`). `build_ms` includes reading KiCad. `scripts/bench.sh` runs it `MODEL_RUNS`
  times (default 5; 0 skips) and keeps the medians; `scores_identical` must be true or it fails.
- `perfboard-bench <board.kicad_pcb> --render <folder>` (D1-T3, `RenderBench.hpp`) instead draws a fixed set of
  pictures through the Session (the whole board, F.Cu alone and a 10 mm region, each as PNG and SVG, KiCad's own
  page, and D1-T15's `marked.png` / `marked.svg`: the two nets without a zone with the most pads highlighted, DRC
  errors, decoupling pairs and fixed parts marked), 5 times each, writes one copy of each into `<folder>`, and reports each one's size, dpi,
  bytes, a digest and the median time. Exit code 3 if a repeat gave other bytes, the board's fingerprint or its
  folder changed, or the renderer left scratch files. `scripts/render-crosscheck.sh` runs it twice and compares.
- `perfboard-bench <board.kicad_pcb> --global-route` (M7-T10, `GlobalRouteBench.hpp`) instead reads the routing facts
  once (`read_ms`, KiCad's part) and then, 1 warm-up and 5 timed times, builds the global router's grid and plans every
  connection (`solvers::NetTrees`) in one thread: `median_ms` of grid and plan (M7 exit check 6: multichannel 0.5 s,
  One-Air-Max 2 s), the grid, rounds, overflow, unrouted connections, vias, and `same_plan` (every run's plan the first's).
- `perfboard-bench <board.kicad_pcb> --search [--seed S] [--seeds N] [--moves M] [--threads T] [--scramble]
  [--movable-sheet <sheet> | --movable-off-board] [--decoupling] [--gap-um N]` (D1-T6, D1-T7, `SearchBench.hpp`) instead runs the placement
  search (`solvers::PlacementSearch`): N seeds (default 8), T at a time (default 0: all the machine's), from the
  board as placed or from a random start (`--scramble`), M tries per seed (default: the job's); only that sheet's
  parts movable with `--movable-sheet`, only the parts off the board with `--movable-off-board`; with
  `--decoupling` the score pulls each detected decoupling capacitor to its pins, as a placement job does (D1-T10);
  with `--gap-um N` (0 to 10,000) every part keeps that much room from another on its side (D1c-T4; with
  `--requests` the job's `gap_nm`, D1c-T5).
  Reports per seed
  the tries per second, the terms after annealing and after legalising, the cost, what is still illegal (movable,
  and fixed apart), and a digest of the placement (the same seed: the same digest, in any process and with any
  thread count); then the winner and its digest, and the fixed parts with their reasons.
- `perfboard-bench <board.kicad_pcb> --requests [--heap | --scramble] [--move-connectors] [--fixed REF,REF]
  [--edge REF:SIDE]` plus the `--search` job options (D1-T7, `RequestMaker.hpp`) instead prints a request file for
  `perfboard-engine run`: the start (a heap left of the board, or a scramble) as one transaction, then the job as an
  `optimize_placement` line, then the journal. `--move-connectors` gives each connector at the board's edge the edge
  rule it meets as shipped; `--edge` moves one of them to another side. The job files in
  `tests/integration/requests/` were made with it (each says how in its second line).
- The command line is read in `BenchOptions.cpp`; the reports of the modes above in `BenchReports.cpp`.
- `perfboard-bench <board.kicad_pcb> --soak P` (P > 1,000) instead runs P edit + undo pairs and
  reports the heap every 1,000 pairs, twice: `editor` (through `kicad::BoardEditor` only, nothing kept,
  so any growth from pair 1,000 to the end is a leak; M2 exit check 4: at most 1 MB) and `session`
  (through `Session`, whose journal keeps two entries per pair on purpose, so growth there is the
  journal's size).
- Every run must find the same results (counts, DRC by type). If not, the report says
  `"results_identical": false` and the program exits with code 3: the timings aren't comparable.
- Each report also records what was timed, the build type, KiCad's thread count, the commit, the
  KiCad commit, the date and the CPU (the last four are added by `scripts/bench.sh`).
- These are **warm** numbers. Never compare them with `scripts/smoke.sh`, which times a first, cold run.
- Don't bench while something else runs: KiCad's DRC threads run at low priority and slow down first.

## perfboard-api-bench (the program, M3-T11)
`perfboard-api-bench <address> <board.kicad_pcb> [--edits E] [--small S] [--drc D] [--scoped-edits N]` is a gRPC client (it
links **no KiCad**) for a running `perfboard-engine serve`. It opens a session and runs the same edits as
above (PlaceAt 1 mm to the right, then a one-step undo, after one warm-up pass), but as round trips:
`grpc_apply_1op` / `grpc_undo_1op` are the whole call as the client sees it, `server_apply_1op` /
`server_undo_1op` the time inside the engine (`ApplyResult.duration_us`). Then S `GetSessionInfo` round
trips (`small_call`) and D full `RunDrc` calls (`grpc_run_drc`, `server_run_drc`). Defaults: E = 1,000,
S = 1,000, D = 0. The footprints and their places come from the footprint view, so anchors are rounded to
1 µm and the footprints go in refdes order: its `results_digest` differs from `perfboard-bench`'s, but must
be the same in every API run.
- `--soak P --server-pid PID` (P > 1,000) instead runs P edit + undo pairs and reads the server's resident
  memory (`/proc/PID/statm`) and `journal_bytes` every 1,000 pairs. Start the server with
  `--max-journal-entries 0` (P pairs make 2P entries). M3 exit check 4 (user decision, M3-T11): from pair
  1,000 to the end, the server may grow by at most what the same soak grows in one process
  (`perfboard-bench --soak`, its `session` part: the journal's real memory) + 2 MB. `scripts/bench.sh`
  runs both and writes `within_limit`. (`journal_bytes` is only an estimate, about 30 % below the
  journal's real memory: it leaves out the allocator's own overhead.)
- `--scoped-edits N` (M5-T9, M5 exit check 6): after one full `RunDrc` (the findings an edit's check compares
  with) and one warm-up pass over every unlocked footprint, N one-op edits with `checks.scoped_drc`, by turns a
  move 1 mm right, a turn by 90 degrees and a flip, each undone with the check too: `grpc_apply_1op_scoped_drc`
  (the round trip), `server_apply_1op_scoped_drc` (`ApplyResult.duration_us`) and `server_scoped_check_1op` (the
  check alone, its report's `duration_us`). Every edit must commit and carry a check with a base.
- `scripts/bench.sh` runs it `API_RUNS` times (default 5; a fresh server each time) and stores the median of
  the runs' p50 / p95 / p99 under `api_steps`; `SOAK=P` adds the soak (`build/bench/<board>.soak.json`);
  `SCOPED_EDITS=N` adds the scoped edits and 5 warm full `RunDrc` calls, and prints their ratio.

## perfboard-scoped-drc-check (the program, M5-T7b)
`perfboard-scoped-drc-check <board.kicad_pcb> [--edits N] [--five-part-edits N] [--undos N] [--refills R] [--hostile-edits H]
[--chain-edits N] [--speed-edits N] [--pools 1,2,4] [--seed S] [--speed-only] [--recorded FILE [--start FILE]]
[--save-copy FILE]` judges the scoped DRC (`Session::RunScopedDrc`, ADR-0019) by the full DRC on
one board, and times it. It reads the board only through the `Session`, and judges with the kernel tests' own oracle
(`tests/integration/kernel/ScopedDrcOracle.*`: the seeded edits; `ScopedDrcJudge.*`: the comparison), so the test and the
program can't judge differently. `ScopedDrcTally.*` adds the judgements up for the report; `ScopedDrcCheckOptions.*` reads
the command line. Three passes:
- **Judged** (default 100 one-op edits and 10 five-part edits, spread over the run; seed S). First the planted edits:
  each part that carries a board edge (up to 2; `Session::GetEdgePartIdsConst`) is moved once and that move undone, so
  the board-edge rule (an edit that moves a board edge leaves the six outline types not checked) is judged on purpose;
  then each part that carries a keepout (up to 2; `Session::GetKeepoutPartIdsConst`, M5-T8a) the same way, so the place
  view (every item under the keepout's old and new place judged again, the answer's `placeScope`) is judged too.
  After each edit a scoped check and a full DRC. (a) The full DRC's findings about the edit equal the scoped answer's,
  every field (the place of the two silk types left out, T3's Q2 a), and every scoped finding outside the edit is in the
  full DRC too (P2); (b) every finding the full DRC says the edit changed, anywhere on the board, is about the edit, of
  a type the scoped answer lists as not checked, or names a pour, else it is a **miss**; `unconnected_items` as counts
  per net (touched nets, every net, and an untouched net's count unchanged), with how many per-net counts were
  compared; (c) the answer's own claims (`AnswerClaims` in `ScopedDrcJudge.hpp`): its board-edge flag equals whether
  the edit moved an edge part, its list of types not checked is the board's first list (plus exactly the six outline
  types on an edge edit), and it has no finding of a type it lists as not checked. An empty pass is a problem too:
  an edit not judged, nothing compared, or an edge or keepout part that couldn't be planted. A finding that names an
  item of the answer's place view is about the edit, as one that names a moved part is. Per type: how many were
  compared and changed; on edge edits, how many findings of the outline types the full DRC had and how many changed
  (what the rule left to the full DRC); the edits judged on a place view, how many items those named, and what share
  of the board's tracks, parts and drawings their pair checks saw (counts, no timing).
  Since M5-T9: `--undos N` (default 20) of the one-op edits are undos of the last edit, spread over the run; every
  edit is made through `Apply` or `Undo` with `checks.scopedDrc` after a full DRC at the start, so the answer judged
  is the one an AI gets; (d) its new, changed and resolved findings and the findings kept after it (`FindingSet`) are
  judged by the full DRCs before and after the edit, made without renewing them (`KeptFindingsJudge.*` in
  `tests/integration/kernel`: no drift, the sum, the lists, the per-net unconnected changes; `KeptTally` in
  `ScopedDrcExtraPasses.*`); (e) RunDrc by items (B499, `PartsPass` there): about 20 seeded parts, every edge and
  keepout part and one refdes several parts share, each named by refdes, checked at load and after each jump, flip
  and planted edit and judged with `JudgeScoped`, every finding naming a part of the scope (or its place view, or
  unconnected on its nets), the board-edge flag right.
  Since M5-T11: (g) `--hostile-edits H` (default 0) hostile edits beside the seeded ones, spread over the run
  (`tests/integration/kernel/HostileEdits.*`: a part onto another, across and past the board edge, into a keepout, a
  pad on a via of another net, an odd angle, a flip at an odd angle, a net-tie part; the planner must accept each
  first, and a kind the board can't have is passed over and counted), each judged and followed by the parts pass;
  per checked type, how many findings about an edit appeared or went away (`appeared_or_gone_by_type`, the "not
  empty" count of exit check 4) and the types checked; the first full DRC's time (B609). (h) `--recorded FILE`
  judges an AI's recorded edits in place of the seeded ones (request lines, `apply` and `undo` with the AI session's
  own revisions), after `--start FILE`'s requests applied unchecked; an edit the planner now refuses is counted and
  left out. `--save-copy FILE` saves the board after the pass's last edit (`Session::SaveCopy`), for kicad-cli.
  `--speed-only` skips this pass.
- **Speed** (default 0 edits; seed S + 1): for each pool size (KiCad's thread pool for the scoped check,
  `SessionOptions::scopedDrcThreads`) a new session, the judged pass's edits made unchecked, then the same edits; p50 /
  p99 of the `Apply`, the whole scoped call, its parts (select, caches, providers) and both together; the first 10
  edits of each size untimed. The answers must be the same at every size.
- **Chain** (default 60; seed S + 2): a new session on the board as loaded, scoped checks one after another, every 5th
  judged as in (a), every answer's claims checked as in (c); the fingerprint and the unrouted list must not change
  around any check.

It prints JSON; `problems` counts everything that must be 0, and the exit code is 3 when it isn't. Run it through
`scripts/scoped-drc-check.sh judged <set>` (counts, any machine; `incremental <set>` the same without the chain) or `speed <set>` (inside `scripts/timing-rule.py`, so
it needs the machine quiet; exit code 4 when the timing rule says disturbed); `six` is T3's six boards, `stress`
vme-wren and Jetson, `rules` the two small boards with rule files (custom-rules, layer-rules; M5-T8a), `all` every
core, extended, rules and stress board. M5-T11 adds `proof`, `ai-runs` and `--mutate` (`docs/build.md`). Output in
`build/scoped-drc-check/<label>/` (`table.md`, `summary.json`, a JSON and a log per board).

The M5-T3 spike (`perfboard-drc-spike`) it replaces is gone; its saved evidence stays in `build/spike-t3/`.

## perfboard_bench (the library)
- **Namespace:** `perfboard::bench`; **CMake target:** `perfboard_bench` (static library)
- **May depend on:** `perfboard_core` only. No KiCad, so it is unit-tested on its own
  (`tests/unit/bench`).
- **Include as:** `#include "TimingStats.hpp"` (this folder is its include root)
- **Main type:** `TimingStats.hpp`: `Summarize()` turns samples into a `TimingSummary`. p95 uses the
  "nearest rank" method: below 20 samples it is simply the slowest one.
