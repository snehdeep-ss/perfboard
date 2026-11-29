# perfboard: Coding Standard

**Status:** Adopted 2026-10-11 · **Applies to:** our C++20 code in `src/perfboard/`, `apps/`, `bench/`
and `tests/` (layout: `docs/STRUCTURE.md`); the harness (Python, TypeScript later); `proto/`
**Does NOT apply to:** `third_party/kicad/` and patches against it (see §1.2)
**Basis:** the project-basis *Slippage Coding Standard* (AUTOSAR C++14 / MISRA C++:2023 curated
subset, low-latency practice), adapted for an EDA engine built on KiCad.

This document is normative. Deviations need a `// NOLINT(check): reason` (§8.4) or an ADR in `docs/adr/`.

---

## 1. Two worlds: our code and KiCad's code

### 1.1 Our code follows this standard
KiCad's conventions (`UPPER_SNAKE` class names, `aParam` / `m_` prefixes, and so on) are **not**
required in our directories. We write to this standard.

### 1.2 KiCad's code follows KiCad's style
- **Patches** (`patches/*.patch`) are written in **KiCad's style**. That keeps diffs minimal and
  makes them upstreamable.
- **Overrides of KiCad virtuals** keep KiCad's names. The base class dictates them
  (e.g. `OnKifaceStart`, `MacOpenFile`). Our *own* new members on those subclasses use our style.
- **KiCad types used directly** (`BOARD`, `FOOTPRINT`, `VECTOR2I`) are used as-is. Don't wrap them
  just to rename them.

### 1.3 The boundary rule
KiCad is a library we call. Code that touches KiCad types lives in a thin **adapter layer**
(`src/perfboard/kicad/`). Everything above it (solvers, analysis, API) works on **our own types**, so
solvers are testable without KiCad and follow this standard fully.

---

## 2. C++ naming

### 2.1 Identifiers
| Kind | Convention | Example |
|---|---|---|
| Class / struct / enum / type alias | `PascalCase` | `BranchManager`, `PlacementCandidate` |
| Method / free function | `PascalCase` | `ApplyTransaction`, `ScoreCandidates` |
| Private/protected member | `m_camelBack` | `m_journal`, `m_seed` |
| Public member (aggregates/POD only) | `camelBack` | `xNm`, `rotDdeg` |
| Static member / file-static | `s_camelBack` | `s_instanceCount` |
| Global (avoid; must be justified) | `g_camelBack` | `g_program` |
| Local variable / parameter | `camelBack` | `boardPath`, `maxIterations` |
| Constant / `constexpr` | `k_camelBack` | `k_maxCandidates` |
| Enum constant | `k_PascalCase` | `k_Checkpoint`, `k_Process` |
| Namespace | `lower_case` | `perfboard::kernel` |
| Template parameter | `PascalCase`, `T` prefix (a bare `T` is fine) | `TScorer` |
| Macro (avoid) | `UPPER_SNAKE`, `PB_` prefix | `PB_ASSERT_ALWAYS` |
| File | `PascalCase.hpp` / `.cpp` | `BranchManager.hpp` |

**Which names get `k_`:** real constants only: `constexpr` variables (also inside a function), and
constants at namespace or class level (`static constexpr` members). A `const` local or a `const`
parameter is just a variable we promise not to change: plain `camelBack`, no `k_`.
A `static` local gets `s_`. At namespace scope, clang-tidy accepts both `s_` and `g_`, so reviewers
check that `s_` is only used for file-static variables and static members.
`scripts/lint.sh` enforces this table except: file names, units in names (§2.2), method suffixes
(§2.3) and `Is`/`Has` booleans (§2.4). Those are reviewer checks.

### 2.2 Units in names: normative for geometry
EDA bugs are very often unit bugs, so units go in the name whenever a value has one.
| Suffix | Unit | Example |
|---|---|---|
| `Nm` | integer nanometres (KiCad internal unit, `int64_t`) | `widthNm`, `clearanceNm` |
| `Mm` | millimetres (`double`, **API/display edge only**) | `xMm` |
| `Ddeg` | tenths of a degree (`int32_t`) | `rotationDdeg` |
| `Ms` / `Us` | milliseconds / microseconds | `budgetMs`, `durationUs` |
| `Mm2` | square millimetres | `loopAreaMm2` |

