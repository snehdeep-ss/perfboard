# ADR-0011: Headless board edits through KiCad's own BOARD_COMMIT, with no patch
- Status: accepted (2026-10-12, M2-T5: `kicad::BoardEditor` follows every rule below; proposed by the M2-T1 spike)
- Date: 2026-10-12

## Context
CLAUDE.md says the board changes only through commits (`BOARD_COMMIT`), because connectivity, caches
and undo depend on it. The KiCad review (`docs/design/kicad-core-review.md` B3, written against a
different KiCad commit) expected that `BOARD_COMMIT` needs a GUI, and planned a
`HEADLESS_BOARD_COMMIT` patch. In our pinned KiCad (`365e21af`) every view use in `Push()` is
null-checked and a missing frame is allowed, and KiCad's own headless API and tests already build
commits from a `TOOL_MANAGER` with no view and no frame (`pcbnew/api/headless_pcb_context.cpp:49-55`,
which does pass the pcbnew settings; `qa/tests/pcbnew/test_board_commit.cpp:123-140`). The M2-T1 spike (`perfboard-spike commit`) measured it. The spike code was deleted in M2-T11; it is still in git history (last in commit `4075458`).

## Decision
Edit boards headless with KiCad's unchanged `BOARD_COMMIT`, set up exactly like this:
1. **A bare `TOOL_MANAGER`:** `SetEnvironment(board, nullptr, nullptr, nullptr, nullptr)`: a model, but
   no view, no view controls, no settings, no frame and no tools. (KiCad's headless context passes its
   settings here; with no tools registered nothing reads them.)
2. **`BOARD_COMMIT(&toolManager, /* aIsBoardEditor */ true, false)`**: only in board-editor mode does
   `Push()` update the ratsnest (`board_commit.cpp:660`).
3. **`Push(…, SKIP_UNDO | SKIP_TEARDROPS)`, always.** Without `SKIP_UNDO` the "before" copies go into an
   undo list that only a GUI frame takes, and leak (`board_commit.cpp:447-453, 590-595, 766-775`;
   `~PICKED_ITEMS_LIST()` is empty). Our own journal keeps undo data (ADR-0012, M2-T2).
   `SKIP_TEARDROPS` is provisional until M2-T2 measures teardrops on RoyalBlue54L.
4. **Drain the tool event queue after every commit:**
   `toolManager.ProcessEvent(TOOL_EVENT(TC_MESSAGE, TA_MODEL_CHANGE, AS_GLOBAL))`. Every `Push()` posts
   an event (`board_commit.cpp:777`) and headless nothing else empties the queue. With no tools
   registered, `ProcessEvent` does nothing else (checked: `tool_manager.cpp:1071-1095, 1193-1255`).
   If a tool is ever registered (e.g. a zone filler tool), drain with a neutral event instead, or
   that tool sees every model change twice.
5. **Register the board editor's settings at start-up** (`HeadlessProgram`, as `pcbnew/pcbnew.cpp:759-770`
   does). `Push()` asks for `PCBNEW_SETTINGS` (`board_commit.cpp:702`); unregistered, KiCad asserts
   and prints a call stack on **every** commit. They live in the engine's own config folder.

**Exception to CODING_STANDARD S-14** ("no `TOOL_MANAGER`"): one bare `TOOL_MANAGER` with no view, no
frame and no tools, used only inside `src/perfboard/kicad`: `BoardEditor.cpp` (the M2 spikes also used one,
until M2-T11 deleted them).

## Evidence (M2-T1, Release, i5-9300H WSL2, 2026-10-12)
Commit = stage the change + `Push()` + drain; moving footprints +1 mm and back, round-robin.
| Board | 1 footprint p50 / p99 | 10 footprints p50 / p99 | 100 footprints p50 / p99 |
|---|---|---|---|
| ecc83 (15 parts) | 0.35 / 1.9 ms | 2.1 / 3.5 ms | 2.9 / 6.5 ms (all 15) |
| One-Air-Max (4 layers, 210 parts) | 2.7 / 5.0 ms | 5.3 / 13.8 ms | 14.7 / 28.4 ms |
| cm5_minima (6 layers, 112 parts) | 2.7 / 6.5 ms | 5.6 / 15.4 ms | 24.2 / 43.9 ms |

