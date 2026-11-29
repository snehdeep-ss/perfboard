# KiCad Core Architecture Review: Making It AI-Native for perfboard

*Reviewed: KiCad `master` @ `6a26ce9d` (Oct 10, 2026), cloned to `third_party/kicad`.*
*Companion file: [`perfboard_engine.proto`](../../proto/perfboard/engine/v2/perfboard_engine.proto), the proposed engine API contract.*

---

## 1. Verdict

**KiCad's core is a strong foundation, but it's a strong foundation for a *human editor*.** The geometry kernel, DRC rules, router, zone filler and exporters are production-grade and worth years of work. The **orchestration** around them is built for one human, one board and one screen:
- commits need a tool manager and a view
- DRC runs on the whole board
- the router follows a mouse cursor
- the API runs one request at a time on the GUI event loop

**The plan:** don't rewrite KiCad. Build a **thin "agent kernel" layer** beside it (new directory, small upstream patches) that:
1. runs headless, one board session per worker process
2. accepts **typed, semantic, batched operations** with transactions and branching
3. calls KiCad's DRC, router and zone filler **in a scoped, incremental way**
4. adds what KiCad doesn't have, perfboard's own part: **placement optimizer, global router, scorers, evidence journal**

**Good news found in the code:**
- Upstream is already moving toward headless operation. There is `kicad-cli api-server` and a `HEADLESS_PCB_CONTEXT`.
- The router already supports **copy-on-write branching** (`PNS::NODE::Branch()`).

---

## 2. What the codebase looks like

| Module | Size (C++ lines) | Role |
|---|---|---|
| `pcbnew/` | ~626k | Board editor: data model, DRC, router, zone filler, IO, tools, GUI |
| `eeschema/` | ~419k | Schematic editor |
| `common/` | ~379k | Shared base: items, commits, API server, settings, GAL rendering |
| `include/` + `libs/` | ~163k | Base headers; `kimath` geometry (polygons, shapes, Clipper2) |
| `thirdparty/` | ~520k | Vendored libraries |
| `qa/` | ~308k | Tests, DRC benchmark, router log player |

### Layer map (as it is today)
```
 ┌───────────────────────────────────────────────────────────────┐
 │ GUI: PCB_EDIT_FRAME, dialogs, TOOL_MANAGER + tools (wxWidgets) │
 ├───────────────────────────────────────────────────────────────┤
 │ IPC API: protobuf over nng → marshalled onto the wx event loop  │
 │ CLI: kicad-cli (exports, DRC, api-server)                       │
 ├───────────────────────────────────────────────────────────────┤
 │ BOARD_COMMIT (undo/redo, damage propagation, ratsnest, refill)  │
 ├──────────────┬──────────────┬──────────────┬──────────────────┤
 │ CONNECTIVITY │ DRC_ENGINE    │ PNS router    │ ZONE_FILLER      │
 │ (incremental)│ (~35 provid.) │ (branching)   │ (threaded)       │
 ├──────────────┴──────────────┴──────────────┴──────────────────┤
 │ Data model: BOARD → FOOTPRINT/PAD/PCB_TRACK/ZONE/... (EDA_ITEM)│
 ├───────────────────────────────────────────────────────────────┤
 │ kimath: SHAPE_POLY_SET, SHAPE_LINE_CHAIN, Clipper2, integer nm │
 └───────────────────────────────────────────────────────────────┘
```

---

## 3. Strengths to keep and reuse

| Strength | Evidence | Why it matters for AI |
|---|---|---|
| **Integer nanometre units** | `include/base_units.h:68` (`PCB_IU_PER_MM = 1e6`) | Deterministic, no floating-point drift, so runs are replayable |
| **Mature geometry kernel** | `libs/kimath` (SHAPE_POLY_SET, Clipper2) | You never write polygon booleans yourself |
| **Incremental connectivity** | `connectivity_data.h:110–167`: `Add/Remove/Update`, `RecalculateRatsnest(commit)` | Cheap "how many unrouted connections?" after each op |
| **Rich DRC rule engine** | `pcbnew/drc/`: ~35 test providers, custom-rules language, threaded | Real manufacturability checks out of the box |
| **Commit journal with checkpoints** | `include/commit.h:37–135`: ADD/REMOVE/MODIFY stage list, `Revert()`, `RevertToCheckpoint()` | Ready-made transactions and undo for in-place branching |
| **Damage propagation** | `board_commit.cpp:174`: `propagateDamage()` finds stale zones per change | Basis for scoped re-fill and scoped DRC |
| **Router with copy-on-write branching** | `router/pns_node.h:426` `NODE::Branch()`, `:464` `Commit()`, `:492` `KillChildren()` | Try many routes cheaply and keep the best |
| **Router is display-agnostic** | `PNS::ROUTER_IFACE` (`pns_router.h:93`); `PNS_KICAD_IFACE_BASE` has no view (`pns_kicad_iface.h:59`) | Can run headless. Proven by `qa/tools/pns/pns_log_player.cpp` |
| **Headless contexts already exist** | `pcbnew/api/headless_pcb_context.h`, `kicad-cli api-server` (`kicad/cli/command_api_server.cpp`) | Upstream is already moving your way |
| **Production exports** | `api/proto/board/board_jobs.proto`: Gerber, drill, IPC-2581, ODB++, position, 3D | "Order-ready" output for free |
| **Benchmark tooling** | `qa/tools/drc_benchmark/` | Measure before you optimize |

