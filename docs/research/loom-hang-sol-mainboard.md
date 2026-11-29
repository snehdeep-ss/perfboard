# Why Loom hung on sol-mainboard (B601, 2026-11-18)

**Question:** every Loom route on the launch board `sol-mainboard` (wntrblm/Sol at `d5dfd10`, 2 layers, 59 parts,
saved by KiCad 5.1) used about 8.6 s of CPU and then waited forever, past its time budget, and `serve` ignored
SIGTERM. Where does it wait, and why?

**Short answer.** Loom had finished drawing. It hung in KiCad's zone fill, which Loom's thermal check calls (a trial
import of the drawing, with the pours refilled). Two of the board's pours, `+5V` and `+12V` on F.Cu, overlap, have
the same priority (2), and were both saved by KiCad 5 with `(tstamp 0)`, so both load with the same ID (all zeros).
KiCad's fill breaks a tie between two zones of the same priority by their IDs (`ZONE::HigherPriority`); with equal
IDs neither goes first, so each zone waits for the other's fill. The fill's wait loop (`run_fill_waves` in
`pcbnew/zone_filler.cpp`) waits until every zone is filled, so it never ends. Nothing in Loom or in this board's
routing is at fault; any refill of this board hangs.

## The evidence

How: on the build machine, no debugger on the host. The engine of `584f45b` (the bar's engine) ran under gdb in a
throwaway rootless Podman container (`ubuntu:24.04`, gdb and the engine's runtime packages installed inside it, the
checkout mounted read-only, `--cap-add SYS_PTRACE`, removed after), stopped with SIGINT after 150 s. A second run on
the host under `strace -f` with `--loom-trace`. Both under `timeout -s KILL`.

**The stack of every thread at the hang** (Release build, symbols present; 17 threads):
- Thread 1 (the board thread), sleeping 20 ms at a time, forever:
  ```
  clock_nanosleep / nanosleep
  ZONE_FILLER::Fill(...)::{lambda run_fill_waves}    <- the "while( remaining > 0 ) sleep 20 ms" loop
  ZONE_FILLER::Fill(std::vector<ZONE*> const&, bool, wxWindow*)
  perfboard::kicad::RefillZones(BOARD&, std::vector<ZONE*> const&, BOARD_COMMIT&)
  perfboard::kicad::BoardEditor::Commit(...)
  perfboard::kicad::BoardEditor::ImportStaged(...)
  perfboard::kicad::BoardEditor::ImportTracks(...)
  perfboard::kernel::StarvedOnTrial(...)              <- Loom's thermal check: the trial import
  perfboard::kernel::MakeStarvedCheck(...)::{lambda}
  perfboard::kernel::RepairStarvedPads(...)
  perfboard::kernel::Session::RouteWithLoom(...)
  perfboard::kernel::Session::Route(...)
  perfboard::kernel::AnswerRequest(...)
  main
  ```
- Threads 2 to 17 (KiCad's thread pool, 16 threads): all idle, `pthread_cond_wait` in
  `BS::thread_pool<1>::worker` (`wchan` futex_do_wait). No fill task is queued or running.
- `strace`: the board thread calls `clock_nanosleep(20 ms)` about 50 times a second (the 29,739 voluntary context
  switches in 10 minutes of the first report); nothing else happens. CPU: 0 after the drawing.
- Loom's trace: the plan, the first pass (4 left), the passes (0 left) and the clean-up (0 left) all ended in
  about 8 s; the last line is the clean-up's `stage` line. So the drawing was done: 162 connections, none left.

**Why the fill waits for ever.** `run_fill_waves` builds a graph: a zone's fill waits for each zone it depends on
(`zone_fill_dependency`: same layer, different net, outlines within reach, and `!aZone->HigherPriority(aOther)`).
A zone with no wait starts at once; when a fill ends it starts the zones that waited only for it. The board thread
then sleeps until all are done. For the `+5V` and `+12V` pours, `HigherPriority` is false both ways (same priority,
same ID: `m_Uuid > aOther->m_Uuid` is false both ways), so each waits for the other: a loop in the graph. Neither is
ever started, the pool stays idle, and `remaining` never reaches 0. KiCad's own cancel does not help: it only skips
work, and the loop still waits for `remaining` to reach 0.

**The board's zones** (from the file): `+5V` F.Cu priority 2 `(tstamp 0)`; `+5V` B.Cu priority 2 `(tstamp 0)`;
`+12V` F.Cu priority 2 `(tstamp 0)`; `GND` F.Cu priority 0 `(tstamp 0)`; `GND` B.Cu `(tstamp 5E166C82)`; a second
`+5V` F.Cu priority 2 `(tstamp 0)`. KiCad reads `0` as a legacy time stamp, and `KIID("0")` is the all-zero ID, so
five zones share it. The `+5V` and `+12V` outlines on F.Cu overlap near (148 to 151, 69 to 72) mm.

**Checks that the cause is the shared ID** (the same engine, each under `timeout -s KILL`):

| Board | Result |
|---|---|
| `tests/boards/zone-twins` (hand-made: two overlapping zones of different nets on F.Cu, priority 2, both `(tstamp 0)`) | hangs: killed at 90 s, 0.00 s of CPU |
| the same with the second zone's `(tstamp 1)` | ends in 0.29 s |
| `sol-mainboard` with its five `(tstamp 0)` zones given distinct time stamps (a copy on the machine) | the route ends in 10.0 s |

## Why the time budget did not stop it

Loom asks its stop check (time budget and cancel) between tries: in the passes, the clean-up and the thermal
repair's rounds. The thermal check's trial import is one call into KiCad, and KiCad's zone fill has no stop of ours
in it: `RefillZones` gives the filler no progress reporter, and even KiCad's own cancel would not end this loop (see
above). So no budget can end a fill that never ends; only a change in KiCad could (B606).

## Why `serve` ignored SIGTERM

`serve` runs the board thread on the main thread: `while (!stopRequested && board.RunOne(100 ms))`. SIGTERM only sets
`stopRequested`; the loop reads it after the running job returns. The route job never returned, so the flag was never
read. (`perfboard-engine run` installs no handler, so SIGTERM ends it: `timeout` did.)

## The fix (our code only, no KiCad patch)

1. **`BoardLoader` (kicad library):** right after the load, each zone with the all-zero ID, or with an ID an
   earlier zone already has, gets a new ID from the same seeded generator, so the same file gives the same IDs in
   every load. The all-zero ID needs a new one too: KiCad reads it as "no item" (`BOARD::ResolveItem`), and our
   saved fills find their zones by ID. A first try that renewed only the second and later twins ended the hang,
   but every sol route then failed in its import with `INTERNAL: the record's saved fills name a zone that is not here
   (00000000-0000-0000-0000-000000000000)`. A board whose zones all have their own ID is not changed and draws
   nothing from the generator: no test board has a zone with a shared or all-zero ID, so their routes cannot
   change (the hash proof below).
   On a board that has such zones the **load fingerprint changes**: `Session.cpp` hashes the loaded board's text,
   which now holds the new zone IDs. So a journal made by an older engine on that board is refused ("load
   fingerprint differs"), and the engine IDs of imported tracks change. That is fine: the board hung before.
   KiCad's ID index: each renewed zone gets its ID through `BOARD::RebindItemUuid` (the call KiCad's own repair
   uses), and a zone that keeps its ID is put back in the index with `CacheItemById` (at load a later zone with
   the same ID pushes the earlier one out). The guard for every refill after the load: `RefillZones` refuses a
   board with two zones that neither is higher than the other (`kicad/ZoneTies.hpp`), so KiCad's fill is never
   called on such a pair.
2. **`serve` ends on a stop (api library, `LastResortStop`):** after a stop request the engine has 30 s to end on its
   own (a running job is cancelled at the stop, so a working engine ends at once). If it is still there, it writes
   one line, removes its socket file and ends with exit code 4. A stuck job can't be stopped or joined, so the
   process ends without it.

The small case and its test: `tests/boards/zone-twins/` (README there) and
`tests/integration/kicad/ZoneTwinsTest.cpp`: the refill ends, the two zones have two IDs, the same at every load.
The refill runs under a 60 s deadline that ends the test program with a failure, so the test cannot hang.
`tests/unit/api/LastResortStopTest.cpp`: no call without a stop, none when the engine ends in time, one when not.

## The proof

Throwaway branch `check/b601` (`77b9b88`: main `2d212c9` plus only these files), built on the build machine in
`~/perfboard-image`; the engine kept as `build/Release/kept/b601/` there.

- Build clean; `scripts/test.sh`: 1000 of 1000 (the new `ZoneTwinsTest` 4 cases, `LastResortStopTest` 3); `scripts/lint.sh`
  clean.
- **The ten measured placements do not change:** `scripts/loom-count.sh --label b601-proof --engine
  build/Release/kept/b601/perfboard-engine --jobs 12`: all ten track-list hashes equal `build/loom-count/cloud-proof/`
  (`7e7dd611`, `784f776c`, `3e9c1879`, `231309e4`, `23f280de`, `009ee4e0`, `f928d92f`, `0af11f74`, the hash
  of one more board, no longer used since 2026-11, and `e34226c5`), each twice.
- **sol-mainboard routes to an end** (`scripts/launch-boards.sh --label b601-sol --boards sol-mainboard`, Loom from an
  empty board, budget 600 s, each row twice in a fresh `serve`):

| Placement | Left of 162 | Vias (shipped 122) | Copper findings, new against shipped | Track list | Route step |
|---|---|---|---|---|---|
| engineer's | 0 | 73 | none | `cffba9f6` (x2, equal) | 9.7 s / 9.7 s |
| ours (seed 1) | 6 (+12V at U8.4, VDDIO at U3.21, QSPI_CS, QSPI_D0, QSPI_D3) | 52 | clearance 1, shorting_items 4 (NEW) | `31a7ea7c` (x2, equal) | 10.9 s / 11.0 s |

  After the refill on the engineer's placement the full DRC has no copper finding at all (`shorting_items` 0,
  `clearance` 0; only silk, mask and text findings, as shipped).
