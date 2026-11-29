# ADR-0005: Three-tier branching
- Status: accepted
- Date: 2026-10-11
## Context
The agent must try many alternatives. Copying KiCad's pointer-heavy BOARD is too slow.
## Decision
- **T1:** a structure-of-arrays search representation, scored very fast (millions of evaluations per second).
- **T2:** in-place commit checkpoints (`RevertToCheckpoint`) plus PNS `NODE::Branch()` (milliseconds).
- **T3:** process fork or serialization for parallel, user-visible candidates. (Since ADR-0013, gRPC keeps
  threads, so `fork()` is unsafe: "start a new worker and replay the journal" instead; BACKLOG B21.)
## Consequences
Solvers work on our own types (T1), and KiCad is only used to confirm candidates (T2/T3).

## Amendment 2026-10-12 (M2-T2, ADR-0012)
T2 does **not** use KiCad's `RevertToCheckpoint`. That only takes back changes that were staged but not
pushed, so the candidate never gets real connectivity or ratsnest; and on real boards it doesn't restore
the board exactly (KiCad's item copies give some custom fields a new ID: 5–10 of 10 checks differed on
One-Air-Max and cm5_minima). T2 is: **Push the candidate (real connectivity), measure, then undo it with
our own exact snapshot (ADR-0012, "method A+")**. Cost for one footprint, push + undo: p50 / p99 5.0 / 8.8 ms
(One-Air-Max), 5.9 / 12.5 ms (cm5_minima); exact in every check. (Measured with moves, undone with the
placement snapshot; moves can also re-net vias, so the spike now also restores the recorded nets, and a
spot check with that (One-Air-Max, 200 tries) gave the same timings: 4.7 / 8.5 ms, exact.)

