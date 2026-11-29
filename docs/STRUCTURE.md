# Repo structure

This is the one agreed layout. New code goes where this file says. If something doesn't fit, update
this file (and add an ADR) before adding a new top-level folder.

```
perfboard/
├── CMakeLists.txt           # root of OUR build (added into KiCad's build by patch 0001)
├── CLAUDE.md                # rules for AI coding agents (hard rules at the top; not in the public repo)
├── README.md
│
├── apps/                    # programs: thin, only wiring and argument parsing
│   ├── engine/              #   perfboard-engine (Main.cpp, Hello.cpp): hello, run, replay, serve (the gRPC server)
│   ├── client/              #   perfboard-client: runs a request file against `serve` over gRPC (no KiCad);
│   │                        #   a small dev/smoke tool with its own RPC code (moves into a library if the harness needs it)
│   └── schematic/           #   perfboard-schematic (M8b-T3, ADR-0030): the schematic worker, KiCad's schematic half
│
├── src/perfboard/           # libraries: one folder = one CMake library = one namespace
│   ├── core/                #   perfboard::core      ✅ basics with NO KiCad: Result, ErrorCode,
│   │                        #                        EngineException, contracts (PB_PRECONDITION, ...), Nm, Ddeg
│   ├── kicad/               #   perfboard::kicad     ✅ KiCad's board half (with kicad_sch, the only places that
│   │                        #                        include KiCad headers): headless program, board loading, inspection,
│   │                        #                        BoardEditor (the commit wrapper), KiCad → model (ModelBuilder)
│   ├── kicad_sch/           #   perfboard::kicad_sch (M8b-T3, ADR-0030) KiCad's schematic half: the worker's headless
│   │                        #                        program, loading as kicad-cli does, KiCad's netlist, a saved copy
│   ├── model/               #   perfboard::model     ✅ (M4) OUR board model: the fast structure-of-arrays
│   │                        #                        search form, KiCad's exact pose math, a digest, first scores (no KiCad, ADR-0014)
│   ├── kernel/              #   perfboard::kernel    ✅ (M2) ops, transactions, planner, journal, Session;
│   │                        #                        later branches
│   ├── solvers/             #   perfboard::solvers   (D1-T6) the placement search; later global routing, fan-out (our own core)
│   ├── analysis/            #   perfboard::analysis  (D1-T9) net roles, decoupling pairs; (M5b) power loops, return path, too thin,
│   │                        #                        the scope and words of `Analyze` (estimates; no IR drop, heat or EMC yet)
│   ├── calc/                #   perfboard::calc      (SK-T4) the calculators, every number with its source (no KiCad, no board)
│   ├── schematic/           #   perfboard::schematic (M8b-T2, ADR-0030) the intended schematic, its netlist, the proof's compare,
│   │                        #                        a digest, a reader of KiCad's netlist text (no KiCad)
│   └── api/                 #   perfboard::api       ✅ (M3) gRPC: perfboard_api_proto (generated code), ProtoMapping,
│                            #                        PlacementMapping, AiViews, BoardThread, GrpcErrors, UnbuiltRpcs, SocketClaim,
│                            #                        AnalyzeMapping (M5-T18) (no KiCad); EngineService (+ Edits, Views, Drc, Jobs, Analyze files) + EngineServer (Zone C)
│
├── adapters/
│   └── mcp/                 # (D1-T16, ADR-0017) the MCP adapter: a Python program outside the engine that lets an AI
│                            # agent drive `perfboard-engine serve` over gRPC (code generated from proto/; uv, ruff,
│                            # mypy --strict, pytest); license pending (B30). src/headtohead/: the head-to-head
│                            # runner (D1-T17), which drives `claude -p` and the engine's command line;
│                            # src/d1demo/: D1's demo cycle and page (D1-T18), D1c's route bar (D1c-T2)
├── bench/                   # latency benchmarks and memory soak: perfboard-bench, perfboard-api-bench (over gRPC, no
│                            # KiCad) and the perfboard_bench stats library; perfboard-scoped-drc-check (M5-T7b): the
│                            # program that judges the scoped DRC against a full DRC, edit by edit
├── proto/                   # API contracts (.proto), checked with buf (rules: buf.yaml at the root)
├── tests/
│   ├── unit/<lib>/          # GoogleTest, one folder per library (no KiCad for core/model/solvers/analysis/calc/schematic)
│   ├── common/              # test helpers shared by unit and end-to-end tests, no KiCad (GenericCall: call any RPC by name;
│   │                        # CalcExamples: the calculators' worked examples, integration/requests/calc/)
│   ├── integration/<lib>/   # GoogleTest programs that load real boards through KiCad (common/: main, board list);
│   │                        # integration/api/: end-to-end tests, a gRPC client (no KiCad) driving `perfboard-engine serve`
│   └── boards/              # corpus.txt (the one test-board list) + small boards we made (< 5 MB each)
├── cmake/                   # our CMake helpers (PerfboardWarnings, PerfboardTests); kicad-free/: the KiCad-free
│                            # libraries and their unit tests built alone, without KiCad (B144)
├── patches/                 # small patches applied to KiCad (KiCad style); freerouting/: Freerouting's (FR-N;
│                            # measure/: a measuring patch, never applied)
├── packaging/               # the container image of the launch (L1-T5): make-image.sh (one script, one commit), Dockerfile,
│                            # the entry point, check-image.sh with mcp_check.py (the proof an image must pass); spike/: throwaway scripts of the launch spikes
├── scripts/                 # install-deps, bootstrap, build, test, lint, smoke, bench, corpus-boards, drc-crosscheck, render-crosscheck, scoped-drc-check, sch-crosscheck (with sch-crosscheck.py and, for `--erc`, sch-crosscheck-erc.py), roundtrip-check, get-open-boards, launch-boards, kicad-open-check (with kicad_board_facts.py, which runs inside KiCad's own container images), decoupling-check, power-loops, return-path, too-thin (M5b's estimates on their known-answer boards), vs-kicad (with timing-rule.py), test-kicad-free, upgrade-ab, get-buf, get-freerouting, get-calc-sources, mcp-setup, head-to-head, d1-cycle, d1-demo, route-bar, loom-count, loom-ab, loom-tune, loom-vias, cross-check-inputs
├── docs/                    # STRUCTURE, CODING_STANDARD, GIT_CONVENTIONS, build, architecture; adr/, design/,
│                            # learn/, research/, upstream/ (reports for KiCad's and Freerouting's issue trackers);
│                            # public/ (the user's pages: in the public repo the README and docs/*.md); the
│                            # project's own plans and session notes stay out of the public repo
├── third_party/kicad/       # KiCad submodule (read-only)
└── .githooks/ .github/ .clang-format .clang-tidy buf.yaml
```
✅ = exists today. Folders marked with a milestone (M2, ...) are created by that milestone; git
doesn't keep empty folders, so they don't exist until they have code. The harness (AI orchestration)
is a separate program that stays out of the GPL engine (ADR-0002), in a repository of its own. `adapters/` holds programs outside the engine that talk to it only
over gRPC (ADR-0017): nothing in `adapters/` includes, links or imports engine code, and the engine never depends
on them.

