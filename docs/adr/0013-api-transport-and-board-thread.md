# ADR-0013: The engine API: gRPC from Ubuntu's packages, one session per process, one board thread
- Status: accepted (2026-10-14, when M3 closed; proposed 2026-10-13 by the M3-T2 spike)
- Date: 2026-10-13

## Context
M3 puts the engine behind `proto/perfboard/engine/v2/perfboard_engine.proto` so the AI harness (a separate program,
ADR-0002) can drive it. Three questions had to be answered before writing the server:
1. **Which transport, and from where?** Our engine already loads protobuf: KiCad's own API messages
   (`libkiapi.so`, built shared "because the protobuf messages can only be initialized once",
   `third_party/kicad/api/CMakeLists.txt:75`) with the system `libprotobuf.so.32` (3.21.12, found by
   CMake's `FindProtobuf`, `third_party/kicad/CMakeLists.txt:882-925`). A second protobuf in the same
   process would clash. Ubuntu 24.04's gRPC 1.51 is built against that same protobuf.
2. **How many boards per process?** KiCad has process-wide singletons; ADR-0004 already says one
   board per worker process, and `kicad-cli api-server` holds one project at a time
   (`kicad/cli/command_api_server.cpp:93-96`).
3. **Which thread does KiCad's work?** KiCad's item-ID generator is per thread
   (`common/kiid.cpp:43-50`, `thread_local`), and `BoardLoader` seeds it on the loading thread
   (ADR-0012). gRPC's sync server runs each call on any thread of its pool. KiCad's own API server
   queues requests to its main thread (`common/api/api_server.cpp:241-259`).

## Decision
1. **gRPC, from Ubuntu's packages** (`libgrpc++-dev`, `protobuf-compiler-grpc`, in
   `scripts/install-deps.sh`), with the **sync** server API. Never build gRPC ourselves (it would bring
   its own protobuf). Generated code is its own library, compiled without our strict warnings.
2. **One open session per engine process** (user decision M3-Q1). A second `OpenSession` is refused.
   Many boards = many processes, started later by a session router (BACKLOG B17).
3. **All KiCad work on one "board thread"** (the main thread; user decision M3-Q2). gRPC threads only
   hand a job to it and wait for the result. One call at a time per session: a long DRC makes a later
   call wait.
4. **Session IDs are random UUIDs** (user decision M3-Q12), made by our own generator, never by KiCad's
   seeded `KIID`, and never written into a journal or any result the determinism tests compare.

## Evidence (M3-T2 spike, `perfboard-grpc-spike`, cm5, i5-9300H, Release)
- `ldd` shows one `libprotobuf.so.32` next to `libkiapi.so`; no "already exists in database" error at
  start-up: our `perfboard.engine.v2` messages and KiCad's `kiapi.*` live side by side.
- `find_package(gRPC CONFIG)` works; its config finds protobuf through `FindProtobuf`.
- Small call (`GetMetrics`), 10,000 calls: Unix socket p50 0.27 ms, **p99 0.44 ms (median of 5 runs)**;
  TCP 127.0.0.1 p50 0.24 ms, p99 0.34–0.40 ms (2 runs). Hand-over to the board thread alone: p99 0.04 ms.
  1 MB reply: p99 1.66 ms (median of 5). Decision rule was p99 ≤ 1 ms.
- 1,000 seeded transactions run on the board thread while one client made 20,000 gRPC calls over TCP:
  the journal is byte-identical to `perfboard-engine run`'s (header build IDs left out). Calls that
  arrive while the board thread is busy wait for it (p99 14.9 ms in that run): the expected cost of
  point 3. Those transactions create no items, so KiCad's per-thread ID generator (the reason for the
  board thread) was not exercised yet: BACKLOG B35.
- gRPC server start 2–5 ms warm (31 ms cold); the program is ~2.2 MB larger; generating and compiling
  the proto code takes about a minute.

## Consequences
+ One protobuf, no KiCad patch, KiCad's own threading pattern; the harness gets a standard gRPC API in
  any language.
+ Results stay exactly as the command line gives them (same journal).
− We depend on Ubuntu's gRPC 1.51 (old, but enough for unary calls); a KiCad upgrade that needs a newer
  protobuf would break the shared-protobuf rule (checked at every upgrade, ROADMAP §6).
− gRPC keeps threads, so `fork()` is unsafe: ADR-0005's "process fork" branch tier becomes "start a new
  worker and replay the journal" (BACKLOG B21).
− One call at a time per session.
− On 2026-10-13 the spike first ran against Ubuntu's packages unpacked into a build folder (no root
  available). After the system install the same day, the checks were re-run against it (BACKLOG B33,
  done): one protobuf, small call p99 0.54 ms (median of 5, afternoon), journal identical.

## Confirmed when M3 closed (2026-10-14, M3-T11)
Over the default Unix socket, with the real service: one-op edit + undo p99 6.15 / 5.74 ms (One-Air-Max) and
7.70 / 6.48 ms (cm5), median of 5 runs; the API adds about 0.25–0.55 ms per edit. `GetSessionInfo` p99
0.27–0.33 ms. Full DRC on cm5 as fast as in process. 10,000 edit + undo pairs: the server grows only as
much as the journal does in one process. The one-board-thread model held through every end-to-end suite.

## Added in D1-T17d (2026-11-01): the time of each journal entry
The harness asked for when each revision happened. The time is kept **beside** the journal, never in it:
`GetJournalResponse.committed_unix_ms` holds one UTC time per entry, recorded by `serve` on the board thread
after the work that made the entry. The journal text stays exactly the command line's ("same journal" above;
smoke compares the two byte for byte), a replay never sees a time, and a journal saved to a file has none.

## Added for B601 (2026-11-18): a stop always ends the engine
A job on the board thread can be stuck in a call into KiCad that never returns (B601: KiCad's zone fill waited
forever), and the board thread reads the stop flag only between jobs. So after SIGTERM or SIGINT `serve` has 30 s
(`ServerOptions::stopGrace`) to end on its own; then it removes its socket file and ends with exit code 4, without
the stuck thread (`api::LastResortStop`). Place and route jobs are cancelled at the stop and end at once; any other
call still running after 30 s loses its answer. No user file is half-written: the engine returns bytes and the
adapter writes the files.
