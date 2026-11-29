# ADR-0020: Loom draws its tracks with KiCad's push-and-shove router, with no screen (Loom 1.0); from Loom 2.0 on only as the last fallback (point 13)
- Status: accepted (2026-11-12, M7-T22, M7a's close) as what Loom 1.0 does. **Changed on 2026-11-12 by M7b-T5 (point 13): from Loom 2.0 on, Loom draws all its copper itself, and KiCad's router is only the last fallback.** Points 1 to 12 describe Loom 1.0. For the fallback, points 1 to 7 and point 8's drawing along the plan in shove mode stay true; points 9 to 12 go with Loom 2.0. Proposed 2026-11-07 (M7-T2: the spike and the user's answers "All star 2b" and "apply") **Loom 2.0 became the engine's default router on 2026-11-17 (M7b-T16, closed out in T17; the user's Q26 a): see the last note of point 13, "Closed by M7b-T15 to T17".**
- Date: 2026-11-07

## Context
M7a builds Loom, our own router (`docs/plan/milestones/M7-loom.md`): a global router plans each connection's path, and
something must draw the real tracks. Freerouting (ADR-0016) draws today, through a Specctra file round trip, with its own
idea of the rules. KiCad's push-and-shove router (PNS, `pcbnew/router/`) draws with KiCad's own shapes and rules, but it is
an interactive tool: it had never run in our engine, it routes only the connection you point at, and it was unknown
whether it gives the same route every time.

The T2 spike (`perfboard-router-spike`, spike code deleted in M7-T4) drove PNS over three whole boards with no screen, in
walk-around mode (go round what is in the way) and shove mode (push earlier tracks aside), each board in 4 passes: two
processes, the board opened twice in one process, and one pass next to 8 busy loops. What it found:
- **PNS runs with no screen and no KiCad change.** KiCad's QA log player already drives it on the screen-free base class
  `PNS_KICAD_IFACE_BASE`; our subclass only fills in net codes and names.
- **It did not repeat.** Two causes, both "the first of equal candidates by memory address", and addresses change from run
  to run (the heap's layout follows thread timing too, so turning off address randomisation doesn't help):
  1. KiCad's "attempt finish" (`ROUTER::Finish`) picks the pad it heads for from a pointer-ordered set
     (`TOPOLOGY::NearestUnconnectedItem`). Multichannel's channels repeat, so equal distances are common.
  2. Inside PNS: the obstacle set is ordered by pointer, the spatial index is bulk-loaded from a pointer-hashed set, a
     commit's items come out of pointer-hashed sets, and virtual vias follow a joint table hashed by a pointer.
- **The clock limits were not a cause.** At the limits below, PNS's own "limit fired" messages fired 0 times.
- **Shove broke earlier connections.** Pushing the copper of a branching net (+12V) can lose a segment, leaving a
  connection finished earlier broken and its ends dangling (B312, a KiCad bug).

## Decision
1. **Loom's drawing step is PNS, with no screen,** on our subclass of `PNS_KICAD_IFACE_BASE`. One router per process
   (`theRouter`, `pns_router.cpp`): the drawing runs on one thread; more speed means more processes (ADR-0004, B294).
2. **Loom names each connection's end pad.** It does what `ROUTER::Finish` does (up to 5 `Move` calls toward the end while
   the head still moves, then `FixRoute`), toward the pad it chose. `ROUTER::Finish` itself is not used (B311).
