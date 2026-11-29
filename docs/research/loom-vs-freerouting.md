# Why Loom leaves connections that Freerouting routes (2026-11-09)

**Question (the user, after M7-T12d):** why does Loom 0.4 leave connections, why doesn't Freerouting, and what would
it take to do far better than Freerouting? Also: why does Loom give a second route under load (B333) when
Freerouting doesn't?

**Short answer.** Loom loses connections in two ways, and its rip-up can repair neither:
1. **The plan asks for vias where no via fits.** The global plan puts each via at the centre of a 1–2 mm grid cell.
   Often that is between an IC's pins, where no via fits within 1 mm. The drawing then drops the whole connection.
2. **A pad gets sealed off.** A track drawn earlier runs along the pad's open side. The new route gets within a few
   millimetres of the pad and can't get in.

Freerouting avoids the first by construction and repairs the second by negotiating. The plan grid knows neither
where a via fits nor how a pad is reached. That is why it reported One-Air-Max as easy (all fitted in round 1)
while the drawing then failed 66 connections.

## What was measured
All runs used Loom 0.4 at `11c47b8`, unchanged, with no tuning. A temporary trace was added (never committed; it
is in the session's scratch folder). It wrote one line per drawing try: the connection, its plan, and where and
why it stopped. The trace doesn't change the route: both traced One-Air-Max runs gave T12d's track list
(`6afe1eeb`: 35 left, 3 of 38 rip-up tries kept). Seed 2 traced left the same 1 connection. Freerouting is the
pinned 2.5.0 with our FR-1 and FR-2 patches. The routed boards were saved, and each router's unconnected list comes
from `kicad-cli pcb drc`.

### Where each router stands
| Board, placement | Loom left | Freerouting left | Loom vias | Freerouting vias | Loom time | Freerouting time |
|---|---|---|---|---|---|---|
| multichannel, engineer's | 5 | 5 (different ones) | 130 | 69 | 7.5 s | 25.7 s |
| multichannel, our seed 2 | 1 | 0 | 129 | 66 | 2.3 s | 15.3 s |
| One-Air-Max, engineer's | 35, on 28 signal nets | **9, all GND** | 291 | 130 | 160 s | 274 s |

The counts and vias come from today's saved boards. The times come from quiet route bar runs: Loom's from T12d;
Freerouting's from its own route bar runs (`build/route-bar/<board>/fr2/`, and T12 for seed 2). The runs today
were not timed.

- **On One-Air-Max, Freerouting finishes every signal net.** Its 9 left are GND only, mostly islands of the GND
  pour, which an engineer joins with stitching vias. Loom's 35 include SCL, SDA, USB D+ and D−, enable lines and
  the solar charger's pins.
- **Loom uses about twice the vias.** The plan's preferred directions make a path change layer to turn. Each via is
  one more spot that must fit, and one more way to fail (cause 1).
- **On the engineer's multichannel placement neither router finishes.** Both leave 5, but different ones; only vbias
  is in both lists.

### Why Loom's tries fail (first pass, before the retry and the rip-up)
| Board | Failed | A via that doesn't fit | Stuck near the end pad | Other |
|---|---|---|---|---|
| multichannel, engineer's | 9 of 200 | 7 (6 with no spot that fits within 1 mm) | 2 (within 3 mm) | – |
| multichannel, seed 2 | 5 of 200 | 0 | 3 | 2 left a loose end |
| One-Air-Max, engineer's | 66 of 492 | 31 (21 with no spot that fits within 1 mm) | 34 (26 within 3 mm, 13 within 1.5 mm) | 1 not fixed |

- **"A via that doesn't fit":** the route reaches the plan's via place, or close to it, and PNS can't put a via there.
  The drawing first looks for a clear spot within 1 mm (33 places: the plan's place, then 4 square rings). Many had
  **no** clear spot among them:
  - on the engineer's multichannel placement, 6 of 7;
  - on One-Air-Max, 21 of 31 (in the retry, 15 of 18; counted in a second traced run, the same route).

  Typical cases:
  - the plan's first via, right next to the start pad, inside an SOIC's pin row (IC4 pin 3: the via 0.9 mm from the
    pin);
  - on One-Air-Max, inside the QFN pin field of U5 (the solar charger), 0.4 mm from pin 18.

  The global router lets a path change layer in its own end cells (its pads sit there), and its grid marks a cell
  "no via" only for a keepout. It never asks whether a via fits.
- **"Stuck near the end pad":** the route gets within 3 mm of its end pad but can't reach it. An earlier track of
  another net runs along the pad's open side, or the pad sits in a fine-pitch row (U5, U4 and USB1 on One-Air-Max).
  This is the case for seed 2's last connection, +12V from C12 pin 2 to C21 pin 2: the route stops 1.3 mm from the
  pad, next to another net's track. Freerouting routes it on the bottom layer by a longer way round.
- **The retry and the rip-up hardly help:**
  - One-Air-Max: the retry (shove mode, new plan) draws 23 of the 66.
  - The rip-up takes 38 tries and keeps 3:
    - in 15 the connection still fails with the nets in its way taken out, because what blocks it is a pad or a via
      spot, not a track;
    - in 20 it is drawn, but one of the connections taken out can't be drawn again, so the whole try is put back.
  - On the engineer's multichannel placement, 4 of its 5 tries still fail with the nets taken out. On seed 2 the one
    try draws +12V, but then R16 pin 2 to C15 pin 2 (6 mm) can't get past the new +12V track, so it is put back.

## Why Freerouting doesn't fail there
From Freerouting 2.5.0's source (the pinned commit `b647a2f`; paths under `src/main/java/app/freerouting/`):

1. **It only uses vias that fit.** It searches the real free space, not a grid. The space is cut into shapes around
   every obstacle, already grown by the clearance (`autoroute/maze/AutorouteEngine.java:423-527`). Via spots come
   from "drill pages" cut out of that free space (`autoroute/drill/DrillPage.java:46-121`). So it never asks for
   a via where none fits. On its own net's surface-mount pad a via may sit in the pad
   (`maze/AutorouteControl.java:275-284`). From pass 3 on, a new route that breaks clearance is taken out again
   (`autoroute/pipeline/AutorouteConnectionRouter.java:249-269`).
2. **Each connection gets a real search.** The search is a shortest-path search with a distance estimate toward the
   target (A*), over that free space (`maze/MazeSearchEngine.java`, `maze/DestinationDistance.java`). If a way
   exists it finds one. It may also go *through* another net's tracks and vias by paying a price: it pushes them
   aside if it can, or takes them out (`maze/MazeRipupResolver.java:96-168`, `maze/MazeTraceShover.java`). It may
   join the net anywhere, not only at one named pad. KiCad's walk-around, which Loom uses, does no search: it
   follows the outlines of what is in the way, from a straight line toward one point.
3. **It negotiates, pass after pass.** Every pass tries each connection still left.
   - The price to take out another net's track starts at 100 and grows by 100 each pass
     (`autoroute/pipeline/AutorouteConnectionRouter.java:46`).
   - Any net may be taken out, power nets too, with no limit on how many tracks one search takes out.
   - What is taken out is routed again in a later pass.
   - A connection that fails twice has its whole net taken out and routed from scratch
     (`autoroute/pipeline/AutoroutePassRunner.java:161-180`).
   - The number of passes has no limit (`settings/sources/DefaultSettings.java:160`). It stops when 10 passes in a
     row bring no gain, and it keeps the best board it saw.

   Loom's rip-up, by contrast, has:
   - one try per connection, with at most 3 nets and never a net with more than 10 connections;
   - all or nothing, at once.
4. **It fans out surface-mount pins first.** This is on by default, and we never turned it off
   (`DefaultSettings.java:182-187`). Before routing, pins get a short escape track and a via 2.5–4.5 mm away. On a
   dense part this keeps pads reachable.
5. **It pulls each new route tight at once** (`AutorouteConnectionRouter.java:99-125`), which frees room for the next.

### The second route under load (B333)
- **Freerouting:** it repeats only because we made it. It routes on one thread, and our patch FR-2 makes its time
  limits count work instead of milliseconds. Before FR-2 the same board gave 5 to 17 unrouted connections on a busy
  machine (B195), a worse case of the same problem.
- **Loom:** it uses KiCad's thread pool inside one router call, `NODE::NearestObstacle` (`pns_node.cpp:462`).
  We tested whether that pool is the cause.

**The one-thread test.**
- **The setting:** KiCad's own `MaximumThreads=1`, in a `kicad_advanced` file in a separate engine config folder; no
  code change. The process then runs 10 threads instead of 17, and a quiet run gives the usual route (`0af95d56`).
- **The runs:** beside 8 busy loops, mixed with runs at the default 8 threads:

  | Placement | KiCad's threads | Runs | A second route |
  |---|---|---|---|
  | seed 1 | 1 | 62 | **3** (`6dccd0c2` twice, the one T12d saw; `9b5b3ce4` once) |
  | seed 1 | 8 | 31 | 0 |
  | seed 2 | 1 | 60 | 0 |
  | seed 2 | 8 | 30 | 0 |

  The test was planned for 450 runs. It was stopped at 183 (about 75 minutes of runs left) because its question
  was answered.
- **Result:** one thread does not stop the second route, so KiCad's threads are not its cause.
- **Ruled out so far:** the clock limits, memory order, unset values, races ThreadSanitizer sees, and now KiCad's
  threads. B333 stays open.
- **Next:** on one thread, seed 1 shows it most often. Keep each try's result in memory (writing it to a file hid it
  before, 0 in 120), and find the first try where the two routes part.

## What doing far better than Freerouting takes
Freerouting's edge comes from **search and negotiation, not speed**: it is single-threaded Java, and it was 1.7 to
6.7 times slower than Loom here. The fixes follow the two causes, from the cheapest up:

1. **Via spots that really fit.** Build a map, once per job, of where a through via fits in each grid cell, from the
   real copper. A cell with no fitting spot takes no via in the plan, and the drawing places the via at the mapped
   spot. This targets 31 of One-Air-Max's 66 first-pass failures and 7 of the 9 on the engineer's multichannel
   placement. Fewer vias overall (Freerouting needs half) also means fewer of these.
2. **Pads that stay reachable.** Before routing, find for each pad a way out that fits, and hold it for its own net,
   so an early track can't seal it. Fine-pitch parts (QFN, USB) get escape tracks and vias first, as Freerouting's
   fan-out does. This targets the 34 "stuck near the end pad".
3. **Real negotiation instead of one try.** Rip-up and reroute in passes:
   - take out single connections, not whole nets, and power nets' connections too;
   - keep a pass if more connections are drawn than before, not only if all are;
   - a rising price, and a memory of where failures happened (PathFinder, as the global plan already does, but on
     the real copper);
   - keep the best result seen.

   This is Freerouting's loop, run on a correct plan.
4. **A real search where the walk-around gives up.** For a connection that is still left: a fine-grid A* search on
   exact clearance, inside a window round its plan, that can pass through other nets' copper for a price. This is
   our own detail router ("our own core" in the repo map).

What "far better" can be measured as (a proposal):
- every connection Freerouting routes, on every placement of both boards;
- 0 left on all four multichannel placements, the engineer's included, where Freerouting leaves 5;
- every signal connection on One-Air-Max;
- at most Freerouting's vias;
- still several times faster than Freerouting.