The calculators (`src/perfboard/calc`, SK) use the units their sources and the proto use, as plain `double`s:
| Suffix | Unit | Example |
|---|---|---|
| `Pf` | picofarads | `loadCapacitancePf` |
| `V` | volts | `inputVoltageV` |
| `Ma` | milliamps | `outputCurrentMa` |
| `Mw` | milliwatts | `chipLossMw` |
| `C` | degrees Celsius | `ambientC` |
| `CPerW` | degrees Celsius per watt | `thetaJaCPerW` |
| `Percent` | per cent, 0 to 100 (never a fraction) | `efficiencyPercent` |
| `Mah` | milliamp-hours | `capacityMah` |
| `H`, `Days`, `Years` | hours, days, years (of 365 days) | `lifeH` |
| `A`, `Mil` | amps, thousandths of an inch: only inside a formula its source writes in them (lengths in and out are `Nm`) | `currentA`, `widthMil` |

### 2.3 Method name suffixes
| Suffix | Returns | Example |
|---|---|---|
| *(none)* | by value, or non-const reference for mutable access | `GetMetrics()` |
| `Const` | `const&` | `GetJournalConst()` |
| `Ptr` | raw non-owning pointer, **may be null** (document when) | `FindBranchPtr()` |
| `PtrConst` | `const*`, may be null | `FindFootprintPtrConst()` |

- Raw pointers are **non-owning, always**. Ownership uses `std::unique_ptr`. Shared ownership needs an ADR.
- Don't create both `GetX()` and `GetXConst()` unless both are actually used.

### 2.4 Booleans
Prefix with `Is`, `Has`, `Can`, `Should`: `IsRouted()`, `HasViolations()`, `m_isDirty`.

---

## 3. Error handling: three zones
Which zone a function is in depends on **when it runs**.

### 3.1 Zone A: hot path (solver inner loops, `Evaluate` scoring, T1 search)
**No exceptions, no allocation, `noexcept` everywhere.**
- Return `Result<T>` (hand-rolled; `std::expected` is C++23 and we target C++20) or a bare `ErrorCode`.
- `[[nodiscard]]` on everything that returns `Result<T>` or `ErrorCode`.
- Pre-size buffers at job start, and use arenas for per-iteration scratch space.

### 3.2 Zone B: setup and KiCad calls (loading boards, commits, DRC, routing, exports)
**Exceptions allowed.** KiCad itself throws (`IO_ERROR`, `std::exception`).
- Our throws derive from `perfboard::core::EngineException`.
- Every `catch` either handles, or rethrows with context. **No empty `catch(...)`.**
- Exceptions never escape destructors, move operations or `swap`.

### 3.3 Zone C: process boundary (gRPC handlers, `main`)
**No exception crosses the process boundary.** Every handler converts to a status:
```cpp
grpc::Status Apply(...) noexcept {
    try { /* ... */ }
    catch (const EngineException& e) { return ToGrpcStatus(e); }
    catch (const IO_ERROR& e)        { return grpc::Status(grpc::INTERNAL, e.What().ToStdString()); }
    catch (const std::exception& e)  { return grpc::Status(grpc::INTERNAL, e.what()); }
    catch (...)                      { return grpc::Status(grpc::INTERNAL, "unknown"); }
}
```
The AI harness always gets a structured error (`ErrorInfo` with `code` and `hint`), never a crash.

### 3.4 Contracts
`PB_PRECONDITION(cond, msg)`, `PB_INVARIANT(cond, msg)` (debug), and `PB_ASSERT_ALWAYS(cond, msg)`
(release too). A violated precondition is a **bug**, not an `ErrorCode`.

---

## 4. Safety and determinism subset
| # | Rule | Why |
|---|---|---|
| S-1 | **No allocation inside Zone A loops** (allocate at job start) | Search speed + predictable latency |
| S-2 | No `malloc`/`free`; `new`/`delete` only via smart pointers | Ownership clarity |
| S-3 | **No `dynamic_cast` in our types.** For KiCad items use KiCad's own `Type()` + `static_cast` | Speed; matches KiCad idiom (see §9.1) |
| S-4 | No C-style casts; every `reinterpret_cast` justified | — |
| S-5 | `const` by default (locals, params, methods) | — |
| S-6 | Rule of Zero, or all five special members | — |
| S-7 | Single-argument constructors `explicit`; no implicit conversions | Stops unit mix-ups |
| S-8 | No recursion in solvers/analysis | Bounded stack on huge boards |
| S-9 | `switch` on our enums handles every case; no `default` on closed enums | New enum values become compile errors |
| S-10 | Fixed-width integers (`int64_t`, `int32_t`), never `long` | Portability |
| S-11 | **Stored geometry is integer nanometres.** Floats only for scores, physics estimates and the API edge | Exact, repeatable geometry |
| S-12 | **Determinism:** explicit seeds; never let `unordered_*` iteration order affect results; no wall-clock in results | Same ops → same board (replayable journals, Evidence Pack) |
| S-13 | **Change the board only through commits** (`BOARD_COMMIT` / our headless wrapper) | Connectivity, caches and undo stay consistent |
| S-14 | **No GUI symbols** in engine code (`wxWindow`, `TOOL_MANAGER`, `PCB_EDIT_FRAME`, `SCH_EDIT_FRAME`, `KIGFX::VIEW`). Two exceptions: a bare `TOOL_MANAGER` with no view, frame or tools inside `kicad::BoardEditor` (ADR-0011), and the same inside `kicad_sch`'s schematic editor, for `SCH_COMMIT` (ADR-0030 point 4) | The engine runs headless |

