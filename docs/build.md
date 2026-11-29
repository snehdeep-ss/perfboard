# Building perfboard-engine

Heavy jobs (builds, tests, lint, count sheets) can run on a bigger build machine instead of your PC.

## How it's wired
- `third_party/kicad` is KiCad as a **git submodule** (shallow), pinned to a specific `master` commit.
  - We use master rather than the 10.0.x stable branch because the headless pieces we rely on
    (`HEADLESS_PCB_CONTEXT`, `kicad-cli api-server`) are newer than 10.0.
  - The plan is to move to the KiCad 11 stable branch when it ships.
- `patches/0001-perfboard-engine-hook.patch` adds 5 lines to KiCad's top-level `CMakeLists.txt`.
  When `-DPERFBOARD_ROOT_DIR` is set, KiCad's build also builds this repo's root `CMakeLists.txt`,
  so the engine can link KiCad's internal libraries (`pcbcommon`, `connectivity`, `pnsrouter`, ...).
  - This is the same pattern KiCad uses for its own tools (`kicad-cli`, `qa_drc_benchmark`).
- `patches/0002-specctra-skip-open-rule-areas.patch` fixes KiCad's Specctra (DSN) export for routing through
  Freerouting (D1): a rule area that forbids neither tracks nor vias (a placement area, a "no copper pour" area) is
  no longer written as a full keepout. A bug fix meant for upstream (BACKLOG B98).
- `patches/0003-ratsnest-zone-anchors-closest.patch` makes a ratsnest line between two zone pieces end at the closest
  anchors, chosen the same way in every process (KiCad chose among ties by memory address, so the ratsnest length
  could differ between processes: BACKLOG B102). A bug fix meant for upstream (the report:
  `docs/upstream/kicad-ratsnest-zone-anchors.md`, B145).
- `patches/0004-drc-length-order-by-id.patch` makes the DRC's length checks give the same numbers, places and
  items every time a board is opened (D1-T17d, BACKLOG B188): a via touching two or more pads takes the pad with
  the lowest ID to set its span, and the matched-length check walks each net's items in ID order (KiCad used
  memory-address order, which changes each time a board is loaded again in one process). A bug fix meant for
  upstream.
- `patches/0005-from-to-path-order-by-id.patch` makes KiCad's from-to path search (the `fromTo()` rule condition)
  look at each item's neighbours in ID order (D1-T17d, B188): it kept the first path it found in memory-address
  order, so a length rule between two pads could measure another set of tracks after the DRC's connectivity rebuild.
  A bug fix meant for upstream.
- `patches/0006-via-on-zone-net-in-the-edit.patch` makes an edit give a via the net a full rebuild would (SK-T10, B241):
  a via left touching only a zone takes the zone's net, but only when it is looked at again, and an edit didn't look
  at it when a part moved off it. So the next DRC changed its net outside any commit, and the journal didn't replay.
  A bug fix meant for upstream.
- `patches/0007-polygon-transform-keeps-its-points.patch` keeps all of a polygon's points when its footprint flips
  (M5-T1). KiCad's new transform code closes the rebuilt polygon afterwards, which merges away a repeated closing point, so a flip
  and its undo no longer gave the same board text (U6's pads on One-Air-Max). The shape is the same either way. One moved line,
  meant for upstream.
- `patches/0008-drc-limit-setting.patch` lets `KICAD_DRC_VIOLATION_LIMIT` replace KiCad's limit of 199 findings per type (499 for clearance
  and unconnected items), and the engine sets it to 100,000 (M5-T4). Past the limit KiCad's answers are wrong, not just short. Unset, nothing changes.
  Not much higher: the solder mask check reserves memory for that many findings.
- `patches/0009-pns-order-by-item-serial.patch` makes KiCad's push-and-shove router give the same route in every run
  (M7-T2, B296, ADR-0020): every router item gets a number when it is made, and the router uses it instead of the
  memory address where it chooses between equal candidates (obstacles, commits, the search tree, virtual vias, clean-ups,
  "attempt finish"). Before it, some boards gave up to 4 different routes in 4 runs. A bug fix meant for upstream.
- `patches/0010-pns-caches-by-item-serial.patch` makes the router's clearance cache and hull cache (a hull is an
  item's outline grown by its clearance) find an item by its serial number (from 0009) instead of its memory address
  (M7-T12s, B333). A route's own via was never cleared from the clearance cache, so a track made later at the same
  address read a leftover clearance (0.25 mm instead of 0.2 mm), and now and then a legal route was thrown away. A
  bug fix meant for upstream; `DetailRouterChecks.KiCadsClearanceCacheForgetsFreedItems` fails without it.
- `patches/0011-pns-via-removal-splits-its-joint.patch` stops the router joining a removed via's layers again
  (M7-T12p, B344). Taking a through via out of the router's own copy split its joint (where copper of one net meets)
  by layer, then merged it back, so an F.Cu track and a B.Cu track that met at the gone via still counted as joined:
  Loom took an open connection for routed and left 2 track ends dangling. A bug fix meant for upstream;
  `DetailRouterChecks.ARemovedViaLeavesItsLayersApart` fails without it (shown both ways), and so does making a
  `DetailRouter`.
- `scripts/build.sh` configures KiCad's build with extras off (QA tests, translations, update
  check, Sentry) and builds **only** the `perfboard-engine` target. The GUI apps are never built.
- Our own CMake (root `CMakeLists.txt`) adds, in order: `src/perfboard/core`, `src/perfboard/kicad`,
  `apps/engine`, `bench`, `tests` (`tests/unit`, `tests/integration`). Programs land in `build/<type>/bin/`.
- **Programs that use KiCad** are made with `perfboard_add_kicad_program(<name> <sources...>)`
  (`src/perfboard/kicad/CMakeLists.txt`). It compiles the sources where KiCad's headers can't be
  reached, and links the program with KiCad's libraries in KiCad's order. Its folder must first
  clear the include folders and defines it inherits from KiCad's build
  (`set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )`); the
  helper stops with that line if it is missing. Don't link KiCad targets by hand; the comments in
  that file explain the traps (object libraries, link order, unity builds).
- **Our code builds with strict warnings as errors** (`cmake/PerfboardWarnings.cmake`); KiCad's
  headers are SYSTEM, so their warnings don't count.

## Steps
```bash
scripts/install-deps.sh   # once (sudo); since M3 also gRPC (libgrpc++-dev, protobuf-compiler-grpc), since M4-T1 the shader tools
                          # glslang-tools spirv-tools (KiCad's new renderer needs them to configure, even headless)
scripts/bootstrap.sh      # submodule + patches (idempotent)
scripts/build.sh          # perfboard-engine + perfboard-client; first build is long (KiCad core, about 1 h 20 min); ccache makes rebuilds fast
scripts/test.sh           # unit + integration tests except the long ones, about 140 s since M7b (B223) (GoogleTest is downloaded once, about
                          # 0.9 MB, when a new build folder is first configured); --long: only the long ones (smoke runs them)
scripts/lint.sh           # buf lint (proto/) + clang-format + clang-tidy on our code (cached); --fix reformats, --changed for quick checks
build/Release/bin/perfboard-engine --version   # L1-T10: the version, the engine's commit, KiCad's, the board files it reads and writes, the source address
```
Before every commit, `scripts/test.sh` and `scripts/lint.sh` must pass.

