# ADR-0007: Own coding standard, not KiCad's
- Status: accepted
- Date: 2026-10-11
## Decision
Our code follows `docs/CODING_STANDARD.md`, which is based on the project-basis Slippage standard
(AUTOSAR/MISRA subset), adapted for EDA: units in names, integer-nm geometry, determinism, no GUI
symbols, commit-only board mutation. Patches to KiCad follow KiCad's style.
## Consequences
Consistent, safety-minded code. A thin adapter layer (`kernel/kicad/`, now `src/perfboard/kicad/` per ADR-0009) isolates KiCad's naming and types.
