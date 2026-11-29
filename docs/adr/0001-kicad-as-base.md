# ADR-0001: KiCad is the engine base
- Status: accepted
- Date: 2026-10-11
## Context
We need a production-grade PCB core: data model, DRC, routing, zone fill, file formats and exports.
We compared KiCad, LibrePCB, Horizon EDA and atopile at source level (`docs/design/eda-tools-comparison.md`).
## Decision
Build on KiCad (GPL-3). Don't fuse it with Horizon. Borrow ideas from the others: LibrePCB's UX
simplicity, Horizon's parts and data discipline, atopile's design intent as data.
## Consequences
+ The only option with push-and-shove routing, differential pairs, length tuning, ngspice, a rules language, 19 importers, IPC-2581/ODB++, a headless CLI and API, and board diff. It's also the format everyone exports to.
− The codebase is large (≈1.15M code lines) with an editor-centric core. We mitigate that with ADR-0003 and ADR-0008.
