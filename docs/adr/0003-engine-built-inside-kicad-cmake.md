# ADR-0003: Build the engine inside KiCad's CMake via a hook patch; pin KiCad master
- Status: accepted
- Date: 2026-10-11
## Context
The engine must link KiCad's internal libraries. Copying classes out is a dependency nightmare, and modifying KiCad's apps is a rebase nightmare.
## Decision
`patches/0001` adds an optional `add_subdirectory(${PERFBOARD_ROOT_DIR})` to KiCad's top-level CMake (originally `PERFBOARD_ENGINE_DIR`; changed to the repo root in M1-T1).
Our repo-root `CMakeLists.txt` builds `perfboard-engine` as a separate executable, the same pattern as `kicad-cli` and `qa_drc_benchmark`.
KiCad is pinned to master (`137344c0`, master of 2026-11-05, since 2026-11-06, M5-T1; before that `b1d58a59`, D1-T1, `2e4a4a68`, M4-T1, `e37c27a8`, M3-T1, and `365e21af`), because the headless pieces we need are newer than 10.0. We move to the 11.0 stable branch when it ships.
**Amendment (2026-10-13, user decision):** the pin moves on a schedule: from M3 on, the first task of
every milestone moves it to the newest master (or the 11.0 branch, once it ships), following the
upgrade routine in `docs/plan/ROADMAP.md` ("Keep KiCad up to date"). No upgrade before M3. Each
upgrade updates the pinned commit named above.
## Consequences
+ We reuse everything, change very little, and still get upstream fixes. Only the engine target and its dependencies are built.
− Phase 1 links `pcbnew_kiface_objects`, which includes GUI code. Phase 2 replaces it with a curated GUI-free source list (see ADR-0008).