3. **PNS orders by a serial number per item, not by address: KiCad patch 0009** (B296). Every PNS item gets a number when it
   is made; the obstacle order, the commit and update lists, the index's bulk load, the virtual vias, three removal loops
   and `NearestUnconnectedItem`'s ties use it. The user saw the diff before it was applied (Q5). *M7-T12s, KiCad patch
   0010 (B333; the user saw it first):* the router's clearance cache and hull cache (a hull is an item's outline grown
   by its clearance) find items by that number too, not by address.
   - **The bug:** a route's own via has its line as owner (`LINE::AppendVia`), so its clearances went into the
     long-lived cache and were never cleared when the line freed it.
   - **What it did:** a track made later at the same address read a leftover 0.2495 mm (most likely that via's
     hole) instead of 0.1995 mm, and a legal route was thrown away now and then.
   - **How often:** 5 of 200 quiet runs with memory reuse shuffled gave another route before the patch, 0 of 200
     after.

   *M7-T12p, KiCad patch 0011 (B344; the user saw it first):* taking a through via out of the router's root copy no
   longer leaves its layers joined. `NODE::rebuildJoint` split the via's joint by layer, then "unlinked" the via
   through a joint over all its layers, which merged them back: PNS then called an F.Cu and a B.Cu track that met at
   the gone via joined. Loom's rip-up passes take single vias out (point 9), so it counted an open connection as
   routed and its clean-up of loose copper missed 2 track ends (M7-T12g, multichannel's control).
4. **Clock limits out of the way, and counted.** The shove limit is set to the largest value it takes; the walk-around's
   cluster limit to 10,000 ms, the most KiCad's hidden settings allow. A check run counts PNS's own timeout messages: they
   must be 0, so no limit ever changed a route (the user's Q4 a). A patch making the limits count steps (B295) waits until
   one fires. *M7-T12b:* counting turns KiCad's debug messages on (6–13 % of Loom's time), so it stays for tests and check
   runs (`perfboard-engine run --count-time-limits`). Every route's journal entry says instead, at no cost, whether a call
   into PNS ran as long as a limit (`may_have_hit_time_limit`): a limit's clock starts inside one call, so a shorter call
   can't reach it, and "no" is certain (the user's T12b answer Q1 a). *M7-T12h (B348):* the walk-around's limit is
   off too, as large as the shove's: Loom sets the value straight, so it isn't held to the settings' 10,000 ms. A
   cluster's loop goes through a fixed list of items, so a try still ends. Then no route depends on the clock, and
   `may_have_hit_time_limit` is always "no" (with Loom 0.8 a busy machine gave a call of 10 s or more, and smoke's two
   journals differed on that yes/no alone).