---

## 4. Blockers for AI-native use (with evidence)

### B1. The data model is tied to rendering and UI state
- `EDA_ITEM` inherits `KIGFX::VIEW_ITEM` (`include/eda_item.h:97`), so every board item *is* a drawable.
- UI flags such as `SELECTED` and `BRIGHTENED` live inside model items (`eda_item.h:134–136`).
- **Impact:** low for correctness, but it adds memory, and selection state leaks into the "truth" model.
- **Fix:** don't fight it. Ignore UI flags in the engine and never attach a view.

### B2. A pointer-heavy object graph: no cheap clone or branch
- Items are stored as `std::deque<T*>` of heap objects (`pcbnew/pcb_item_containers.h`), with parent pointers and many **mutable caches** (`board.h:1826–1870`, guarded by a `shared_mutex`).
- **Impact:** copying a whole `BOARD` per branch is slow and memory-heavy. Mutating items outside a commit leaves stale caches.
- **Fix:** use a **three-tier branching** design (section 5.3) instead of cloning boards.

### B3. The commit pipeline assumes an editor
- `BOARD_COMMIT` is constructed with a `TOOL_MANAGER*` (`board_commit.h:49`). `Push()` updates the view (`board_commit.cpp:220, 436–613`) and reads frame settings for auto zone refill (`:277`).
- **Impact:** this is *the* main entry point for safe mutation, and it isn't cleanly headless.
- **Fix (P0):** a `HEADLESS_BOARD_COMMIT`, or make view and frame optional (already partly null-guarded). This is a good patch to upstream.
- **Update (2026-10-13, M2):** on our pinned KiCad (`365e21af`) **no patch was needed.** A plain `BOARD_COMMIT`
  with a bare `TOOL_MANAGER` (no view, no frame, no tools) works headless, if we follow the rules in
  ADR-0011: `SKIP_UNDO`, drain the tool event queue, board-editor mode, and register the board editor's
  settings. Zone refill stays off (M2-T3). Measured in M2-T1 and shipped in `kicad::BoardEditor`
  (M2-T5); one 1-op edit through our whole kernel costs 0.5 / 3.9 / 4.9 ms median on ecc83 /
  One-Air-Max / cm5 (M2-T11).

### B4. DRC is whole-board batch
- `DRC_ENGINE::RunTests(units, …, commit)` (`drc_engine.h:201`) runs every provider over the whole board. Only the interactive courtyard provider is scoped.
- **Impact:** an agent loop of "move a part, check" pays full-board DRC every time.
- **Fix (P1):** a **scoped DRC**: run providers on a region or item set using the existing `DRC_RTREE` and the damage boxes from `propagateDamage`. Keep full DRC as the final gate.

### B5. The router follows a cursor, and there's no global router
- `PNS::ROUTER` is a state machine fed by points: `StartRouting / Move / FixRoute` (`pns_router.h:194–198`). There's no "route this connection" or "route this net" call, and no global routing or autorouter.
- The old autoplacer (`pcbnew/autorouter/ar_autoplacer.*`) is a basic matrix approach and not competitive.
- **Impact:** this is the biggest capability gap, and also your biggest opportunity.
- **Fix (P1):** a **router facade**. Your own **global router** picks corridors, layers and via sites. Then PNS does detailed push-and-shove routing by replaying synthetic waypoints, as `pns_log_player` does. Use `NODE::Branch()` to try alternatives.

