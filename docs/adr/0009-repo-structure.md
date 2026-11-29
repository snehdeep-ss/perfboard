# ADR-0009: Repo structure and layer rule
- Status: accepted
- Date: 2026-10-11
## Context
We want gold-standard clean code. Clean code needs a fixed home for each kind of code and clear rules
about what may depend on what.
## Decision
Use the layout in `docs/STRUCTURE.md`: `apps/` (thin programs), `src/<lib>/` (one library per folder:
core, model, kicad, kernel, solvers, analysis, api), `tests/unit|integration`, `bench/`, `cmake/`.
**Layer rule:** apps → api → kernel → {kicad, solvers, analysis} → model → core. Only `src/kicad`
includes KiCad headers. Solvers and analysis work on our own `model` types.
**Update 2026-10-11 (M1-T1):** libraries live in `src/perfboard/<lib>/`, not `src/<lib>/`, with `src/`
as the include root (`#include "perfboard/core/Result.hpp"`). KiCad has its own `core/` and `kicad/`
include folders, and the extra `perfboard/` level keeps ours from clashing with them. So the one
library that includes KiCad headers is `src/perfboard/kicad`. `docs/STRUCTURE.md` has the details.
## Consequences
+ Solvers and analysis are testable and benchmarkable without KiCad, which makes them fast to iterate on.
+ KiCad changes are absorbed in one adapter library.
− We maintain a KiCad ↔ model conversion layer.
