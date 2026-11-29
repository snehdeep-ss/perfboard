# api

The engine's gRPC API: the **only** place that knows gRPC and protobuf (docs/STRUCTURE.md). Decision
record: ADR-0013 (gRPC from Ubuntu's packages, one session per process, one board thread).

- **Status (M3 done, 2026-10-14):** the server runs (`perfboard-engine serve`): sessions (`OpenSession`, `CloseSession`,
  `GetSessionInfo`, `GetMetrics`), edits (`Apply`, `Undo`, `GetJournal`: the exact journal line
  `perfboard-engine run` prints) and a full DRC (`RunDrc`: sorted findings, each with every item KiCad names and
  their nets (M5-T5), the board's own exclusions apart in `excluded_findings`; the library checks against the
  project's own footprint table, with parts whose library can't be used in `libraries_not_checked` (each with a fixed
  reason, the same on every machine: M5-T13, B449), and the two
  library types in `disabled_rules` only then (M5-T6); `GetMetrics` has the DRC counts only while the head is the revision checked;
  M5-T15 (B254): `GetMetrics` and `SessionInfo.metrics` also count the pours (`zone_count`, `filled_zone_count`) and the
  parts with copper beyond their pads (`parts_with_copper`), at each ask; an `ApplyResult`'s metrics leave them unset;
  M5-T8b: with `items` or `region`, a scoped DRC of those parts, whose report lists the types it checked and those
  it didn't with the reason, and says findings with pours weren't looked at; every report has `scope`,
  `checked_types` and the estimated courtyard overlaps of parts with no courtyard, `estimated_findings`; since M5-T13 not
  for a part with no pad or one plated through pad, B600). **After
  edits the DRC checks the zone fills of the last refill or route** (or the file's), and every report says how old
  they are (`pours`): findings near moved parts can be wrong either way until a refill (M5-T10: `Apply` with
  `checks.refill_zones`, alone or after ops; `ApplyResult.refill`, a `RefillReport`; refused tied pours answer
  `ZONES_TIED`). `Query` answers the AI views: footprints (by refdes / uuid, by net, group or
  rule area since M4-T10, or by region), a net, every unrouted connection, and the regions view (rule areas,
  groups and sheets, M4-T10; read from our board model) (format: `docs/design/ai-views.md`). `Render` (D1-T3) answers a
  picture of the board, PNG or SVG (`kicad::BoardRenderer`): the whole board with every footprint by default, or a
  region; layers by KiCad's layer number (default F.Cu, B.Cu, F.Silkscreen, Edge.Cuts); `width_px` (default 1,600;
  the real size, dpi, layers and region come back, with a one-line `summary`). The 3D view answers
  `UNSUPPORTED_VIEW`; the schematic view is a schematic session's (M8b-T8, below). D1-T15 (`RenderMapping.*`): `highlight_nets` (at most 8; a name the board doesn't have answers
  `UNKNOWN_NET` with the closest names, `ClosestNames.*`; B837: a net name in KiCad's form or as people read it,
  `BoardNetName`, used at the door of every request that names a net; B848: the shown form of a name two nets
  share is refused, `AMBIGUOUS_NET` with both in KiCad's form (`NetsReadingAs`), and `OpenFacts.read_alike_nets`
  names such nets at open (`ReadAlikeNetNames`)), `annotate_findings` (DRC errors, at most 100),
  `mark_decoupling` and `mark_fixed_parts`; the summary says what was marked, and `findings_marked` / `drc_errors`
  count the DRC marks. `Query.decoupling` (D1-T9) answers the
  power and ground nets and the decoupling pairs, each with its reason (`docs/design/ai-views.md`). A render never edits the board, so a
  failed one leaves the session usable. `OptimizePlacement` (D1-T8) runs a placement job (the proto's
  `PlacementJob`, the same names as `run`'s `optimize_placement`): a stream of `Progress` events (every 250 ms:
  the fraction of tries done, "searching: 3 of 8 seeds done", the cheapest legal seed so far), then one `JobDone`
  with the `ApplyResult` of the winner's single revision (or the refusal: `PLACEMENT_NOT_LEGAL`, `INVALID_JOB`,
  `UNKNOWN_SCORE_TERM`, `JOB_CANCELLED`, the planner's codes) and the `PlacementReport`. A cancelled call cancels
  the search and commits nothing (a cancel after the search has finished is too late: the winner is committed);
  so does a stop of the server (SIGTERM), which therefore never waits for a long job. `candidates_to_return`
  above 1 and `strategy_labels` answer `UNSUPPORTED_FIELD` (branches, M6). `Route` (D1-T14) runs the route step
  (the proto's `RouteJob`, the same names as `run`'s `route`): Loom, our own router, by default (M7b-T16; M7-T6,
  ADR-0020; it keeps or clears the board's tracks and never rips them up, `allowed_layers` its layers; M7b-T8: `loom_fallback` turns its fallback on or off, unset: the engine's default (off),
  which the journal's route entry records), or with `router: "freerouting"` Freerouting through the session's
  launcher (`serve` passes `build/tools`'s, B152); a `Progress` event every 250 ms ("routing (export, Freerouting, import): 12 s", or
  "copy, Loom's drawing, import"; neither router reports progress of its own yet: B316), then one `JobDone` with the
  `ApplyResult` of the ROUTE revision (or the refusal: `ROUTER_UNAVAILABLE`, `ROUTER_TIMEOUT`, `ROUTER_FAILED`,
  `JOB_CANCELLED`, `INVALID_JOB`, ...) and the `RouteReport` (Loom's: `tracks_sha256` instead of the session's; both:
  `refill_ms`). M7b-T9: a Loom route's report has `loom` (`LoomCounts`: what the first pass, the passes and the
  fallback drew, what Loom counts as left (`failed` + `not_tried`), what its own check refused and why, the
  vias cleaned, the passes, tries and searches; `RouteMapping`'s `ToProto(LoomStats)`), and the times
  `first_pass_ms` and `search_ms`. `loom.cross_check` (pieces and differences, counted; the list stays in
  `run`'s line) is set only when the server was started with `serve --loom-cross-check`
  (`ServiceOptions::isCrossCheckingLoom`, for every session). A call cancelled before the route is taken in stops the router and changes nothing. `nets`,
  `classes` (M7b, B308) and more than one candidate (M6) answer `UNSUPPORTED_FIELD` as a gRPC error before anything
  runs. The Session's own refusals come back in `JobDone`'s `ApplyResult` (gRPC status OK): `allowed_layers` or
  `loom_fallback` with Freerouting (`UNSUPPORTED_FIELD`), and with Loom a layer that isn't copper or is named twice (`INVALID_JOB`). Known limit (BACKLOG B102, until
  D1-T11): after some edits the `ratsnest_length_nm` KiCad reports can differ between sessions of one server
  (RoyalBlue); the placement itself never reads it. `GetSessionInfo` reports the
  journal's entries and estimated bytes; `serve --max-journal-entries N` (default 20,000) caps a session,
  after which Apply and Undo answer `transaction_error` `JOURNAL_FULL`; `serve --max-journal-mb N` (L1-F2,
  default 600) caps the journal's estimated bytes the same way (the next change once it holds that much; an undo
  gets a quarter more; the kernel README says why). `Calculate` (SK-T7) runs the calculators
  (`perfboard_calc`, `docs/design/calculators.md`) with no session and no board, on the gRPC thread that receives
  it, so it answers while a placement or a route runs (0.1 to 0.5 ms during one); a refusal is `UNIMPLEMENTED` or
  `INVALID_ARGUMENT` with an `ErrorInfo` whose `input` names the input, and every answer carries a `calc_id`
  (SHA-256 of the method version and the typed request). `Analyze` (M5-T18) gives the physics estimates on the board
  at the head (`kernel::Session::Analyze`): the power loops, the return paths and the tracks too thin for the
  currents the request gives, on the whole board, a region or the parts and nets named (the scope picks findings;
  each analysis runs on the whole board); it reads only, and says when the fills it read are stale. Every RPC not built yet (the ones listed in `UnbuiltRpcs.cpp`)
  answers `UNIMPLEMENTED` **with** an `ErrorInfo`: code `NOT_IMPLEMENTED`, hint naming the milestone that
  plans it (`planned for M6 (placement search)`). `apps/client` (`perfboard-client`) drives a server with a request file (a `render` line writes the
  picture to a file the client names).