### B6. Process-wide singletons
- There is one static thread pool (`common/thread_pool.cpp:24` `GetKiCadThreadPool()`). `ADVANCED_CFG` is read in 8 core files, and there are KIWAY, PROJECT and settings singletons.
- **Impact:** running many boards in one process makes them compete for one pool and shared configuration.
- **Fix:** **one board session per worker process.** Scale out with processes, like a trading engine with one strategy per process. Don't try to de-singleton KiCad.

### B7. The existing IPC API was designed for editor plugins
- It does create, read, update and delete on items plus editor actions: selection, visible layers, active layer, `InteractiveMoveItems` (`api/proto/common/commands/editor_commands.proto`, `board_commands.proto`).
- Every request is queued onto the wx event loop (`common/api/api_server.cpp:259` `QueueEvent`), so it handles **one request at a time**.
- It has no DRC run, routing, placement, branching or batch scoring.
- **Impact:** it's fine for plugins, but the wrong shape for an agent.
- **Fix:** your own **engine API** (the `.proto` file). Reuse KiCad's protobuf item types where it helps compatibility.

### B8. wxWidgets is everywhere, but only as a library
- `wxString` is used throughout, for example 153 wx references in `board.cpp` and 163 in `drc_engine.cpp`.
- **Impact:** you must link wxBase, but **no display is needed** (kicad-cli proves this).
- **Fix:** none needed. Don't spend effort removing wx.

---

## 5. Target architecture: the "perfboard engine"

### 5.1 Process layout
```
 ┌──────────────── Harness (Python/TS, private) ────────────────────┐
 │ LLM planning · parts truth DB · block library · evals · UI/API   │
 └───────────────▲──────────────────────────────────────────────────┘
                 │  perfboard_engine.proto (gRPC or nng+protobuf, coarse-grained, batched)
 ┌───────────────┴──────────── Engine worker (GPL, one per board) ──┐
 │ Session · Journal(revisions) · Branch manager · Op validator      │
 │ ┌───────────── perfboard agent kernel (new code) ──────────────┐ │
 │ │ Semantic ops → BOARD_COMMIT(headless) │ Scorers (DFM/EMC/…)   │ │
 │ │ Placement optimizer (SoA, C++)       │ Global router          │ │
 │ │ Scoped DRC wrapper                   │ Evidence journal       │ │
 │ └───────────────────────────────────────────────────────────────┘ │
 │ KiCad core (forked, minimal patches): BOARD · CONNECTIVITY ·      │
 │ DRC_ENGINE · PNS router · ZONE_FILLER · IO · exporters            │
 └───────────────────────────────────────────────────────────────────┘
        × N workers (one per session or branch), scaled like strategy processes
```

### 5.2 Design principles
1. **Coarse-grained, batched API.** A language-model round trip takes seconds, so make every engine call do a lot: "apply these 40 ops", "score these 2,000 placements". Never be chatty.
2. **Validate everything, apply atomically.** Every transaction validates fully and then either commits or rejects, exactly like a pre-trade risk check. Agent output is untrusted input.
3. **Revisions and optimistic concurrency.** Each transaction carries `expect_revision` and is rejected if the branch moved.
4. **Determinism.** Fixed seeds and pinned engine versions, plus integer nanometres, mean the same ops always give the same board. Every session can be replayed from its journal.
5. **Structured observations.** Each result returns a diff, a metrics delta and a violations delta, plus rendered images on request for vision models.
6. **Rationale is data.** Each op can carry `rationale` and `sources` (datasheet citations). The journal *is* the Evidence Pack.

### 5.3 Branching: three tiers (the key performance decision)
| Tier | Mechanism | Speed | Used for |
|---|---|---|---|
| **T1: Search representation** | Flat structure-of-arrays (part positions, rotations, sides, the net graph, courtyard boxes). Scored with fast approximate metrics | Millions of evaluations per second | Placement optimizer inner loop, `Evaluate` batch calls |
| **T2: In-place checkpoints** | KiCad commit journal: apply a candidate, measure, `RevertToCheckpoint()`. PNS uses `NODE::Branch()` | ~ms per try | Testing the top-k candidates with real connectivity, scoped DRC and routing |
| **T3: Process branches** | Serialize the board, or `fork()` a loaded worker (Linux copy-on-write, before the thread pool starts) | ~10–100 ms | Parallel alternatives the user can see ("3 layouts"), long-running routing jobs |

It's the same idea as a hot-path order book in flat arrays with rich objects kept for reporting. **T1 finds candidates, T2 confirms them, T3 runs them side by side.**

