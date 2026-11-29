# ADR-0004: One board session per engine worker process
- Status: accepted
- Date: 2026-10-11
## Context
KiCad has process-wide singletons: the thread pool, settings, `Pgm()`, KIWAY, PROJECT.
## Decision
Each design session lives in its own engine worker process. We scale out with processes, like running one trading strategy per process.
## Consequences
+ Isolation, crash containment, simple concurrency.
− Memory per process. Process start-up and board load latency matter (measure them in the M0 smoke test).