- **M8b-T8: schematic sessions** (ADR-0030; the rules: "M8b-T8: the API rules" in
  `docs/plan/milestones/M8b-schematic-engine.md`). `OpenSession` with `new_schematic` (a name for the exported files)
  or `schematic_project_path` (a root `.kicad_sch`, a `.kicad_pro` or a project folder inside the board root, opened
  read only: `READ_ONLY_PROJECT` for edits) starts the schematic worker, `perfboard-schematic serve-pipe`, from the
  engine's own folder (`ServiceOptions::schematicWorker`; missing: `SCHEMATIC_WORKER_UNAVAILABLE`), through
  `kernel::SchematicWorker`; the engine talks to it in JSON lines (`src/perfboard/kicad_sch/README.md`, "The pipe
  protocol") and links no KiCad schematic code. Built on it: `ApplySchematic` (the worker's planner, drawing and proof;
  a refusal is a normal answer: `transaction_error`, op errors, the proof's findings in `new_findings`, the
  `PWR_FLAG`s in `pwr_flags`, each new part's `reference`), `RunErc` (a `CheckReport`: findings with `sch_items` and
  `sheet_path`, counts, exclusions apart, the project's disabled checks in `board_disabled_rules`, the checks the
  worker can't run in `engine_skipped_rules` and `types_not_checked` with `NEEDS_FOOTPRINTS`;
  `fail_on_disabled_rules`: `RULES_DISABLED`), `Query.sheet` (B52: the sheet view's JSON, `UNKNOWN_SHEET`), `Render`
  `VIEW_SCHEMATIC` (one whole sheet, PNG or SVG, by KiCad's plotter; the board's fields refused), `Undo` (a replay of
  the worker's journal, 300 s limit; `intent` and `checks` refused), `Export` `"kicad"` (the sheets and the
  `.kicad_pro`, a new schematic's root files named after it; `kicad_target` refused), `GetJournal` (the worker's
  journal text, with the `committed_unix_ms` the engine records at each commit, beside it), `GetSessionInfo` (`kind`, `revision`, `journal_entries`, `is_read_only`) and
  `CloseSession`. A board RPC on a schematic session, or a schematic one on a board session: `FAILED_PRECONDITION`,
  `WRONG_SESSION_KIND`. A worker that dies (or runs past its call's time limit, 60 s; 120 s for the open) ends the
  session: `WORKER_DIED` (`FAILED_PRECONDITION`; `WORKER_TIMEOUT` is `DEADLINE_EXCEEDED`) for that call and every
  later one, while the engine stays up and `CloseSession` works. Files: `SchematicMapping` (proto ↔ the worker's JSON
  forms, KiCad-free, tested in `tests/unit/api/SchematicMappingTest.cpp` against the worker's own writers) and
  `EngineServiceSchematic.cpp` (the handlers); end to end in `tests/integration/api/SchematicApiTest.cpp`. New codes:
  `WRONG_SESSION_KIND`, `SCHEMATIC_WORKER_UNAVAILABLE`, `SCHEMATIC_NOT_FOUND`, `SCHEMATIC_OUTSIDE_ROOT`,
  `BAD_SCHEMATIC_PATH`, `SCHEMATIC_LOAD_FAILED`, `BAD_SCHEMATIC_NAME`, `UNKNOWN_SHEET`, and the kernel's
  `WORKER_DIED`, `WORKER_TIMEOUT`, `WORKER_BAD_ANSWER` (also when the engine can't read an answer: the session is
  then lost), `REQUEST_TOO_BIG`, `REQUEST_NOT_ONE_LINE`. The board path and the schematic path go through one check
  against the board root (`RootPaths.*`).
- **L1-T10 (B667): what the engine is.** `EngineFacts` (no KiCad): perfboard's version label and the source address
  (the root `CMakeLists.txt`, through the engine's build stamp), the engine's and KiCad's commits, and KiCad's own
  facts (`kicad::KicadFacts`: its version by name, the newest board file version it reads, the releases `Export`
  writes for). The engine program gathers them once; every `SessionInfo` (a board's or a schematic's) carries them
  as `engine_facts` (`ToProto`), and `perfboard-engine --version` prints them (`VersionLines`). Tested in
  `tests/unit/api/EngineFactsTest.cpp`; the real engine's facts against its `--version` in `SessionsTest`.
- **Files:** `ProtoMapping` (proto ↔ kernel types), `PlacementMapping` (a placement job and its report, D1-T8),
  `CalcMapping` (a `Calculate` request on the calc library: the request's form, the six calculators both ways, the
  refusals and the `calc_id`, SK-T7),
  `RouteMapping` (a route job and its report, D1-T14),
  `DrcMapping` (M5-T8b: `RunDrc`'s scope into the kernel's `DrcScope`; a full or scoped report's `scope`,
  `checked_types`, `types_not_checked` with each reason in words, `scope_parts`, `pour_findings_not_checked`, and the
  estimated overlaps from `perfboard_analysis`; M5-T9: `AddEditCheck`, an Apply's, Undo's or placement job's check of
  its edit into `ApplyResult`: `new_findings`, `changed_findings`, `resolved_findings` without the excluded ones,
  and `check`, an `EditCheckReport` with the scoped report of the edit (`CHECK_SCOPE_EDIT`), the excluded ones apart,
  the per-net unconnected changes and the counts; every report, `DesignMetrics` and `ApplyResult` carries `pours`,
  the pours' age, and a `Render` summary says it in words, `PoursSummary` in `RenderMapping`),
  `AnalyzeMapping` with `AnalyzeReports.cpp` (M5-T18: `Analyze`'s request into the kernel's `AnalysisAsk`, the kinds
  not built refused with `UNSUPPORTED_ANALYSIS`; the answer, one `AnalysisReport` per kind in `AnalysisKind`'s order,
  each with its estimate's own words as fields, `analysis::EstimateWords`; no map, so the same answer gives the same
  bytes, B37),
  `DecouplingView` (the decoupling view, D1-T9, from `perfboard_analysis`), `ViewJson` (what every view writes the
  same way: mm, capping, bytes), `AiViews` (the compact JSON views, M3-T8), `BoardThread` (runs every job on the one thread that
  loaded the board), `GrpcErrors` (call-level errors and their codes), `UnbuiltRpcs` (the table of RPCs not built yet and their
  milestones, and the service base that answers them), `EngineService` (the RPCs: sessions in `EngineService.cpp`,
  edits in `EngineServiceEdits.cpp`, Query / Render in `EngineServiceViews.cpp`, RunDrc in `EngineServiceDrc.cpp`
  (M5-T8b: full or scoped), OptimizePlacement and
  Route in `EngineServiceJobs.cpp`, Export in `EngineServiceOutputs.cpp` (D1-T17d; L1-T3: `kicad_target`, the
  board for an older KiCad, its report mapped to `KicadDowngrade`; a refusal is an OK answer), Calculate in
  `EngineServiceCalc.cpp` (SK-T7), Analyze in `EngineServiceAnalyze.cpp` (M5-T18)),
  `EngineServer` (start, serve, clean shutdown; it holds its socket path through a `SocketClaim` for its whole
  life, M5-T13, B450: an exclusive lock on `<socket>.lock` (never deleted), taken before anything else, so a second
  engine on the same path is refused (`k_Conflict`) even when both start at the same moment; then a socket file left
  by a crash (connect: refused) is removed, one another engine listens on is refused, and any other answer (no
  permission, ...), a symlink, another kind of file or a path too long for a socket is refused with nothing removed:
  two engines of one user can't meet on one path; no KiCad, tested in `tests/unit/api/SocketClaimTest.cpp`), `LastResortStop` (B601: after a stop request, if the engine has not ended within `ServerOptions::stopGrace`, 30 s, it ends at once with exit code 4, its socket file removed; no KiCad, tested in `tests/unit/api/LastResortStopTest.cpp`).
- **Thread model (ADR-0013):** gRPC answers on its own threads; every handler checks its request there (no
  KiCad), then hands the board work to the `BoardThread` (the main thread, which started KiCad) and waits.
  `Calculate` has no board work: it answers on its own thread and never waits for the board thread.
  `OptimizePlacement` and `Route` wait differently: they start the board work from a helper thread and meanwhile
  write progress (a placement's from its `solvers::SearchControl`, a route's with the router's running time); a
  cancelled call, a broken stream or a server stop cancels the search or stops the router. A stop is seen between board jobs: place and route jobs are cancelled at the stop and end within moments; any other call still running (a full DRC, an export, a picture) runs on, and if the engine has not ended 30 s after the stop it ends anyway with exit code 4 and that call loses its answer (`LastResortStop`, B601). No user file is half-written: the engine returns bytes and the adapter writes the files.
  One call at a time per session. One open session per process (M3-Q1).
- **Errors (M3-Q4):** a refused transaction is a normal answer (`ApplyResult.transaction_error`, status OK).
  On purpose, a wrong `branch_id` is a refused transaction in `Apply` (the planner's `UNKNOWN_BRANCH`, as in
  M2) but a call-level `NOT_FOUND` + `UNKNOWN_BRANCH` in `Undo` and `GetMetrics`; a malformed `Apply` is
  checked before its session ID, so it gets `INVALID_ARGUMENT` even with a wrong session.
  A problem with the call itself gets a gRPC status AND an `ErrorInfo` (stable code + hint) in the trailing
  metadata key `perfboard-error-bin` (`GrpcErrors.hpp`: `ErrorStatus`, and `ErrorInfoOf` for clients). Codes
  so far: `SESSION_OPEN`, `UNKNOWN_SESSION`, `UNKNOWN_BRANCH`, `SESSION_BROKEN`, `BOARD_OUTSIDE_ROOT`,
  `BOARD_NOT_FOUND`, `BAD_BOARD_PATH`, `BOARD_LOAD_FAILED`, `UNSUPPORTED_FIELD`, `UNSUPPORTED_SEED`,
  `ENGINE_VERSION_MISMATCH`, `SERVER_STOPPING`, `JOURNAL_TOO_BIG`, `UNSUPPORTED_SCOPE` (M5-T8b: a track, via, net,
  group or region name in a DRC scope), `EMPTY_SCOPE` (M5-T8b: a DRC region no part meets), `RULES_DISABLED`,
  `DRC_FAILED`, `REPORT_TOO_BIG`, `UNSUPPORTED_QUERY`, `EMPTY_QUERY`, `UNKNOWN_NET`, `AMBIGUOUS_NET` (B848), `BAD_REGION`, `BAD_MAX_ITEMS`,
  `VIEW_TOO_BIG`, `NOT_IMPLEMENTED`, `UNSUPPORTED_VIEW`, `BAD_WIDTH`, `BAD_RENDER`, `RENDER_FAILED`,
  `IMAGE_TOO_BIG`, `NO_FORMAT`, `EXPORT_TOO_BIG`, `EXPORT_FAILED` (D1-T17d), `INTERNAL`; `OPEN_FACTS_FAILED` (L1-T4) is no call error: it
  is `SessionInfo.open_facts.read_error` when the facts at open could not be read, and the open succeeds; and the planner's `STALE_REVISION` for a
  `CloseSession` whose `expect_revision` is not the head (D1-T17d); plus `ProtoMapping`'s `BAD_ENUM`,
  `EMPTY_OP_KIND`, `EMPTY_REF` for a malformed transaction (`INVALID_ARGUMENT`). Every `UNIMPLEMENTED` carries one. If KiCad
  fails inside a call, the session is marked broken and only `CloseSession` works. Exceptions: a DRC that stops
  part-way (`DRC_FAILED`), a render that fails (`RENDER_FAILED`) and an export that fails (`EXPORT_FAILED`) leave the
  session usable, since none of them edits the board.
- **Safety:** local only (`unix:<absolute path>` or `127.0.0.1:<port>`, M3-Q8); board paths (a relative one
  is taken inside `--board-root`) are made canonical, symlinks resolved, and must lie inside `--board-root`; session IDs are random UUIDs from our own generator, never
  KiCad's seeded one and never in a journal (M3-Q12). Message limit: 64 MB each way by default
  (`--max-message-mb`; gRPC's own receive default is 4 MB).
- **`ProtoMapping.hpp`:** proto messages ↔ kernel types, pure functions (no KiCad, no gRPC). A DRC finding's
  `drc_items` (B723: each item's kind, KiCad's words, lock, and a pour's `fill_pending` from the pours' age the
  caller gives) are filled in `FillFinding`, the one place every finding is made. Into the kernel
  it checks what proto3 allows but the kernel can't take (`BAD_ENUM`, `EMPTY_OP_KIND`, `EMPTY_REF`) and
  leaves the rest to the planner, exactly like the command line's JSON reader: a unit test checks both
  readers give the same request on every request file.
- **RPCs not built yet (M4-T12):** `UnbuiltRpcs.cpp` holds the one table (`PlannedRpcs()`: RPC name → plan, in
  the proto's order, milestones from `docs/plan/ROADMAP.md`). `UnbuiltRpcService` overrides each of them to
  answer `NOT_IMPLEMENTED`; `EngineService` derives from it and overrides the RPCs the engine builds. **When a
  milestone builds an RPC:** add its handler to `EngineService`, delete its override from `UnbuiltRpcService`
  and its row from the table. Two tests keep this honest: `tests/unit/api/UnbuiltRpcsTest.cpp` (every row names
  a real RPC, once; every row answers through its own handler) and the end-to-end suite `Unbuilt` (every RPC of
  the proto is either in the table and answers `NOT_IMPLEMENTED`, or is built and does not answer
  `UNIMPLEMENTED`: a new RPC in the proto with no row fails it).
- **CMake targets:** `perfboard_api` (static: `ProtoMapping`, `PlacementMapping`, `RouteMapping`, `DrcMapping`, `AiViews`, `DecouplingView`,
  `ViewJson`, `BoardThread`, `GrpcErrors`, `UnbuiltRpcs`, `SocketClaim`; links `perfboard_analysis` privately, and
  `perfboard_api_proto` and `perfboard_kernel`, no KiCad: unit-tested in `tests/unit/api`);
  `perfboard_api_service` (object target: `EngineService`, `EngineServer`; they call `kernel::Session`, so a
  program uses it with `perfboard_use_api_service()` after `perfboard_use_kernel_session()`); and
  `perfboard_api_proto` (static library): the C++ messages and gRPC stubs generated from
  `proto/perfboard/engine/v2/perfboard_engine.proto` at build time (`protoc` + `grpc_cpp_plugin`), into
  `build/<type>/perfboard/src/perfboard/api/generated/perfboard/engine/v2/`. Not our code: compiled without our strict
  warnings; its headers are SYSTEM for our code.
- **May depend on:** gRPC and protobuf (the system protobuf KiCad also uses: one copy per process).
  `perfboard_api_proto` links **no KiCad**, so clients (later `perfboard-client`) and unit tests
  (`tests/unit/api`) use it on their own.
- **Include as:** `#include "perfboard/engine/v2/perfboard_engine.pb.h"` (messages) or
  `"perfboard/engine/v2/perfboard_engine.grpc.pb.h"` (the `EngineService` service); namespace `perfboard::engine::v2`.
- **Proto rules:** from M3 on a client exists, so never reuse or renumber a field; retire one with
  `reserved` (as `atomic` was). `scripts/lint.sh` runs `buf lint` on `proto/` with buf's full STANDARD rules
  (pinned `buf`, M3-Q10): one `<Rpc>Request`/`<Rpc>Response` per RPC (most wrap a domain message such as
  `Transaction` or `ApplyResult`), enum values prefixed with their enum's name, files in folders named
  after their package (M3-T13).
- **gRPC source:** Ubuntu's system packages (`libgrpc++-dev`, `protobuf-compiler-grpc`, in
  `scripts/install-deps.sh`), found with `find_package(gRPC CONFIG REQUIRED GLOBAL)`.