### 5.4 Where AI lives (and where it doesn't)
- **Inside the engine (deterministic):** optimizers, scorers, and optionally a *fixed-weight* learned scorer (for example a placement-quality model) for the T1 inner loop.
- **Outside, in the harness (probabilistic):** language-model planning, picking which ops to try, conversation, parts lookup, deciding when to ask the user.

---

## 6. Changes to KiCad, in priority order

| Pri | Change | Type | Effort | Upstreamable? |
|---|---|---|---|---|
| **P0** | Headless engine binary (start from `kicad-cli api-server` and `HEADLESS_PCB_CONTEXT`) | New | M | Partly |
| **P0** | `HEADLESS_BOARD_COMMIT`: no tool manager or view, explicit zone-refill policy | Patch | S–M | **Yes** |
| **P0** | Engine API server (`perfboard_engine.proto`), one worker per session | New | M | No (yours) |
| **P0** | Journal, revisions, checkpoints (wrapping `COMMIT` checkpoints) | New | M | No |
| **P1** | Scoped DRC: run providers on an item set or region (`DRC_RTREE` plus damage boxes) | Patch + new | M–L | **Yes** |
| **P1** | Router facade: `RouteConnection`/`RouteNet` over PNS with synthetic waypoints and `NODE::Branch` | New | L | Partly |
| **P1** | Metrics service: unrouted count, ratsnest length, via count, area, density | New | S | No |
| **P1** | Headless render: PNG/SVG of the board or a region for vision models (reuse plotters) | New | S–M | Partly |
| **P2** | **Placement optimizer** (T1 structure-of-arrays, simulated annealing / analytic, constraint-aware) | New: **our own** | L | No |
| **P2** | **Global router** (corridors, layer assignment, via planning) | New: **our own** | XL | No |
| **P2** | Scorers: DFM against fab rules, EMC risk (loop area, return-path breaks), thermal estimate | New: **our own** | M–L | No |
| **P3** | Per-session thread-pool sizing (configuration only) | Patch | S | Yes |

**Fork hygiene rule:** put new code under `perfboard/` (a new top-level directory). Keep patches to KiCad files **small and generic** and send them upstream (headless commit, scoped DRC). Every patch that lands upstream is one you no longer have to rebase. KiCad 10 had about 7.6k commits, so a fork that's mostly additions survives yearly releases.

---

## 7. Measure before building (spikes, roughly 2 weeks)

| Spike | Question | How |
|---|---|---|
| S1 | Does a headless engine build and load a board fast enough? | Build `kicad-cli`; time board load and full DRC on 3 reference boards (2-layer MCU, 4-layer, dense) |
| S2 | How fast is a commit and ratsnest update? | Headless: move 1 footprint × 1,000 with commit + `RecalculateRatsnest`; record p50 and p99 latency |
| S3 | How much does scoped DRC save? | Prototype: run clearance and courtyard providers on a 10 mm region versus the full board |
| S4 | Can PNS route a connection from waypoints with no GUI? | Adapt `qa/tools/pns/pns_log_player.cpp`: route pad→pad from synthetic points, then measure success and time |
| S5 | Does `fork()` work as a branch mechanism? | Fork after load, before the thread pool starts. Mutate, DRC and serialize in the child; measure memory and time |

The trading-systems habit applies here: **get p50 and p99 latency numbers first**, and design the API around them.

---

## 8. Risks
- **Licensing:** the engine is GPL-3. Keep the harness in a separate process and protocol, and run the engine server-side (SaaS). Get legal advice before any desktop distribution.
- **Upstream drift:** the API and router internals change between releases. Pin a KiCad version per perfboard release, and rebase deliberately.
- **Router quality:** PNS is excellent for detailed and interactive routing, but full autorouting quality depends entirely on *your* global router. Scope v1 to 2–4 layer boards.
- **Build complexity:** a KiCad build is heavy. Set up a build container early, with ccache and an engine-only target.

---

## 9. The API contract
See [`perfboard_engine.proto`](../../proto/perfboard/engine/v2/perfboard_engine.proto). It covers:
- **Sessions and branches:** open, branch (T2 or T3), diff, merge or discard
- **Transactions:** typed semantic ops with `expect_revision`, an all-or-nothing option, and per-op rationale and sources
- **Evaluate:** batch scoring of many candidates in one call (T1)
- **Solvers:** `OptimizePlacement` and `Route`, as long-running jobs with streamed progress
- **Checks:** full and scoped DRC, plus metrics
- **Observation:** structured queries and headless renders
- **Outputs:** fab exports and the Evidence Pack, built from the journal