---

## 5. Python standard (harness, scripts)
- Python 3.12, `uv` for dependency management.
- `ruff format` + `ruff check` (rules: E, F, I, B, UP, N, SIM, RUF); `mypy --strict`.
- Standard Python naming (`snake_case`, `PascalCase` classes). **Don't port the C++ conventions.**
- All engine API types are **generated from `proto/`**. Hand-written mirrors are forbidden.
- Typed exceptions at module boundaries; no bare `except:`.

## 6. TypeScript standard (web app, later)
Same as the project-basis standard: Prettier (2-space, single quotes, 100 cols), ESLint
type-checked, `strict: true`, **no `any`**, and API types generated from proto.

## 7. Proto standard
- `buf lint` + `buf breaking` against `main`. **Never reuse or renumber a field.**
- Lengths in `int64 *_nm`; units in field names (`max_area_mm2`, `budget_ms`).
- Every RPC returns structured errors (`ErrorInfo` with a machine `code` + an actionable `hint`).

---

## 8. Enforcement

### 8.1 `.clang-format`, `.clang-tidy`
Both live at the repo root and apply to our directories only. `third_party/` is excluded.

### 8.2 Compiler flags (our targets only)
`-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wnon-virtual-dtor -Werror` and more: the full
list is `cmake/PerfboardWarnings.cmake` (`perfboard_set_warnings()`).
KiCad headers are included as `SYSTEM`, so their warnings don't block us.

### 8.3 CI gates (when CI exists)
| Gate | Scope |
|---|---|
| `clang-format --dry-run --Werror` | our C++ dirs (`scripts/lint.sh`) |
| `clang-tidy` (`WarningsAsErrors: '*'`) | our C++ dirs (`scripts/lint.sh`) |
| `scripts/test.sh` (unit tests) | our libraries |
| engine build + `scripts/smoke.sh` | engine |
| full-KiCad build with our patches applied | safety net for `patches/` |
| `ruff`, `mypy --strict` | the harness |
| `buf lint`, `buf breaking` | `proto/` |

### 8.4 Suppressions
```cpp
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad item type checked via Type() above.
```
A bare `// NOLINT` fails review. If a check is suppressed more than 5 times, fix the design or
disable the check globally with an ADR.

---

## 9. Conflicts with KiCad, resolved

### 9.1 RTTI
KiCad uses RTTI and `dynamic_cast` internally, and we can't change that. **Our** types don't use
`dynamic_cast`. For KiCad items, the KiCad idiom `if (item->Type() == PCB_VIA_T)` followed by
`static_cast` is allowed (it's how KiCad does it, and it's fast).

### 9.2 Exceptions inside KiCad calls
KiCad throws from deep inside (file IO, DRC, routing). That's why every KiCad call is Zone B, and
it's never called from Zone A hot loops. Solvers work on our own structure-of-arrays representation.

### 9.3 `int` coordinates
KiCad's `VECTOR2I` is 32-bit `int` in nanometres (±2.1 m, plenty for boards). The adapter layer
converts to and from our `int64_t` nm types explicitly. No silent narrowing (`-Wconversion` catches it).

---

## 10. Review checklist (paste into PR template)
```
Correctness
- [ ] Geometry in integer nm; units in names; no float in stored geometry
- [ ] Deterministic: seeded RNG, no unordered iteration affecting output
- [ ] Board changed only via commits; no GUI symbols in engine code
- [ ] Zone A code is noexcept, allocation-free, and Result/ErrorCode returns are [[nodiscard]] and checked
- [ ] KiCad calls wrapped (Zone B); no exception crosses gRPC/main (Zone C)

KiCad boundary
- [ ] No direct edits under third_party/kicad (patches/ only, in KiCad style, with rationale header)
- [ ] KiCad types used only in the `src/perfboard/kicad` and `src/perfboard/kicad_sch` adapter layers, never both in one program

Naming & hygiene
- [ ] m_/s_/k_ prefixes; Const/Ptr suffixes correct; Ptr null semantics documented
- [ ] `s_` only on file-static variables and static members (clang-tidy can't tell); `scripts/lint.sh` clean
- [ ] Every NOLINT names its check and gives a reason
- [ ] Performance claims backed by a measured number (smoke/bench output)
- [ ] ADR added if a decision was made
```