Memory: heap growth per 10,000 commits (glibc heap in use; RSS agrees):
| Variant | cm5_minima | ecc83 (100,000 commits) |
|---|---|---|
| (a) keep undo data, no drain (like KiCad's own API, `api_handler_editor.cpp:174`, which passes no flags; the spike still passed `SKIP_TEARDROPS`) | **385 MB** | **394 MB** (3.9 GB in total) |
| (b) `SKIP_UNDO`, no drain | 2.5 MB | 2.4 MB (the event queue, about 240 bytes per commit) |
| **(c1) `SKIP_UNDO` + `ProcessEvent` drain (chosen)** | **0.06 MB** | **0.00 MB** |
| (c2) `SKIP_UNDO` + a new `TOOL_MANAGER` per commit | 0.05 MB | 0.00 MB, but slower (p50 0.47 vs 0.34 ms, and that leaves out making the tool manager, which was not timed; not an interleaved A/B run) |

Other results:
- **Push really updates connectivity, and moving back restores it exactly.** In 1,000-commit runs, the
  forward move changed the unrouted count in 360 of 500 cases on One-Air-Max, 238 of 500 on cm5 and
  33 of 500 on ecc83, and every move back restored it (0 mismatches). The soak runs (440,000 commits)
  also ended every round trip at the starting count.
- **The first commit in a process is slow once:** 54 ms on ecc83 and 56 ms on One-Air-Max (about
  110 MB more heap), 3 ms on cm5. KiCad loads its default stroke font the first time it needs a text
  bounding box (`PCB_TEXT::GetBoundingBox` from `BOARD_COMMIT::propagateDamage`); cm5 already paid it
  while loading. One-time per process, not per board. M2-T5 should load the font at start-up so the
  first edit's time and memory are predictable.
- Nothing on stderr once the settings are registered. Before that: 100 asserts in 100 commits, and the
  median commit on ecc83 took **8.6 ms instead of 0.36 ms** (the call-stack printing).
- Registering the settings changed no smoke result (all 4 boards identical apart from timings).

## Consequences
+ No KiCad patch: nothing to rebase when KiCad moves. The review's P0 "HEADLESS_BOARD_COMMIT" is not needed.
+ A one-footprint edit plus ratsnest takes p99 5.0 ms (One-Air-Max) and 6.5 ms (cm5) of the 10 ms
  M2 budget. That budget must also cover metrics and journalling (not measured yet).
− The five rules above are easy to forget; a missed one is silent (a leak, a slow-down or no ratsnest).
  So only `kicad::BoardEditor` (M2-T5) may make commits, and its tests check heap and stderr.
− KiCad's own headless API has the same undo leak; worth reporting upstream (not done yet).
− Zones are never refilled headless (that needs a frame, `board_commit.cpp:276-280`). With no frame
  `staleZones` is null, so `Push()` doesn't even list the zones an edit touched; M2-T3 works that out.
  *M2-T3 result:* refilling by hand works headless (`ZONE_FILLER` + Push with
  `SKIP_CONNECTIVITY | ZONE_FILL_OP` + `BuildConnectivity`), is repeatable and can be undone exactly,
  but takes 0.7–1.0 s per move on our reference boards. So M2 never refills; zone fills stay stale
  after an edit and are reported (see `docs/plan/milestones/M2-safe-edits.md`, M2-T3).
− With `SKIP_UNDO` and no frame, items a commit REMOVES are taken off the board and marked
  `UR_TRANSIENT` but nobody frees them (`board_commit.cpp:579-581`): our code must delete them. The
  soak only moved items, so "memory flat" is proven for moves only.
− One thread: commits and ratsnest updates run on the caller's thread, and `RecalculateRatsnest` uses
  KiCad's thread pool inside. Never commit while DRC runs on the same board.
− New items get random KIIDs (KiCad's item IDs) unless the generator is seeded (`KIID::SeedGenerator`,
  thread-local): matters for exact undo and replay (M2-T2).