## Layer rule (enforced by the build)
Arrows mean "may use". Nothing points upward.

```
apps/engine ─► api ─► kernel ─► kicad ─► (KiCad libraries)        (all under src/perfboard/)
                                  kicad ─► model   (the adapter builds the model, M4-T5)
apps/client ─► api (perfboard_api_proto + perfboard_api only: no KiCad); bench/ApiBench the same
                        │         ├─► model ─► core
                        │         ├─► solvers ──► model ─► core   (the Session runs the placement search, D1-T7)
                        │         ├─► analysis ─► model ─► core   (the job's decoupling pairs, D1-T10)
                        │         │   analysis ─► calc              (M5-T17: the track-width calculator)
                        │         └─► core
                        ├─► analysis ─► model ─► core              (the api's views, D1-T9)
                        └─► calc ─► core                           (the calculators, SK-T4; the api's Calculate, SK-T7)
schematic ─► core                                                  (M8b-T2: no KiCad)
apps/schematic ─► kicad_sch ─► (KiCad's schematic libraries)       (M8b-T3, ADR-0030: a program of its own)
                  kicad_sch ─► schematic ─► core
```
- `core` and `model` know nothing about KiCad, the network or files.
- `solvers` and `analysis` work only on `model` types. That means they can be tested and benchmarked
  without KiCad, and they follow our coding standard fully. `analysis` also uses `calc` (M5-T17: the too-thin check
  asks the track-width calculator, so the width is the calculator's own, not a second formula); `calc` uses only
  `core`, so the two never loop.
- `calc` uses only `core`: a calculation needs no board and no model, so the `Calculate` RPC answers without a
  session (ADR-0018).
- `schematic` uses only `core`: the intended schematic and the proof are plain data and plain math (ADR-0030). Like `kernel`,
  it uses KiCad's bundled header-only nlohmann/json, PRIVATE and SYSTEM, for the worker's ERC JSON (`ErcJson`, M8b-T4).
- `kernel` uses `model`: the Session keeps the model in sync, the transaction planner reads it, and
  `MakePlacementTransaction` turns model poses back into a transaction (M4). It uses `solvers` too: the
  Session runs a placement job on its model and commits only the winner (D1-T7); and `analysis`, for the
  decoupling pairs a job pulls together unless the caller gives its own (D1-T10), and for `Analyze`'s three
  estimates (M5-T18: `kernel/Analysis.*`, KiCad-free, picks the scope; `SessionAnalyze.cpp`, in the Session, reads
  the model, the copper and the pads).
- `api`'s views may use `analysis` on the Session's model (D1-T9: the decoupling view; M5-T18: `AnalyzeMapping` takes
  each estimate's words from `analysis::EstimateWords`), and its `Calculate` uses
  `calc` (SK-T7); `perfboard_api` links `perfboard_analysis` and `perfboard_calc`, PRIVATE, still no KiCad.
- Only `kicad` (KiCad's board half) and `kicad_sch` (its schematic half, ADR-0030) include KiCad. If you need a KiCad
  header anywhere else, the design is wrong. `kicad` may use `model` (it builds the model from a KiCad board); `model`
  never uses `kicad`. `kicad_sch` may use `schematic` (it reads KiCad's netlist into a design).
- **The two halves never meet in one program:** KiCad's board and schematic code share class names with different
  code, and each needs its own `Kiface()`. A program uses `kicad` (made with `perfboard_add_kicad_program()`) or
  `kicad_sch` (made with `perfboard_add_kicad_sch_program()`), never both; configuring stops if any target of our build links
  both halves, directly or through another library (`cmake/PerfboardKicadHalves.cmake`). The engine reaches the schematic
  through the worker program, `perfboard-schematic`: `kernel::SchematicWorker` (KiCad-free) is its only link to it,
  JSON lines over two pipes (M8b-T8).
- `api` is the only place that knows about gRPC and protobuf. Its generated-code library `perfboard_api_proto`
  links no KiCad, so clients and unit tests (`tests/unit/api`) can use it alone; the service links the kernel.
  Like `kernel`, `api` may include `kicad`'s plain public headers (e.g. `BoardMetrics`, `BoardViews`); `perfboard_api` links no KiCad.
  Like `kernel`, `perfboard_api` uses KiCad's bundled header-only nlohmann/json, PRIVATE and SYSTEM (the AI views, M3-T8); no
  public `api` header includes it. It uses KiCad's bundled header-only picosha2 (MIT) the same way, for `Calculate`'s
  `calc_id` (SK-T7).
- `apps` contain no logic, only wiring. They may use nlohmann/json (KiCad's bundled copy, as a
  SYSTEM include) to format command-line output; once `api` exists, mapping results to output moves there.
- `kernel` may use the same nlohmann/json for its M2 command-line codec (`JsonCodec`): PRIVATE and SYSTEM,
  never in a public kernel header.

**How the build enforces it:** each library links only the libraries it may use, and only
`perfboard_kicad` and `perfboard_kicad_sch` see KiCad's include folders. Every program or test that uses KiCad is made
with `perfboard_add_kicad_program()` (the board half) or `perfboard_add_kicad_sch_program()` (the schematic half),
which compile its code where KiCad's headers can't be reached; a KiCad or wx include anywhere outside
`src/perfboard/kicad` and `src/perfboard/kicad_sch` fails to compile. Folders with no KiCad
code (`core`, `model`, `solvers`, `analysis`, `calc`, `schematic`, `kernel`, `tests`) and every folder that holds a
program (`apps/engine`, `apps/client`, `apps/schematic`, `bench`, `tests/integration`) clear the include paths and defines they would inherit from KiCad's
build (`set_directory_properties(... INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "")`);
`perfboard_add_kicad_program()` and `perfboard_add_kicad_sch_program()` refuse a folder that didn't.
Integration tests (`tests/integration/<lib>/`) may use `kicad` and `core`, like an app, never KiCad
itself (`tests/integration/kicad_sch/`: `kicad_sch`, `schematic` and `core`, with its own main, never `kicad`); the kicad integration test also links `solvers` (M7-T4: its drawing test takes connections from `NetTrees`). `kernel` may include `kicad`'s plain public headers (structs such as `PlacementChange`), but
`perfboard_kernel` links only `core`, `model`, `solvers` (the Session runs the placement search, D1-T7) and
`analysis` (a job's decoupling pairs, D1-T10), so its
unit tests link no KiCad; the Session, which calls
`BoardEditor`, is the separate object target `perfboard_kernel_session` (`perfboard_use_kernel_session()`). In
`bench/`, the benchmark program may use `kernel` (the Session, via `perfboard_use_kernel_session()`), `solvers`,
`model`, `kicad` and `core`, like an app; its stats library (`perfboard_bench`) may use `core` only. One program in
`bench/`, `perfboard-scoped-drc-check` (M5-T7b), also compiles the scoped DRC's edit maker and judge from
`tests/integration/kernel/` (`ScopedDrcOracle.*`, `ScopedDrcJudge.*`), so the tests and the program judge with one
code. Nothing else in `bench/` or the engine may take code from `tests/`.

## Files inside a library
- `PascalCase.hpp` / `PascalCase.cpp` side by side, **one main class per file**, named after the class.
- Libraries live in `src/perfboard/<lib>/`, and `src/` is the include root, so headers are always
  included as `#include "perfboard/<lib>/X.hpp"`.
  - **Why the extra `perfboard/` level:** KiCad has its own `core/` and `kicad/` folders on the include
    path (e.g. `<core/profile.h>`). The `perfboard/` prefix makes our includes impossible to confuse with KiCad's.
- CMake library targets are named `perfboard_<lib>` (e.g. `perfboard_core`, `perfboard_kicad`).
- Programs are built into one place: `build/<type>/bin/` (e.g. `build/Release/bin/perfboard-engine`).
- No file over ~400 lines, no function over ~60 lines, without a reason in a comment.
- Every library has a `README.md`: what it does, what it may depend on, and its main types.
- Exception: `bench/` is not under `src/`. It holds the benchmark program and its small stats
  library `perfboard_bench` (namespace `perfboard::bench`, included as `"TimingStats.hpp"`, unit-tested
  in `tests/unit/bench`). See `bench/README.md`.