- **Which pour goes first now:** after the load the `+12V` F.Cu zone has the largest of the three IDs
  (`c0737c67-...` against `+5V`'s `5d81444c-...` and `756bcb67-...`), so `+12V` is filled first and `+5V` keeps
  clear of it. The two outlines do not overlap anywhere (0 points of a 0.05 mm grid lie in both): a `+12V` tab sits in
  a notch of `+5V`, within clearance, so the tie decides only which side keeps the gap, not which net covers a shared
  area. On the grid over the region where they meet, `+5V` copper covers 36,789 points refilled against 35,936 in the
  file's KiCad 5 fills, `+12V` 17,744 against 16,731 (the same tracks; KiCad 5's fill kept more empty ground).
- **`serve` and SIGTERM during a full DRC on Jetson** (6 full DRCs queued, SIGTERM at 25 s, during the second): the
  running DRC finished, `serve` exited 0 8.5 s after the signal, and the queued calls got
  `UNAVAILABLE: SERVER_STOPPING`. Exit 4 did not fire: a full DRC on Jetson takes about 10 s on the build machine,
  under the 30 s grace. A call that runs past 30 s after the stop would lose its answer.

  The board as shipped: DRC copper findings clearance 62, track_dangling 2, copper_edge_clearance 2. The shorts on
  our placement are a new finding (B608), not part of the hang.

