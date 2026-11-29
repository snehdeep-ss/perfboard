# Freerouting: every routing limit counts work, not time

Written for Freerouting's issue tracker (https://github.com/freerouting/freerouting), as a comment on issue #1061
or a pull request, to be filed by the user (BACKLOG B204). Our patch:
`patches/freerouting/FR-2-time-limit-counts-work.patch`
(on v2.5.0, after `FR-1-repeatable-build.patch`). The numbers come from our own
measurements (D1c-T2c).

---

**Title:** `TimeLimit` counts checks instead of reading the clock, so the same board gives the same route at any load

**Version:** v2.5.0 (`b647a2f`), batch routing from the command line (`-de board.dsn -do board.ses -da
--gui.enabled=false --router.optimizer.enabled=false --router.automatic_neckdown=false -mp <passes>`), Linux.

**The problem.** Issue #1061 shows that the autorouter's pull-tight stops on a 1 s wall-clock limit, so a busy
machine leaves different copper. In v2.5.0 with the optimizer off, three more limits on the batch path read the clock
the same way, all through `app.freerouting.datastructures.TimeLimit`:

| Where the limit is made | Limit |
|---|---|
| `AutorouteConnectionRouter.route` (the maze search for one connection) | 100 s × 2^(pass − 1) |
| `AutorouteConnectionRouter.route` and the narrowed retry, after a routed connection (pull-tight) | 1 s |
| `BatchAutorouter.removeTails` (pull-tight) | 1 s |
| `BatchFanout.fanoutPass`, per pin | `fanout.max_milliseconds_per_pin` × (pass + 1), 10 s by default |
| `RoutingBoard.fanout`, after each fanned-out pin (pull-tight) | 1 s |

(Issue #1061 also names `DirectPinRouting`; it is newer than v2.5.0.) Pull request #1062 bounds the autorouter's
pull-tights by rounds; the fan-out's pull-tight, the maze search and fan-out per pin still read the clock.

**What we saw.** The same DSN (a 492-connection board, KiCad's One-Air-Max demo with our placement) gave 6, 17 and
5 unrouted connections in 3 runs next to 8 busy threads, and 11 in 3 runs on a quiet machine. **Even a quiet machine
was not enough:** with a build that logs every `TimeLimit` (12 runs, two boards), the 1 s pull-tight was stopped by
the clock 1 to 3 times per run after our placement (the longest took 1,363 ms), and one DSN gave three different
sessions in three quiet runs. Nothing else near the limits: the longest maze search took 4.7 s of its 100 s.

**The change.** `TimeLimit` counts its checks (calls of `limitExceeded()`) and stops after milliseconds × a number of
checks per millisecond: one class, so every user is covered. A second constructor gives a place its own number. We
measured, for each place, the most checks per millisecond of its limit that any step needed (12 runs, a quiet
machine) and took at least 10 times that, rounded up:

| Place | Most checks per ms of the limit | Checks per ms |
|---|---|---|
| maze search | 1.893 | 19 |
| fan-out per pin | 0.141 | 2 |
| pull-tight (all three) | 3.017 | 31 (the default) |

A new test (`TimeLimitTest`) checks that a stalled thread stops after the same number of checks. The test suite
passes (657 tests, 3 skipped). One test, `HeadlessRoutingTest.headlessRoutingBoardIsNonNullAfterCompletion`, gives
its routing job 30 s of wall-clock time: it took 22.2 s in a full run (10.3 s without the change) and 10.1 s alone
(7.8 s), and failed once in a full run on a loaded machine: the work no longer shrinks when the machine is slow, so
this test needs more time or fewer items.

**The proof.** Eight DSNs (One-Air-Max and KiCad's multichannel demo: on each the engineer's placement and three of
ours), routed one at a time on a quiet machine and 3 at once next to 8 busy threads (peak load 14.4 to 20.6 on 8
threads; routing took 2.8 to 4.3 times as long): the engineer's placements 3 times quiet and 3 times busy, ours 3
times quiet and once busy. Every DSN gave one session, byte for byte, quiet and busy. Without the change, the same
busy test gave 3 different routes out of 3. Where the clock had never
stopped a step (the engineer's placements, multichannel), the session equals the unchanged v2.5.0's. It had stopped
1 to 3 steps on each of our three One-Air-Max placements. Those steps now finish on all three; the route changes on
two (the same unrouted count with 6 fewer vias on one; 5 unrouted on the other, where a quiet v2.5.0 gave three
different sessions) and stays the same on the third.

**The trade-off** (the one #1062 describes too). Some steps check rarely and slowly (one check per 140 ms at the
slowest), so no single number both never stops a step that the clock let finish and stops a runaway step within 10
times its old time. We kept the first: the routes stay as on a quiet machine. A step that never ended would now run
until its count is used up, so the job's own limit is the last stop (it only stops work). Also: the default number
applies to the GUI's limits too (`Route`, `MoveComponent`), an instance must stay on one thread, and the optimizer's
own deadline and threads (`BatchOptimizer`) are not covered (we run with the optimizer off).

**For upstream,** the Javadoc and the test would be wrapped to 100 columns (spotless, checkstyle), and the measured
numbers checked on the project's own fixtures (`RoutingFixtureTest`), since two boards are few. The build-date idea
from our FR-1 (take the build time from `SOURCE_DATE_EPOCH` or the commit's date) makes every build of a commit the
same; with it, our build of v2.5.0 equals the release jar byte for byte.