**The version (L1-T10).** One label, `PERFBOARD_VERSION` in the root `CMakeLists.txt` (0.1.0); the adapter's
`pyproject.toml` and `__version__` say the same (`adapters/mcp/tests/test_version.py` fails if they differ), and so
does the newest entry of `CHANGELOG.md`. The source address is the cache variable `PERFBOARD_SOURCE_ADDRESS`: "not
published yet" by default, since a build of your own checkout may hold changes that are published nowhere; the
release image sets the public repo's address (set it with `cmake -DPERFBOARD_SOURCE_ADDRESS=<address>
build/Release`). Both go into the build stamp (`cmake/WriteBuildStamp.cmake`), so `perfboard-engine --version` and
every session's `engine_facts` say them. The output holds no clock, host name or build path:
```
perfboard-engine 0.1.0
engine commit: <commit>
built on: KiCad nightly 10.99.0, commit 137344c0
board files it reads: up to version 20261031
board files it writes: version 20261031 (the newest), 20260206 (for KiCad 10.0), 20241229 (for KiCad 9.0)
source: not published yet
```
`adapters/mcp/run.sh --version` prints the adapter's version, then these lines from the engine it would start.

## Tests
**Since M8b-T3, `scripts/test.sh` also builds KiCad's schematic code** (the schematic worker's tests,
`tests/integration/kicad_sch/`): about 6 minutes more after a clean build, on the build machine's 16 cores
(`scripts/build.sh` is unchanged). The times below are with everything built already.
`scripts/test.sh [--long] [Release|Debug] [ctest options]` builds every test program and runs CTest
(tests are named `perfboard.<lib>[.<group>].<Suite>.<Case>`, e.g. `scripts/test.sh Release -R Units`).
It leaves out the tests labelled `long`, so it stays short (about 140 s on 2026-11-17, over B223's 120 s line; 85–90 s on a quiet machine on 2026-11-03, 73–83 s on 2026-11-05,
BACKLOG B197, B208): the 20 route/undo cycles on multichannel, the 10,000-step journal property test, One-Air-Max's
cases of the routing undo/redo round trip and of the bad-record check, cm5's undo back to the board as loaded, M5-T10's
20 refill cycles on four boards (`Boards/SessionRefillCycles.*`, with their replays), and the
e2e suites DrcReload, Render and Soak
(`ctest --test-dir build/Release -N -L '^long$'` lists them). `scripts/test.sh --long` runs only those (about 15 minutes since M7-T12p, 13 of them Loom on One-Air-Max), and `scripts/smoke.sh` runs them as its last step. A test
program marks its long cases with `LONG <GoogleTest filter>` in `perfboard_add_unit_test()` or
`perfboard_add_integration_test()` (`perfboard_discover_tests()` in `cmake/PerfboardTests.cmake`); an e2e suite
with the CTest label in `tests/integration/api/CMakeLists.txt`.
Framework: GoogleTest 1.15.2, pinned by SHA256 (ADR-0010), set up once in `tests/CMakeLists.txt`.
- **Unit tests** (`tests/unit/<lib>/`, `perfboard_add_unit_test()`): no boards. Contract death tests run
  in a separate program built with contracts switched on, so they are tested even in the Release build.
- **Integration tests** (`tests/integration/<lib>/`, `perfboard_add_integration_test()`): load real boards
  through KiCad, named `perfboard.integration.<lib>.…` (`scripts/test.sh Release -R integration`). They
  are made with `perfboard_add_kicad_program()`, so a KiCad include in a test fails to compile, and use our
  own `main` (`tests/integration/common/IntegrationMain.cpp`): KiCad starts when tests run, not when CTest
  lists them. CTest runs every case in its own process (KiCad start + board load each).
- **End-to-end tests** (`tests/integration/api/`, `perfboard.e2e.<Suite>`): a gRPC client with no KiCad
  starts `perfboard-engine serve` in a temporary folder and talks to it over a Unix socket. One CTest test
  per GoogleTest suite (listed in `tests/integration/api/CMakeLists.txt`), so each suite starts one engine. They take about 30 s.
- **Test boards:** `tests/boards/corpus.txt` lists every test board with a tier (core, extended, stress,
  edge). The integration tests, `scripts/smoke.sh` and `scripts/bench.sh` all read it
  (`scripts/corpus-boards.sh <tier>...` prints the paths). Boards are used in place, never written.

## Lint
`scripts/lint.sh` first runs `buf lint` on `proto/` (rules: `buf.yaml`, buf's full STANDARD set). The first run downloads the pinned `buf` into `build/tools/` (`scripts/get-buf.sh`: needs the
network once, checks the sha256 every time, and fails if the file doesn't match). Then it checks formatting (`.clang-format`) and runs clang-tidy (`.clang-tidy`) on all our
C++ in `src/`, `apps/`, `bench/` and `tests/`. It needs clang-format/clang-tidy 18 (with `run-clang-tidy`),
`python3`, and a configured build (it reads `build/Release/compile_commands.json`). A new `.cpp` is
only known to lint after CMake has re-run with it in a `CMakeLists.txt` (any build does that).
**The lint cache (M4-T2):** clang-tidy skips a `.cpp` whose inputs are the same as at its last **clean** check:
its contents, its compile command, `.clang-tidy`, the clang-tidy program and every header it includes. The header
list comes from Clang itself on every run (`clang-scan-deps-18`, package `clang-tools-18`; about 1.5 s for all our
files), so it is right even when nothing was built. Keys live in `build/lint-cache/` (`scripts/lint-cache.py`);
each run has its own pending file, so two runs at once don't mix, and a key is stored only after a clean run and
only if no file changed while clang-tidy ran. A file Clang can't scan is always checked. Times on this machine
(2026-10-14): full run with an empty cache **386–433 s** (before the cache: 434–437 s every time); nothing
changed **2–3 s**; one edited `core/` file **about 6 s**; one edited `kicad/` file **about 51–53 s** (its KiCad
headers dominate).
- `scripts/lint.sh --changed`: only the files changed since the last commit (plus untracked ones), and every
  `.cpp` that includes a changed header. Quick while working on a task; **not enough before a commit** (it
  doesn't notice a change to `.clang-tidy` or to compile flags alone; the full run does).
- `scripts/lint.sh --no-cache`: check every `.cpp` again.

## Smoke test
`scripts/smoke.sh` (M2 exit check 2), on the core and extended boards of `tests/boards/corpus.txt`
(`--with-huge` adds the stress boards, Jetson (81 MB) and vme-wren, for `hello` only), output in
`build/smoke/`. Every engine it starts (its own, the tests' and the MCP adapter's) keeps its data in
`build/smoke/engine-data/`, emptied first (`PERFBOARD_ENGINE_DATA`, M5-T13, B450), so another engine of the same
user (another checkout, a long run) can't fail its checks of folders left behind:
1. `hello` on every board (first-run, cold numbers); its model and (M5-T15, exit check 21) its copper must read 0
   mismatches against KiCad, and a second process must build the same model and read the same copper;
2. `run` of the board's request file (`tests/integration/requests/`) twice in two fresh processes: the
   two journals must be byte-identical;
3. `replay` of that journal on a fresh load: `"fingerprint_match": true`;
4. over gRPC (M3 exit check 2): one `perfboard-engine serve` for the whole run; per board,
   `perfboard-client` runs the same request file in its own session; its journal must be byte-identical to
   `run`'s and replay; at the end the server exits 0 on SIGTERM and leaves no socket; 4b (M5-T9) the checked
   edits of `ecc83-checked.jsonl` the same in two processes and over gRPC; 4c (M5-T10) the refills of
   `one-air-max-refill.jsonl` (alone, after a turn in the same call, each undone and redone): byte-identical
   journals with their `REFILL` entries in two processes and over gRPC, the replay matches, and every answer's
   pours' age is the one the file names;
5. the board folders byte-identical before and after (sha256 of every file), no `*.lck` left;
6. render over gRPC (D1-T3): a PNG and an SVG of each core board, each a real PNG / SVG, and the renderer's
   scratch folder empty after;
7. placement jobs (D1-T7): each `optimize_placement` request file (`one-air-max-heap.jsonl`, `cm5-scramble.jsonl`,
   ...) twice in two processes: the same journal and results (timings left out), every job committed and legal
   but `cm5-scramble`, which must be refused for copper (L1-P1, B754; `cm5-place-7xx.jsonl` places 19 of cm5's
   parts clean), and the replay matches; ecc83's job once more with one thread gives the same journal; over gRPC
   (`OptimizePlacement`, D1-T8) the same journal as `run`'s, with a progress event at least once a second;
8. the route step (D1-T13): `multichannel-route.jsonl` (route with `"router": "freerouting"` since M7b-T16, undo, redo on
   multichannel as shipped) twice in two
   processes: the same journal, every edit committed and exact, the replay matches (without Freerouting), and
   Freerouting and its Java leave nothing outside the engine's folders; **Loom, the default router** (M7-T5, M7b-T16):
   `multichannel-loom.jsonl` (route from a cleared board, then on F.Cu only, then a `keep` route, none naming a router)
   twice in two processes: the same journal byte for byte, every edit committed and exact, the F.Cu route with no
   via, the replay matches (it never draws), and the same file over gRPC gives the same journal;
9. the MCP adapter's scripted sessions, once its venv exists (D1-T16);
10. the long tests, `scripts/test.sh --long` (B197; it builds the test programs first if they aren't built), before
    step 5's second hash.
It exits non-zero on any failure. Steps 8 and `scripts/test.sh` fetch the pinned Freerouting into `build/tools/`
first (`scripts/get-freerouting.sh`; then only checked). The first time it downloads the release bundle and builds
the jar from the pinned source with `patches/freerouting/` (D1c-T2b): about 6 minutes and 600 MB of downloads (the
release, a JDK, that is the Java compiler and runtime, Gradle and Freerouting's libraries). Each is checked by sha256:
the release and the JDK by the script, Gradle by the source's pin, every library and Gradle plugin by FR-1's list
(Gradle refuses a changed one before running it, and one the list lacks: so the list is written from an empty Gradle
cache, or a fresh checkout's build stops, as in B838). About 620 MB stays in `build/tools` (the JDK and Gradle's cache);
only a rebuild needs it, so it may be deleted.
```bash
E=build/Release/bin/perfboard-engine
$E hello third_party/kicad/demos/ecc83/ecc83-pp.kicad_pcb            # tiny
$E hello third_party/kicad/demos/pic_programmer/pic_programmer.kicad_pcb
$E hello third_party/kicad/demos/cm5_minima/*.kicad_pcb               # dense, modern
```
Prints JSON: part, track, via, zone and net counts, unrouted connections, DRC errors by type,
timings for project load, board load, ratsnest and full DRC, and the board model (`model`: parts, pads, nets,
build time, digest, and its checks against KiCad, which must all be 0: `pad_mismatches` (the model's pad math),
`courtyard_mismatches` and `net_mismatches` (each pad's net); smoke fails otherwise). M5-T15: `counts` also has
`pours`, `filled_pours` and `parts_with_copper` (B254), and the `copper` block gives the copper as the model holds it
(`model/Copper.hpp`: segments, arcs, vias, zones, fill points, the stackup, its bytes, read and check times, its own
digest) and its check against KiCad (`kicad::CheckCopper`): `copper_mismatches` must be 0 (smoke fails otherwise),
with the kinds in `mismatches` and the first problems in `problems`; `routed_nets` and `routed_nets_equal` (every
routed net with no zone: the tree over KiCad's copper islands equals its ratsnest), `zone_nets`, `zone_nets_equal`
and `zone_nets_shorter_in_kicad` (KiCad moves a line's end along a pour, so a net with a zone may be shorter there,
never longer).

## Serving the API (gRPC)
```bash
build/Release/bin/perfboard-engine serve --board-root third_party/kicad/demos   # until Ctrl-C / SIGTERM
```
Listens on `unix:~/.local/share/perfboard/engine/engine.sock` by default (in `$PERFBOARD_ENGINE_DATA` when that is
set), or `--listen unix:<absolute path>` or `--listen 127.0.0.1:<port>` (local only: nothing else is accepted). It
holds a lock on `<socket>.lock` for its whole life and refuses a path another engine holds or listens on (exit 1;
M5-T13, B450), so two engines of one user can't meet on one path, even started at the same moment: from two checkouts
they would otherwise share the default path, the second taking it from the first without a word. Opens only boards inside
`--board-root` (a schematic project too, M8b-T8). One session (a board, or a schematic in its own worker program) at a
time; all KiCad work runs on one thread. Messages up to
`--max-message-mb` (default 64); a session keeps at most `--max-journal-entries` (default 20,000; 0 = no
limit) journal entries, then edits are refused with `JOURNAL_FULL`; and at most `--max-journal-mb` (L1-F2,
default 600; 0 = no limit) MB of undo memory by the journal's own count: once it holds that much the next change
is refused with `JOURNAL_FULL` (an undo gets a quarter more), and the way on is to save the board and open the
saved board again (the kernel README says why this number). `--loom-cross-check` (M7b-T9) gives every
Loom route of every session to KiCad's router's own collision check, as `run --loom-cross-check` does; the
route report's `loom.cross_check` then counts the pieces and the differences. It costs time: for count sheets
(`scripts/loom-count.sh` starts its engines with it), never for timed runs. On SIGTERM / SIGINT it cancels a running place or route job, finishes any other running call, closes the session without saving, removes its socket and exits 0; if it has not ended 30 s after the signal (a call stuck in KiCad, B601) it removes its socket and exits 4 at once. Calls, error codes and the thread model:
`src/perfboard/api/README.md`, ADR-0013.

`perfboard-client` (no KiCad) runs a request file against a running server, like `run` does in process:
```bash
build/Release/bin/perfboard-client run unix:$HOME/.local/share/perfboard/engine/engine.sock \
    $PWD/third_party/kicad/demos/ecc83/ecc83-pp.kicad_pcb tests/integration/requests/place_basic.jsonl
```
It opens a session on the board, sends `apply` / `undo` lines as RPCs (printing each `ApplyResult` as JSON),
prints `GetJournal`'s line for `journal`, runs `{"drc": {...}}` (RunDrc) and `{"query": {...}}` (the AI
views, `docs/design/ai-views.md`), skips `fingerprint` / `footprints`, and closes the session.
Note: the journal header records the board path the server checked (absolute, canonical); give `run` the
same absolute path to compare journals byte for byte.

## An AI on the engine: the MCP adapter, the head-to-head and the demo (D1)
```bash
scripts/mcp-setup.sh                                    # once: the adapter's Python venv (needs uv, no sudo)
claude mcp add perfboard -- $PWD/adapters/mcp/run.sh    # Claude Code drives the engine with 24 tools
scripts/head-to-head.sh table d1-t17                    # D1-T17's table again, from its saved files alone
scripts/d1-cycle.sh multichannel 5                      # one cycle over gRPC, 5 times: open, place, route, DRC, pictures
scripts/d1-demo.sh                                      # D1's demo page again, from scratch (20-30 min) → docs/demo/d1/
scripts/route-bar.sh one-air-max --runs 3 --jobs 3      # D1c: our placement against the engineer's, same Freerouting
scripts/route-bar.sh multichannel --router loom         # M7: the same with Loom, our own router → build/route-bar/<board>/loom/
scripts/loom-count.sh --label x --engine build/Release/kept/<label>/perfboard-engine   # M7b-T3: Loom's count sheet, beside Freerouting's saved rows → build/loom-count/
scripts/loom-measure.sh --label x --check               # M7b-T15: the checks before the measured run (the run itself: 3 to 4 hours, quiet machine, the user's word) → build/loom-measure/
scripts/get-calc-sources.sh                             # SK: the documents the calculators cite → build/calc-sources/, sha256 checked
scripts/vs-kicad.sh                                     # M5: us against kicad-cli from our pin, rows 1 to 8, each with a note on what's fair (row 1 from SCOPED_EDITS=1000 scripts/bench.sh, run first) → build/vs-kicad/
```
The adapter is a separate Python program: it starts `perfboard-engine serve` and talks to it over gRPC
(ADR-0017). Its options, Claude Desktop and the tools: `adapters/mcp/README.md`, `docs/design/mcp-tools.md`.
Time the cycle on a quiet machine. Routes no longer need one: our Freerouting build counts work instead of reading
the clock (D1c-T2c, patch FR-2), so a busy machine gives the same route for the same board (B195).

**The route bar** (D1c, BACKLOG B196): `scripts/route-bar.sh <board> [--runs N] [--job JSON] [--label NAME]
[--no-control] [--jobs N] [--busy N]` routes the engineer's placement `N` times (the control) and the demo's placement
job with job seeds 1 to `N` (ours: with 1 mm between parts since D1c-T5), each run in a fresh engine, `--jobs` of them at a time (default 1). It writes
`build/route-bar/<board>/` (the runs as JSON lines and a `table.md` with the medians and the verdict: ours' median
routes at least 1 more connection than the control's, and no copper error type worse than the board as shipped,
copper too close to the board edge included). The control's runs must give one session hash: two would mean
Freerouting gave two routes for one board. `--busy N` keeps N busy threads beside the runs (the proof that the routes
don't move). Freerouting gets up to 2 hours a route (B206); a run the engine fails is written down and the others go on.
The load is written down and shown, not judged:
the search's and Freerouting's times compare only between runs made one at a time on a quiet machine. `--job` puts
fields into the placement job (for example `'{"score":{"weights":{"decap_distance":0.5}}}'`, or `'{"gap_nm":0}'`
for D1's job with no gap); `--no-control` keeps the last control. `--router loom` (M7-T6) routes the control and
ours with Loom, our own router: its control goes to `control-loom/`, ours to `loom/` (unless `--label` names
another folder), and the table shows Loom's whole route step, its stages (copy, drawing, import with the refill)
and its track list's hash.

## Editing a board from the command line
```bash
E=build/Release/bin/perfboard-engine
$E run third_party/kicad/demos/ecc83/ecc83-pp.kicad_pcb tests/integration/requests/place_basic.jsonl > out.jsonl
$E replay third_party/kicad/demos/ecc83/ecc83-pp.kicad_pcb out.jsonl   # {"replay": {"fingerprint_match": true, ...}}
# The placement demo: a heap left of One-Air-Max, then the search (about 8 s on 8 threads)
$E run third_party/kicad/demos/openair-max/One-Air-Max.kicad_pcb tests/integration/requests/one-air-max-heap.jsonl
# The route step: Freerouting on multichannel (about 22 s), undo, redo
scripts/get-freerouting.sh
$E run third_party/kicad/demos/multichannel/multichannel_mixer-unrouted.kicad_pcb tests/integration/requests/multichannel-route.jsonl
# A check run of Loom (M7-T12b): also count KiCad's clock limits fired (in the route line's "loom"; costs 6-13 %)
$E run third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb tests/integration/requests/multichannel-loom.jsonl --count-time-limits
# A tuning run of Loom (M7-T12i): its two via prices for this run, the plan's and our search's in mm ("900,6")
$E run third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb tests/integration/requests/multichannel-loom.jsonl --loom-via-prices 900,6
# The same for the three prices of Loom's passes (M7b-T12), in mm: through another net's piece (times the pass),
# for each earlier take-out of that net, for each earlier take-out in that place (the memory); it goes with the above
$E run third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb tests/integration/requests/multichannel-loom.jsonl --loom-pass-prices 5,5,5
# A trace of each Loom route (M7b-T2): one JSON line per event into the file (emptied first); the route is the same
$E run third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb tests/integration/requests/multichannel-loom.jsonl --loom-trace build/loom-trace.jsonl
# Keep the result (D1-T17): the board as a NEW file with its project, only under build/, never over a file;
# replay --score also prints the placement's score (our model's terms, fixed parts moved)
$E replay third_party/kicad/demos/ecc83/ecc83-pp.kicad_pcb out.jsonl --score --save-copy build/ecc83-placed.kicad_pcb
```
`run` takes one JSON request per line (`kernel/JsonCodec.hpp`): `{"apply": Transaction}` in the proto's
names, `{"undo": {"to_revision": N}}` (since M5-T9 with `"checks": {"scoped_drc": true}` as an apply's),
`{"optimize_placement": PlacementJob}` (D1-T7: the placement search; since M5-T9 it takes `checks` too,
its winner committed as one edit; fields in `kernel/JsonPlacement.hpp`), `{"route": RouteJob}` (a route of the board as one
edit: Loom by default since M7b-T16, or `"router": "freerouting"` (D1-T13), found in `build/tools/` from
`scripts/get-freerouting.sh`; fields in `kernel/JsonRoute.hpp`), `{"fingerprint": {}}`, `{"journal": {}}`, `{"footprints": {}}`,
`{"drc": {}}` (M5-T9: a full DRC's counts; it starts the findings a checked edit compares with). M5-T10: an
apply with `"checks": {"refill_zones": true}` refills every copper pour after its ops, as a revision of its own
(`REFILL` in the journal), or alone with `"ops": []`; its result line has `"refill"` (the pours refilled, the zone
layers changed, the pours' age and the metrics before) and `"refill_ms"` in `"timing"`;
blank lines and `#` lines are skipped. It prints one JSON result per line; timings are under a separate
`"timing"` key. The engine writes no file and never saves the board (redirect stdout). `replay` re-runs
the last journal line in a file on a fresh load. Exit codes: 0 ok, 1 error, 2 bad command line, 3 a
malformed request line or a replay that did not match.

## Benchmarks

**Timings on a shared machine (M5's rule):** every report says whether the machine was quiet (`machine`, `yardsticks`, `quiet` with `disturbed`), and a disturbed run can't pass an
exit check. To compare two builds, use `scripts/upgrade-ab.sh`, never an old number. Details: [`bench/README.md`](../bench/README.md).
`scripts/bench.sh [boards...]` gives repeatable **warm** timings (20 runs after 2 warm-up runs, in one
process) on the core boards of `tests/boards/corpus.txt`, as JSON in `build/bench/` with median, p95, p99 and every
sample: board load, ratsnest, full DRC, and one-op edits with their undo through the kernel's `Session`
(`edit_apply_1op`, `edit_undo_1op`, and the model sync inside them, `model_sync_1op`): 1,000 edits, run 5
times in separate processes, reported as the median of the runs' p50 / p95 / p99 (M2 exit check 3), since
one run's p99 swings with random spikes; every run's summary and samples are kept under `per_run`.
More runs: `RUNS=50 WARMUP=5 EDITS=2000 EDIT_RUNS=7 scripts/bench.sh`.
It exits non-zero if any board fails, its runs find different results, or an edit or undo is not exact.
The board model (M4 exit checks 6 to 8): `perfboard-bench <board> --model`, run `MODEL_RUNS` times (default 5,
separate processes): model build time, size, one-part and whole-candidate scores per second (medians), and
whether every run gave the same scores; it fails if not. In the report's `model` block.
Memory soak (M2 exit check 4): `build/Release/bin/perfboard-bench <board> --soak 10000` (about 3 minutes on cm5). See `bench/README.md`.

Over gRPC (M3 exit checks 3 and 4): `scripts/bench.sh` also starts `perfboard-engine serve` and runs
`perfboard-api-bench` (a client, no KiCad) `API_RUNS` times (default 5): the same 1,000 edit + undo pairs as
round trips, 1,000 `GetSessionInfo` calls and one `RunDrc`, under `api_steps` in the report.
`SOAK=10000 scripts/bench.sh <board>` adds the soak over gRPC (the server's memory against the journal's
growth) in `build/bench/<board>.soak.json`. Don't compare these with the smoke test's cold numbers.
`SCOPED_EDITS=1000 EDITS=0 scripts/bench.sh <board>` (M5-T9, M5 exit check 6; quiet machine only) times 1,000 one-op
`Apply` calls with the scoped DRC over gRPC, the check alone, and 5 warm full `RunDrc` calls beside them.

## DRC cross-check against KiCad
`scripts/drc-crosscheck.sh [--system] [--items] [--refill] [--label NAME] [tiers or board files...]` (default: core extended) puts our engine's DRC counts by
type next to KiCad's own `kicad-cli pcb drc`. By default it builds `kicad-cli` from our pinned KiCad in
`build/Release` (target `kicad-cli`, plus the `pcbnew_kiface` module it loads; a few minutes the first
time), so both sides are the same KiCad. `--system` uses the installed `kicad-cli` instead (9.0.9 here;
it can't load boards saved by newer KiCad, which are then listed as "not compared"). `kicad-cli` runs on
a **copy** of each board folder in a temp folder, with its own empty config folder, so it never writes
the boards or your KiCad settings. Output: `build/drc-crosscheck/pinned/summary.md` (or `system/`). KiCad stops counting a
type at 199 (499 for clearance and unconnected items), so rows at that number are marked "capped".
Both sides count the board's own exclusions apart (our engine since M5-T5). With `--refill` (M5-T10) both sides refill every
copper pour first: our engine in memory (`hello --refill`), `kicad-cli` with `--refill-zones` on its copy; output
in `build/drc-crosscheck/pinned-refill/`. Results: M2-T12 and T13. Since M5-T11 an argument ending in `.kicad_pcb` is a board
file checked beside or instead of the tiers, and `--label NAME` puts the output in `pinned-NAME/` (the proof's saved
copies: below). A copy the engine saved has no library table of its own, so both sides read its library checks as
"library not found" (kicad-cli's `lib_footprint_issues`, our "not checked"), and they are compared that way.
Two duplicate file names are refused (each board's reports are named after its file). Since M5-T11 `--items`
pairs kinds of finding named two ways, lists every pair under its board, and never calls one equal ("N equal,
M paired: other partner K, load-made IDs L, shown part S, same island I"): an `unconnected_items` finding whose shared end is the same item and
whose two partners are equally far from it (within 1 micrometre: KiCad's ratsnest names the nearest partner, so
only a tie may differ, B284), and only when both partners are pads or vias (an item's place is its
`GetPosition`, the ratsnest's point only for a pad or a via; for a track it is its start, for a zone a corner);
and a finding with the same type, text, severity and exclusion whose items with an
ID in the board file are the same on both sides and whose other items (made by KiCad at each load, like a pad's
teardrop, with IDs drawn then) match the other side's in place (within 1 micrometre) and description
(`hello --drc-items` gives each item's place and description as kicad-cli does). Since M5-T13 (B630) two more:
"shown part", a finding of ours with more items than kicad-cli shows (it shows two) when each item it shows matches one
of ours, by its ID if the board file has that ID, else (an item made at load) by place and description (the user's
Q42 a: compare what kicad-cli shows); the older "equal" rule already counts a finding equal when kicad-cli's two shown
items, all with an ID in the file, are among ours, so "equal" means "what kicad-cli shows equals ours", not "the
same number of items"; and "same island", an `unconnected_items` finding with the same end item whose
other ends are tracks or vias of one copper island (`hello --drc-items` gives every track's and via's island from
KiCad's connectivity, `copper_islands`): joined copper, so both name the same gap. Anything else is a difference.

`--items` (M5-T5, B4) also compares every violation, one by one: `perfboard-engine hello <board> --drc-items`
against `kicad-cli`'s JSON, by type, message, severity, excluded or not (with its comment) and item IDs. Output:
`items.md` and `items.json` beside the summary; it exits 2 if a board has a difference. Two things `kicad-cli`'s
JSON can't show are said there: it names only a finding's first two items (a solder mask bridge has three), and
it gives no place for a finding, only each item's own (B442). Since M5-T6 the library checks are compared too: a
part whose footprint library is in no table is kicad-cli's `lib_footprint_issues` finding and our "not checked"
part (in `hello`'s `libraries_not_checked`, not in `by_type`), so the summary shows it in its own column.

## The scoped DRC against the full DRC (M5-T7b)
```bash
scripts/scoped-drc-check.sh judged six          # T3's six boards: 100 one-op and 10 five-part edits each, every one judged by a full DRC
scripts/scoped-drc-check.sh judged stress       # vme-wren (20 and 2) and Jetson (10 and 1): their full DRC takes 30 s or more
scripts/scoped-drc-check.sh judged rules        # M5-T8a: custom-rules and layer-rules, the small boards with rule files
scripts/scoped-drc-check.sh judged all          # every core, extended, rules and stress board (M5-T8a's gate)
scripts/scoped-drc-check.sh speed six           # quiet machine only: the scoped check timed at KiCad pool sizes 1, 2 and 4
scripts/scoped-drc-check.sh incremental six     # M5-T9: judged without the chain (every judged run also judges the edits' new,
                                                # changed and resolved findings and RunDrc by items)
scripts/scoped-drc-check.sh proof               # M5-T11 (exit checks 3, 4, 9): judged on `all`, plus 30 hostile edits on the
                                                # core boards and tinytapeout; each board saved and checked by kicad-cli
scripts/scoped-drc-check.sh ai-runs             # M5-T11 (exit check 7): the saved AI runs' own edits, each judged
scripts/scoped-drc-check.sh --mutate            # M5-T11 (exit check 5): each deliberate break built, run and taken back
```
`perfboard-scoped-drc-check` (`bench/README.md`) runs on each board: first a planted move and undo of each part that
carries a board edge (tinytapeout's J15, custom-rules' E1), then of each part that carries a keepout (custom-rules' K1,
Jetson's BT1; M5-T8a), then the seeded edits; after every edit the scoped
DRC (`Session::RunScopedDrc`) and a full DRC that judges it (no difference about the edit, every scoped finding outside
the edit also in the full DRC, no change elsewhere that the scoped answer neither covers nor lists as not checked, the
unconnected items per net equal, and the answer's own claims right: its board-edge flag and its list of types not
checked); then a chain of scoped checks from the board as loaded (the fingerprint never changes). The table shows,
beside the counts, the edits whose outline types were not checked and how many findings and changes of those types
the full DRC had there. `judged` runs `--jobs N` boards at a time (default 3); these are counts, so any machine will
do. `speed` runs one board at a time inside `scripts/timing-rule.py`, so its table names the machine, the yardsticks
and the quiet or disturbed mark. Output: `build/scoped-drc-check/<label>/` (`table.md`, `summary.json`); the last line
says "Boards with differences: none" or names them. Exit 2 when a board has a problem, 4 when a speed run was
disturbed.

The proof (M5-T11) adds three modes. `proof` is `judged` with hostile edits (`--hostile-edits 30` on ecc83,
One-Air-Max, cm5, multichannel and tinytapeout, the one board with a net-tie part: a part onto another, across and
past the board edge, into a keepout, a pad on a via of another net, odd angles, a flip at an odd angle, a net-tie
part; `tests/integration/kernel/HostileEdits.hpp`), the board saved after its last judged edit (`--save-copy`) and
`scripts/drc-crosscheck.sh --items --label <label>-copies` on the copies, and the "not empty" table: per checked type,
how many of its findings about an edit appeared or went away (at least 20, or 3 on custom-rules, layer-rules or
unused-layers, else the type is listed as not shown). `ai-runs` makes the edits of saved head-to-head runs again,
as the AI made them (`--recorded FILE --start FILE`; the files in `tests/integration/kernel/ai-runs/`, made by
`scripts/ai-run-edits.py` from a run's journal), each judged. `--mutate` applies each deliberate break of the
scoped DRC in `tests/integration/kicad/mutations/` to a clean tree in turn (a small diff with `# Break:` and
`# Catch:` lines), builds what it names, runs it (a short judged run on the boards named, or the tests named) and
takes it back; it exits 2 if a break is not caught. It needs the files the breaks touch unchanged, and builds the
clean program again at the end.

## Picture cross-check against KiCad
`scripts/render-crosscheck.sh [tiers...]` (default: core) checks the board pictures (`Render`, D1-T3):
`perfboard-bench <board> --render <folder>` runs twice, in two processes, and every picture must have the same
bytes both times (and each run checks the board, its folder and the scratch folder are unchanged); its
"KiCad page" PNG must equal what `kicad-cli pcb export png --layers B.Cu --common-layers F.Cu,F.SilkS,Edge.Cuts
--theme _builtin_default` draws from our pinned KiCad, on a copy of the board (byte for byte, or pixel for pixel).
Output in `build/render-crosscheck/` (`summary.md` has the sizes and times).

## A board for the user's own KiCad (L1-T3)
`Export` can write the board for KiCad 9.0 or 10.0 (`kicad_target`, KiCad's own downgrade), and `save_board`
uses it. Two checks go with it:

- `scripts/roundtrip-check.sh [--engine PATH] [--label NAME] [BOARD ...]`: the board round trip. Each untouched
  board is opened by the engine and written back for the KiCad release of its own file with no edit, and the
  copy is compared with the original as text: per board, every kind of line that differs (added, removed,
  changed, and the order), with counts and one example each, so each kind can be judged once. Default boards:
  every board in `tests/boards/corpus.txt` whose file KiCad 9.0 or 10.0 reads. A board KiCad refuses for a loss
  shows KiCad's report and is then compared as written with the loss accepted (for this check only; `save_board`
  never accepts a loss). Output: `build/roundtrip-check/<label>/` (`table.md`, `diff.json`, each copy). The
  engine runs with a data folder of its own. Exit 1 if a board was not written back even so.
- `scripts/kicad-open-check.sh [--engine PATH] [--label NAME]`: L1's exit check 7, **on a build machine only**
  (it fetches KiCad's own container images, about 2 GB each, and runs them under rootless Podman with
  `--network none`; refused beside a live `quiet` marker; the images are removed
  after the run). multichannel, One-Air-Max, ecc83 and pic_programmer, each from its original demo file, are opened,
  changed two ways (routed by Loom with the tracks cleared; one part nudged with the engineer's tracks and vias
  kept) and saved through the adapter's `save_board`; KiCad 9.0 and 10.0 then open each saved board:
  it must open, with the same counts of parts, tracks, arcs, vias, zones and filled polygons as ours; their DRC
  counts by type are printed beside ours (shown, not compared: BACKLOG B471). Output:
  `build/kicad-open-check/<label>/table.md`. Exit 1 if a board doesn't open or a count differs.

## The container image (L1-T5)
The image a user pulls to run perfboard with Claude: the engine, KiCad's libraries and data files, and the MCP
adapter, started over stdio with the user's project folder at `/boards`. **Build machine only** (it starts a full
build and runs containers under rootless Podman):
```bash
packaging/make-image.sh                                  # from the checked-out commit → localhost/perfboard:<commit>
packaging/check-image.sh localhost/perfboard:<commit>    # size, no network, hello, an MCP session, owners, licences
```
`make-image.sh` refuses a tree with changed tracked files. It builds the engine **inside a build container**
(`packaging/Dockerfile.build`, Ubuntu 24.04, rootless Podman) with the checkout mounted at `/srv/perfboard`, so no file
of the image holds the build machine's home folder or its user's name (B495; the build uses the network only to
make the build container, never to compile). It takes the engine and KiCad's libraries from that one build, and its
version from the engine (`--version` must equal it; `--source` goes into the engine's `--version`). The same build
container is the from-source build of the launch's exit check 10 (`packaging/README.md`, "The build container").
A build of a tree with changed tracked files names its commit with `-dirty` after it (`--version`, the journal's
header).

The run lines for Claude Code and Claude Desktop, what the image holds and leaves out, the user id handling and the
size are in `packaging/README.md`.

## The launch boards and their bar (L1-T8)
The launch claim is measured on the three M7b boards plus open boards from public repositories, each pinned by
URL and commit with its licence in `tests/boards/open-boards.txt`. The boards never enter the repo or this PC.
**Build machine only:**
```bash
scripts/get-open-boards.sh            # each board at its commit, shallow, only its folder → build/open-boards/
scripts/launch-boards.sh --label x --machine shared --jobs 4                 # the bar, with the build's engine
scripts/launch-boards.sh --label x-img --machine shared --boards multichannel,one-air-max \
  --image localhost/perfboard:<commit> --compare x                           # the same in the image
```
The fetch uses plain anonymous `git` over https (no settings, no credential helper, no prompt) and checks that
the commit it got is the pinned one; `build/open-boards/fetched.tsv` lists each board file and the licence files
found. The bar runs what a user gets: the board as shipped, the engineer's placement routed by Loom, and
`place_parts`' default placement (seed 1; One-Air-Max's held-out seeds 4 and 5 are never routed) routed by Loom,
each routed twice in a fresh engine with a data folder of its own; then a full DRC, the route answer as the MCP
tool writes it, the connections left by net (power or ground on a plane or pour, or signal), and what `save_board`
would write for the user's KiCad. Each run has a time limit (its route budget, for "ours" also the placement
search's, plus 60 s): a run past it has its engine stopped (SIGTERM, then SIGKILL, the whole process group) and is
written "hung"; the bar goes on (L1-T8b, B605). `build/launch-boards/<label>/table.md` holds exit check 2's table
(what each row gave; completion and vias are shown, never judged) and its lines a to f by row (`pass`, `MISS`,
`not judged yet`, `n/a`), with the columns for what is not built yet (L1-P1, L1-P2, M5-T18) reading "not built
yet". Line 2c (the route answer's `left` and the connections it names against KiCad's own) is judged on the saved
board by `kicad-cli`'s JSON DRC report when `--kicad-cli build/Release/kicad/kicad-cli` is given (built as
`scripts/drc-crosscheck.sh` builds it; it names pads by number), and also, as a second column, against the
engine's own full DRC. The bar refuses to start if `d1demo/launch_first_run.json` (line 2f's numbers) is missing.
The bar also writes a JSON per board, `runs.jsonl` and `made.json` (the engine's commits, the board pins). After the rows
the adapter's `long_route` test runs once (B663; skip it with `--no-long-route`; never with `--image`). Exit 1 if a
run failed or hung, two runs of a row gave different track lists, or a line a to f misses. Without an engine:
`scripts/launch-boards.sh --page-check <label>` judges line g (the limits page's tables equal `table.md`'s, cell
for cell; "no page yet" until L1-T9 writes the public page `limits.md`), and `--from-folder <absolute dir>` prints
the table of a saved run, judged by today's code.

## The schematic worker (M8b-T3)
`perfboard-schematic` is KiCad's schematic half in a program of its own (ADR-0030: the board half and the schematic
half never meet in one program). `scripts/build.sh` does not build it, so launch B's build stays as it was; build it
by name (the first time compiles KiCad's schematic code: about 6 minutes on the build machine's 16 cores):
```bash
cmake --build build/Release --target perfboard-schematic
build/Release/bin/perfboard-schematic netlist third_party/kicad/demos/ecc83/ecc83-pp.kicad_sch        # canonical netlist
build/Release/bin/perfboard-schematic save-copy third_party/kicad/demos/ecc83/ecc83-pp.kicad_sch /tmp/ecc83-copy
build/Release/bin/perfboard-schematic erc third_party/kicad/demos/ecc83/ecc83-pp.kicad_sch               # ERC findings, JSON
build/Release/bin/perfboard-schematic run new tests/integration/requests/schematic/small-undo.jsonl \
    --journal /tmp/small.journal --save-copy /tmp/small-copy                   # M8b-T7: transactions and undos, journaled
build/Release/bin/perfboard-schematic replay /tmp/small.journal              # the journal again in a new process: the same?
build/Release/bin/perfboard-schematic readability /tmp/small-copy/*.kicad_sch --overlaps   # M8b2-T3: R1 to R5 a page, JSON
```
`scripts/sch-readability.sh reference|layout|ours --label x` (M8b2-T3) runs the readability score's checks: the
worker against the spike's Python on the 19 reference pages (the spike's twentieth sheet is no page of its
project), the KiCad-free runner against the spike's S2 counts, and both fills on our own saved drawings; output
in `build/sch-readability/<label>/`.
`scripts/sch-session-check.sh` (M8b-T7) runs exit check 4 (the beacon-like design by `run`, ERC shown) and the
replay half of exit check 5 from the command line; output in `build/sch-session-check/<label>/`.
It opens a project read only, as `kicad-cli` does, and never opens a window; `save-copy` writes the sheets and the
project file into a new folder only (`src/perfboard/kicad_sch/README.md`). Exit 0, or 1 with one line on stderr, 2 for
a bad command line. Its KiCad config lives in `~/.local/share/perfboard/engine/schematic/` (or under
`$PERFBOARD_ENGINE_DATA`). Its tests are in `tests/integration/kicad_sch/` (part of `scripts/test.sh`).
`scripts/sch-crosscheck.sh` runs exit checks 1 and 2 of the M8b plan on 16 demo folders (35 projects): our netlist
against `kicad-cli sch export netlist`'s with no footprint table on either side, and save A, B, C judged by the G1
rule; it builds `perfboard-schematic`, `kicad-cli` and the modules `kicad-cli` loads first. Output, with a summary
naming every miss, in `build/sch-crosscheck/`; exit 0 only if all 16 pass. Run it on the build machine, in the side
line's checkout. `erc` runs KiCad's ERC as `kicad-cli sch erc` runs it and prints our findings as JSON (the form:
`src/perfboard/schematic/README.md`); `scripts/sch-crosscheck.sh --erc` runs exit check 3 on the same 35 projects
(our counts by type, severity and exclusion against `kicad-cli sch erc --severity-all`'s, ours run twice), output in
`build/sch-crosscheck-erc/`.

**The engine's schematic sessions (M8b-T8).** `perfboard-engine serve` starts `perfboard-schematic serve-pipe` for
each schematic session (`OpenSession` with `new_schematic` or `schematic_project_path`), from its own `bin/` folder, and
talks to it in JSON lines over its standard input and output (the protocol: `src/perfboard/kicad_sch/README.md`, "The
pipe protocol"); the worker's standard error is the engine's. So build both before serving schematics:
`cmake --build build/Release --target perfboard-engine perfboard-schematic` (`scripts/test.sh` builds both). With no
worker beside the engine, a schematic `OpenSession` answers `SCHEMATIC_WORKER_UNAVAILABLE`; board sessions don't need it.
`perfboard-engine` still links no KiCad schematic code (the CMake check of `cmake/PerfboardKicadHalves.cmake`).

## The KiCad-free libraries alone
`scripts/test-kicad-free.sh` builds and tests `core`, `model`, `solvers`, `analysis` and the kernel library
(`perfboard_kernel`, not the Session) with their unit tests WITHOUT KiCad's build (`cmake/kicad-free/`, BACKLOG
B144): a fresh clone needs only the KiCad submodule's source (`scripts/bootstrap.sh`: its header-only nlohmann/json),
CMake, Ninja and a C++20 compiler, and runs the 195 tests in about a minute (1 min 9 s from an empty folder on this
laptop) instead of the first full build's hour. It also proves these libraries need no KiCad: that build has no
KiCad include path at all. `--build-only` skips the tests (the pre-push hook builds it, so it stays working).
Output in `build/kicad-free/`.

## Decoupling at the pin
`scripts/decoupling-check.sh [weight...]` (D1 exit check 8, D1-T10) runs One-Air-Max's heap job over gRPC with the
`decoupling` view before and after it, and prints the median and worst loop of the pairs that are no guess, the
engineer's and the search's, with the job's wire length and legal seeds. Each weight (a multiple of the
`decap_distance` default; 0: off) is one run; with none, the default. Output in `build/decoupling-check/`.

## Return paths
`scripts/return-path.sh [--engine PATH] [--label NAME]` (M5-T16, M5 exit check 22) runs `perfboard-engine hello
--no-drc` twice on the planted board `tests/boards/return-path` and compares its `return_path` block with the
known answers in that board's README: 2 gaps (a slot and a split), 1 layer change with no return near, nothing
for the four control tracks, and the same block from a second process. It needs a built engine, so it runs on
the build machine (about 2 s). Output: `build/return-path/<label>/`. Every finding is an estimate and says
what it can't know (`docs/design/physics-estimates.md`, "Return paths").

## Too thin
`scripts/too-thin.sh [--engine PATH] [--label NAME] [--currents FILE]` (M5-T17, M5 exit check 23) runs `perfboard-engine hello
--no-drc --currents tests/boards/too-thin/currents.json` twice on the planted board `tests/boards/too-thin`, and once
with no currents, and compares the `too_thin` block with the known answers in that board's README: a net given 2 A,
a 20 °C rise and 1 oz copper flags its 0.25 mm track and not its 1 mm track (it needs 0.506634 mm, equal to the nm
to Brooks and Adam's fit worked in the script), the 0.506 and 0.507 mm controls, an inner track not checked (B225),
a thin track inside its own pad "covered by its own copper: not judged", every name with no current or no copper named, every number with its source, the switch node's routed length, and
the same block from a second process. `--currents FILE` runs it with another currents file, to see it fail (EDGE_HI
at 2001 mA fails checks 2 and 4). It needs a built engine, so it runs on the build machine (about 3 s). Output:
`build/too-thin/<label>/`. Any board takes the check the same way: `hello BOARD --no-drc --currents FILE`, the file
`{"nets": [{"net", "current_ma", "temperature_rise_c"}]}` with each number as `{"value", "source": {"kind", "title",
"locator", "quote"}}` (`tests/boards/too-thin/one-air-max-currents.json`: One-Air-Max's SW1 and SW2 at 3.3 A, from
the BQ25672 datasheet). Every answer is an estimate and says what it can't know (`docs/design/physics-estimates.md`,
"Tracks too thin").

## Power loops
`scripts/power-loops.sh [--engine PATH] [--label NAME] [--saved DIR] [--no-jetson]` (M5-T14, M5 exit checks 19 and
20) runs `perfboard-engine hello --no-drc` on the core and extended boards, `tests/boards/power-loops`, Jetson and
every saved board `DIR/*/routed.kicad_pcb` (default `build/head-to-head/sk-t10c`). `hello`'s `power_loops` block
gives each switching regulator's hot loops, its switch nodes and the decoupling loops, measured from pad centres
(an estimate, not a field solver: `docs/design/physics-estimates.md`), and the property test on that board. The
script checks the known answers, 0 property exceptions on the core and extended boards, the same block from two
processes, the real boards' regulators found, and D5's second clause (the engineer's One-Air-Max at or below every
saved run). Output in `build/power-loops/<label>/` (one JSON per board, `table.md`); exit 1 if a check fails. Jetson
takes the longest to open (about a minute on the build machine); `--no-jetson` leaves it out, and its check fails.

## Phase 2: a slimmer engine (planned)
1. Use `compile_commands.json` and the compiler's dependency files from this build to list
   **exactly** which KiCad sources and headers the engine uses.
2. Replace the `pcbnew_kiface_objects` link (which includes ~350 dialog files) with a curated,
   GUI-free source list.
3. Use that list to drive a **sparse checkout** of the submodule, so agents only see engine-relevant code.
4. Keep one CI job that builds full KiCad as a safety net for our patches.