## The test fails without the fix (a probe build, 2026-11-18)
A throwaway build with the load's repair and the refill's guard both switched off (`check/b601-probe`):
`ZoneTwinsTest.TheirRefillEndsAndEachZoneHasItsOwnId` failed after 60.2 s with its own line, "ZoneTwinsTest: the
refill did not end in 60 s (B601)". With both back it passes in about 0.3 s.

## Zero and shared IDs on the other boards (B612)
Counted from the files (an item's direct `uuid` or `tstamp`, as KiCad reads it) on the 17 corpus boards and the 7
launch boards. No footprint, track or via has the all-zero or a shared ID on any of them; the all-zero ID is only on
sol's 5 zones. What shares an ID: pads inside footprints on CM5_MINIMA_3 (12) and RoyalBlue54L-Feather (32), footprint
fields on One-Air-Max (12) and moteus-r5 (2). So shared IDs are not behind the bar's shorts or failed placements.

## Left open

- B606: a route's time budget still can't stop a call into KiCad (options there; a KiCad patch needs the user's word).
- B607: a report for KiCad about the fill's wait loop with equal zone IDs.
- B608: the shorts on our placement of sol.
- B612: other kinds of item with the all-zero or a shared ID (none on footprints, tracks or vias today).
- B613: on a board with tied pours our generator, not the designer, picks which pour wins; warn at open.
