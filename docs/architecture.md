# perfboard architecture (short version)

```
Harness (private: AI planning, tools)  ──  proto/perfboard/engine/v2/perfboard_engine.proto  ──►  perfboard-engine (GPL)
                                                                               ├─ agent kernel (sessions, journal, branches, semantic ops)
                                                                               ├─ solvers (placement, global routing, fan-out)   ← our own core
                                                                               ├─ analysis (return path, loops, IR, thermal, EMC)
                                                                               └─ KiCad core (board model, commit, connectivity, DRC, PNS router, zone filler, IO)
```

Key decisions:
- **KiCad is the base.** We fork it lightly (patches/), build only what the engine needs, and never edit the submodule directly.
- **The harness is a separate process** talking protobuf. This keeps the AI logic private (the engine is GPL) and swappable.
- **One board session per worker process.** KiCad has process-wide singletons (thread pool, settings).
- **Three-tier branching:** T1 structure-of-arrays search (millions/s), T2 commit checkpoints plus PNS `NODE::Branch` (ms), T3 process fork (parallel candidates).
- **The AI never reads raw KiCad files.** It reads compact, name-based summaries produced by the engine.

Where the code is: `docs/STRUCTURE.md` (folders, libraries, layer rule). Each library has a `README.md`.

Where to read more:
- `docs/design/kicad-core-review.md`: KiCad architecture review, blockers, patch plan
- `docs/design/kicad-explained.md`: how KiCad works (class diagrams), plus the fit check against 31 design tasks
- `docs/design/pcb-design-subtasks.md`: the 31 design tasks and how good AI is at each
- `docs/design/eda-tools-comparison.md`: KiCad vs LibrePCB vs Horizon vs atopile

The project's own plans, its vision notes, the market notes and the harness's design are kept private: they
are not in the public repo.