5. **A route that breaks a connection finished earlier, leaves a loose end or breaks clearance is not kept.** After `FixRoute` and
   before the route is committed, Loom checks in what PNS would commit that every pair of pads joined earlier (drawn,
   or found joined) is still joined (pads looked up in PNS's root copy: a branch's own index holds only what was
   added in it), and that no track or arc it added or moved has an end touching nothing (shove left 3 such stubs on
   our multichannel placement while every pair stayed joined, M7-T4), and (M7-T12) that nothing it added or moved
   touches another net's copper or breaks PNS's clearance check otherwise (a hole, the edge, a keepout): in shove mode PNS's own last check before fixing a route looks at pads only
   (`LINE_PLACER::FixRoute`), and on One-Air-Max a shoved route was kept touching another net's via: a short. If any
   fails, the route is dropped and the connection tries its next layer; it fails only if no layer works. Both modes
   stay (the user's Q2 b): walk-around draws the board; shove only retries what walk-around left (the user, after
   T2's speed check).
6. **The board stays untouched while drawing** (the plan's T4): PNS keeps the new copper in its own copy; never
   `SyncWorld` in the middle of a job; one commit at the end through `ImportTracks` (T3), with our own short conversion of
   PNS items to board items; widths come from the rules (`m_UseConnectedTrackWidth` off, class widths on, put back when
   the job ends). To start from a cleared board, the board's unlocked copper is held off its track list only while PNS
   copies the board, then put back in its order (the same narrowing idea as ADR-0019; taking it out of PNS's copy after
   would leave KiCad's virtual vias behind).
   **Amended by M7b-T11 (2026-11-14, the M7b plan's T11 rule):** Loom also keeps the board's tracks (the default job,
   `keep`): the board's copper goes into Loom's own copper store as fixed pieces (with `clear`, the locked ones only),
   PNS's copies then hold all of it (with `clear`, the unlocked copper is held off as above), and the import keeps the
   board's tracks and adds only Loom's. Loom never rips them up (`allow_rip_up` alone is refused, BACKLOG B369).
7. **The routing facts are read when Loom routes, beside the `Board`, not in it** (M7-T7): each pad's copper and layers,
   the copper layers, the board's minimums and every net's sizes from PNS's own `ImportSizes`, as the drawing starts a
   route (`model::RoutingFacts`, `kicad::ReadRouting`). In the model build they cost 58 of cm5's 64 ms (budget 15 ms) and
   raised a one-part refresh's p99 by 43 %; read at route time they cost nothing until Loom runs and always follow the
   board's current rules. The `Board` (ADR-0014) stays the placement search's data only.
8. **The global plan steers the drawing** (M7-T11): each connection starts on its planned layer and passes its plan's
   waypoints (kept only where the plan bends more than a cell off the straight line, and every layer change); a layer
   change is a through via placed as KiCad's own router tool places one (the layer pair, the via toggled on, the route
   fixed, the layer switched, the new layer's sizes read again). *M7-T12e (Loom 0.5):* the plan changes layer only in
   a cell where a through via of the net's size fits (`solvers::ViaSites`: clear of pads, holes, the edge and keepouts
   that forbid vias), and the via goes at that cell's site. *M7-T12f (Loom 0.6):* connections with a tight pad
   (`solvers::FindTightPads`: no track of their own fits beside a pad of another net, or of none) are drawn
   first; other nets' paths pay 300 (a via's price then; not moved with the via in M7-T12i) to step into a cell that holds one; and a planned try that stops
   within 3 mm of its end pad is drawn once more from that pad, along the plan reversed
   (`kicad::ReversedConnection`), in the same mode. Waypoints are moved first to the nearest place clear of other
   nets' copper (a via also clear of every pad); one the route can't reach is passed over. Walk-around draws in the
   plan's order (since M7-T12f the tight pads' connections first, then the most crowded, then the shortest since
   M7-T12); the connections left get a new plan that charges more where they failed, and are drawn once more in
   shove mode (point 5's answer). Two settings of the plan were measured into it on multichannel
   (the plan's T11 note): each open layer's preferred direction (alternating; a step across it costs more) and the
   share of an edge's room the plan fills (rounded down). Without them the plan put 85 % of the connections on one
   layer with almost no vias, and PNS left 36–45 of our placements' 200 connections; with them, 7–12. M7-T12's one
   tuning round (its rule committed first) set a step across to 3 times a step, the share to 50 % and the order to
   the shortest first (after the most crowded): 0–1 left on our placements, 5 on the engineer's.
9. **Rip-up and reroute in passes** (M7-T12g, the second re-plan; the rule written in the plan before any code; it
   replaced M7-T12c's one try, which took out up to 3 whole nets and kept 3 of 38 tries on One-Air-Max). After the
   shove retry, up to 4 passes over the connections still left; each pass first plans them again round where they
   failed. A try takes out only the drawn tracks, arcs and vias in the connection's planned way (as PNS's own clearance
   sees them), of any net, then whatever of those nets is left with a loose end (copper that was loose before too); it
   draws the connection, then the connections it broke on new paths, all in walk-around mode. It is kept if at least as many connections are joined as
   before (a sideways step is allowed); otherwise the drawing saved before it (a copy of every drawn item, and the
   joined pairs) and the plan (with the global router's maps) are put back exactly. A connection taken out by 3 kept
   tries is not taken out again, so two connections can't take turns for ever. The passes stop after 4, after two in a
   row that join no more, or when nothing is left: a count of work, not time, so the route is the same on any machine.
   A kept try never joins fewer, so the drawing as it stands is always the best so far; a stop for time keeps it and
   says so (`rip_up_cut_short`, B334), a cancel changes nothing. Shove stays out of the passes: its calls are the slow
   ones. Numbers: the T12g note.
10. **Our own search finds the path; KiCad's router only draws it** (M7-T12h, the user's answers to its design; the rule
   written in the plan before any code; it replaced point 9's passes). KiCad's walk-around searches nothing: it follows
   outlines toward one point, and T12g's passes spent 13.3 of 14.6 s in its redraws on multichannel's control.
   `solvers::PathSearch` (no KiCad) is A* on a 0.025 mm grid in a window round the connection's plan (3 mm, then 10
   mm), on the exact clearances of the routing facts, each obstacle grown by a few µm more so a straight step between
   two free cells stays clear; pads, holes, the outline, keepouts and the board's locked copper are walls, and copper
   Loom drew for other nets is passable for a price. Up to 10 passes over the connections still left: going through
   another net's item costs 5 mm of track times the pass number, plus 5 mm for each earlier time that net's copper was
   taken out (a rising price, as Freerouting's); that copper is taken out with what it leaves loose, the connection
   drawn along the path's corners (walk-around, each corner moved at most a cell), and what was taken out is tried
   again later in the pass. A try whose path isn't drawn and joined is put back exactly. The best drawing seen (after
   the retry, then after each pass that joins more) is the one kept; the passes stop after 10, after 3 without a new
   best, or when none is left. Then a via clean-up: a connection whose copper has a via is searched again for a path
   with no via on a layer both its pads are on, passing nothing, at most 2 mm longer for each via it saves (the
   user's price of a via); if found, its chain of copper is taken out and the path drawn, kept only if the drawn
   chain has fewer vias and is no longer than the old one plus 2 mm a via, and its net's joined connections all stay
   joined. Numbers: the T12h note.
11. **Loom writes the paths its search finds; KiCad's router draws only the ones that don't check out** (M7-T12i, the
   user's answers to its design; the rule written in the plan before any code). An investigation of Loom 0.9
   (`docs/research/loom-left-and-vias.md`) found that the search never failed, and that every connection left was
   lost after it: 21 of 71 were paths KiCad's router refused (it stopped short of the end pad, or the drawn route was
   dropped for a loose end), and 50 were churn from the 3 mm window, which always held a way through other copper. So:
   - **The window is 10 mm from the start**, one search a try.
   - **The search starts and ends at the pads' centre points** (the cells that hold KiCad's anchors), so its path
     can be written as it stands; a pad whose centre cell is a wall keeps point 10's "anywhere in its copper".
   - **`DetailRouter::WritePath` puts the path into KiCad's router's copy as copper:** a track for each straight
     piece and a through via at each layer change, with the sizes KiCad's router takes from the rules there. Every
     piece is checked first with KiCad's router's own clearance check, a via also against every pad. If one collides,
     nothing is written and KiCad's router draws the connection as in point 10 (counted: `paths_written`,
     `paths_fell_back`; BACKLOG B357). A written try is kept by the same test as a drawn one.
   - **A coarse search first** (BACKLOG B350): the same search on 0.1 mm cells (each takes the cheapest of its 4 x 4
     fine cells, a wall only if all are). Every fine path has a coarse path along it, so no coarse path means no
     fine one; otherwise the fine search runs in a corridor 1 mm round the coarse path, and in the whole window only
     if the corridor holds no path. A path is found wherever the fine search alone finds one.
   - **The two via prices** (the plan's and the search's) are picked by one tuning round on the seed placements, by a
     rule committed first; `SessionOptions::loomPrices` sets them for tests and the round. Picked 2026-11-12: the
     plan's via 900 (was 300) and the search's 8 mm (was 2 mm, so point 10's "2 mm a via" is now 8 mm).
   KiCad's DRC stays the judge: the route bar's copper check and the long test run a full DRC on what Loom wrote. The
   first pass and the shove retry still draw with KiCad's router; making Loom draw its own copper in every pass is the
   first task of the next stage (ROADMAP, "The Jetson-class goal", Q3 a), with this ADR changed first. Numbers: the
   T12i note.
12. **A via KiCad's router stacks on an earlier via of its net is taken out** (M7-T12j, BACKLOG B361). Driven along
   our plan, KiCad's router sometimes ends a route with a via on the very spot where an earlier route of the same
   net put one (9 of 83 vias on multichannel's engineer's placement in Loom 0.9's measured route): the same hole
   twice. `DetailRouter::DropStackedVias` takes the later one out after the first pass, after the retry, and after
   the passes with the clean-up. KiCad's DRC calls such a pair "holes co-located", but it skips that check on a
   board whose hole-to-hole minimum is 0 (One-Air-Max), so Loom's tests check the track list itself.

13. **From Loom 2.0 on, Loom draws all its copper itself; KiCad's router is only the last fallback** (M7b-T5, stage 1
    of the Jetson-class goal; the user's Q3 a of 2026-11-11 and the M7b plan approved 2026-11-12; the rule is written
    in `docs/plan/milestones/M7b-loom-stage1.md`, "The rule for T6 to T10", before any code).
    - **Why.** Loom 1.0 is two routers glued together. Its time sits where KiCad's router still draws: 57 to 77 %
      of the step on seven of eight placements (why its vias are high is not known yet). KiCad's router also refused or failed paths our search had
      found (M7b-T2's trace: 60 of its 65 failed fall-backs on One-Air-Max are on copper drawn on the board that our
      search did not see). And nothing can run on several cores while one interactive router holds the copper.
    - **A trial first** (M7b-T5's note; temporary code on Loom 1.0, never committed): the first pass by our own search
      and `WritePath`, other nets' copper as walls, no shove retry. Multichannel: 0 left on all four placements, no
      copper finding, every path written, none by KiCad's router, track 13 to 19 % shorter than Loom 1.0's.
      One-Air-Max: 1 / 4 / 3 / 12 left (Loom 1.0: 1 / 3 / 1 / 7), within the limit written before the trial; there a
      written path that failed KiCad's check still went to KiCad's router, and how many did was not counted.
    - **Where the copper lives:** in our own store, `solvers::RouteCopper`, with no KiCad: tracks and vias in flat
      arrays in the order they were made, who is joined to whom, take-out, and a cheap "put back". The search reads
      it straight. KiCad's router's copy of the board is made once, to read the walls from, and is not touched again
      until the fallback.
    - **What the search must see** equals what KiCad's router would check against: every pad's real shape on each
      layer, holes, copper text, drawn copper, barcodes, keepouts and the edge, read once from KiCad's router's own
      copy. Our wall is never smaller than KiCad's shape, and at most 2 µm larger.
    - **Two checks of our own, then KiCad's as the judge.** The search works on cells. Every piece it wants to write
      is then checked exactly, shape against shape, by our own code. A piece that fails is counted and the try is not
      kept. KiCad's router's collision check is kept as a **cross-check**: a switch for tests, count sheets and check
      runs that looks at every piece of a finished route and counts each difference. A difference is a bug with a
      name, never a rule to switch off. The full DRC stays the judge of every route we test, count or measure.
    - **The first pass** is our search, in the plan's order, other nets' copper as walls, a narrow window round the
      plan first and the wide one if that finds nothing. **The shove retry goes**; what the first pass leaves goes to
      the passes. **The passes and the via clean-up** keep Loom 1.0's rules and run on the store.
    - **The fallback:** after the passes and the clean-up, each connection still left gets one try by KiCad's router
      in shove mode along its planned way, on a copy loaded with Loom's copper, kept only by point 5's checks. Shove
      may move other nets' copper, so the store then takes those nets' copper back from KiCad's router's copy. Counted and named; stage 1's
      exit check allows it at most 1 % of a placement's connections.
    - **A net may join its own copper anywhere** (M7b-T10): a search may start from any copper already joined to its
      first pad and end on any copper joined to its last; a track may end on a track.
    - **The same route every time:** the store keeps items in the order they were made, nothing is walked in hash
      order, costs stay whole numbers, ties go to the lower state.
    - **What goes with Loom 2.0:** KiCad's router's walk-around drawing as the first pass, the reversed try, the
      shove retry as a stage of its own with its second plan, KiCad's router as the drawer of a path our check
      refuses, and point 12's stacked-via fix (our own writer never stacks). Drawing along a plan in shove mode
      stays, for the fallback only. What stays in
      `DetailRouter`: making the copy, the fallback, the cross-check. Patches 0009 to 0011 stay: the fallback and the
      cross-check still run KiCad's router.
    - **What it costs:** our clearances have no second router behind them any more. That is why the exact check and
      the cross-check exist, and why gate G1 asks for 0 copper findings and 0 cross-check differences before
      anything else is built on the store. And the whole step's time is then our search's: in the trial the search
      (with reading the copper out for it) was 91 to 93 % of the step on multichannel.

    - **As built, 2026-11-14 (M7b-T8, T9, T10; where this differs from the text above):**
      - **The fallback is a job option** (`loom_fallback`; the user, Q15 c and Q17 a) and the journal's route
        entry records whether it ran. With it off KiCad's router draws nothing in a route. (It is still made
        for the cross-check and for the trace's look at what is left, both off by default.)
      - **KiCad's router's copy is made more than once:** the walls' reader makes its own, the fallback its own
        (loaded with our copper), the cross-check its own. Not "once" as said above.
      - **The reversed try stayed** in the fallback's drawing (`kernel::DrawOne`: a planned try stuck near its
        end pad is drawn once more from that pad). It went from the first pass, which is no longer KiCad's.
      - **What is left of `DetailRouter`:** making the copy, `LoadCopper`, `Draw` in both modes, `Save` and
        `Restore`, `CollectTracks`, `GetSizesAt`. Its written paths, its take-outs, its chains and its
        stacked-via fix are gone with Loom 1.0's passes (`kernel/LoomSearch.*`, `kicad/PnsRipUp.*`). Patch 0011
        is still needed: `Restore` takes vias out.
      - **A track joined in its middle is split there** (T10), as KiCad's own router makes a T-join, so every
        join is at track ends in our store and in whatever is loaded into KiCad's router.
      - **Two things the exact check taught** (the M7b plan's rule, point 3): a pad's centre point is checked
        before a search, and a leg at a pad runs exactly along its axis.

    - **Amended by M7b-T12 (2026-11-14; the user's Q20 a and Q21 a):** the passes no longer keep Loom 1.0's rules
      unchanged. They have a **memory of crowded places**: a place where a kept try took copper out costs more the
      next time a search goes through copper there. A connection a take-out opens is **drawn again at once**, other
      nets' copper as walls, with no more vias than it had; if it doesn't fit, it waits for its turn as before.
      The **via clean-up may negotiate**: where no path with no via exists, it may move one to three neighbours,
      and it keeps the result only if every connection is joined again and the board has fewer vias. The numbers
      are in the plan's "T12 rule, part 1" and "T12 rule, part 2".
    - **Amended by M7b-T13 (2026-11-15; the user's Q22 b):** the via clean-up **no longer negotiates**. Made
      cheaper first (two vias or more, a 3 mm window), it still cost too much time on multichannel for the vias
      it saved, so it was taken out. The via clean-up has only its plain try again. The memory and "drawn
      again at once" stay. The numbers are in the plan's "T13 rule" and "T13 note".
    - **Closed by M7b-T15 to T17 (2026-11-17; the user's Q26 a): Loom is the engine's default router.** The one
      measured run (T15: 13 placements on 4 boards, a quiet machine) shows the bet of this point held. KiCad's
      router drew nothing in the first pass or the passes on any of the 13 (the fallback is off by default, Q18
      a); there were 0 copper findings on what Loom drew, 0 stacked vias, 0 cross-check differences, and one
      route per placement in every quiet and busy run. Loom left no connection on multichannel or One-Air-Max
      (Freerouting leaves up to 15) and took 4 to 58 s where Freerouting took 14.5 s to 37 minutes. An empty
      `router` now means Loom; `"freerouting"` works by name (ADR-0016 stays true for it); `rip_up` with Loom is
      refused with a hint naming Freerouting. **What missed, said plainly:** Loom uses more vias than Freerouting
      on the denser boards (One-Air-Max 1.34 to 1.75 times: B402, stage 2's first goal);
      Loom's own count of what is left is not KiCad's on kit-dev-coldfire (B419); and Loom does not finish
      kit-dev-coldfire (37 to 52 of 538 connections left: B430). Two smaller gaps: the model digest after undo is shown on one board only (B429), and on one more board, no longer used since 2026-11, one connection stayed unrouted with `keep` (B412). The numbers and the verdict are in the M7b
      plan's "Exit check results".

## Evidence (M7-T2, 2026-11-07; tables in the plan's "Spike results")
Before patch 0009, with KiCad's own finish: 1–4 routes in 4 passes per row. With the end named (point 2): multichannel
repeated in walk-around, One-Air-Max gave 2 routes, shove 1–4. With patch 0009 and the end named, every row:

| Board | Mode | Drawn | Routes in 4 passes | Copper errors on PNS's copper | Whole pass (quiet, warm) |
|---|---|---|---|---|---|
| multichannel, engineer's placement | walk-around / shove | 156 / 154 of 200 | 1 / 1 | 0 / 0 | 7.2 / 41.2 s |
| multichannel, our placement (seed 1) | walk-around / shove | 161 / 176 of 200 | 1 / 1 | 0 / 0 | 5.3 / 14.2 s |
| One-Air-Max | walk-around / shove | 334 / 349 of 492 | 1 / 1 | 0 / 0 | 8.7 / 104 s |

PNS's timeout messages: 0 in every row at the limits of point 4. The count works for both limits: at a 10 ms walk-around
limit it fires 18 times on the multichannel control, at a 1 ms shove limit 108 times on our placement. With PNS's debug
messages on (memory moved around), the same routes. The check of point 5 dropped 2 routes in shove mode on our
placement and 4 on One-Air-Max; walk-around never needed it.

**The patch's cost:** walk-around gives the same routes before and after it on both multichannel placements, so their
times compare: the whole pass 7.8 → 7.2 s and 5.8 → 5.3 s, the median try 1.2 → 2.1 ms and 1.2 → 1.7 ms. The rerun came
right after a 5-minute rebuild, which leaves this machine slower for a while, so the small rise in the median
is not judged; the whole pass did not get slower. No vias
yet (point 2 never changes layer): Freerouting draws 195 and 200 of 200 on the two multichannel placements, with vias.
Shove's speed misses the plan's check on the engineer's multichannel placement (41.2 s against 3 × 10 s); how shove is
used is the user's answer (2026-11-07): walk-around draws the board, shove only retries the connections walk-around
left (T11), and that retry's time counts in exit check 2.

## What it costs, and what could still go wrong
- **Three patches to carry.** 0009 touches 7 router files, 0010 one more (`pns_kicad_iface.cpp`) and 0011 one
  function (`NODE::rebuildJoint`). Every KiCad upgrade must re-apply them, and the spike's S3 test (T4 made it an
  integration test) must still give one route; making a `DetailRouter` throws if 0010 or 0011 is lost
  (`PnsCacheCheck.hpp`, `PnsJointCheck.hpp`; both shown failing without their patch). All are plain bug fixes and could go upstream (B313).
- **Items are 8 bytes larger,** and a few lists are sorted where they were not: no slower over a whole pass (Evidence).
- **Patch 0010 and its check** (M7-T12s): the same routes, and Loom's whole step on multichannel's 4 placements
  +0.1 to +2.9 % against T12d (5 quiet runs each, within their spread); the check (4 tracks, 3 clearance look-ups) is not timed alone.
- **Shove is slow** (the plan's S4), and its broken connections are a KiCad bug we work around, not fix (B312).
- **A memory-order spot the tests don't reach** would show as two routes on some other board. The rerun on three boards in
  both modes is the evidence; every later route bar run checks it again (exit check 3).
- **One router per process** limits speed to one core for drawing (B294).
