# ADR-0019: The scoped DRC is KiCad's own checks, run on a narrowed view of the board
- Status: **accepted (2026-11-17, M5-T7b)**, by its own condition: M5-T4's re-run read 0 on the last 3 boards, and M5-T7 built it (T7a: the engine code; T7b: the check program's six-board run, 0 differences and 0 misses, below). Proposed 2026-11-07 (M5-T3); the user chose this way over the planned copy (T3's Q1 a), before a review corrected the numbers below, and has since been told the corrected ones. **Checked again at M5a's close (M5-T13, 2026-11-18):** still true as written, with points 2 and 6 read with these notes: the proof (`scripts/scoped-drc-check.sh proof`) runs start to end with 0 problems on 14 boards, kicad-cli's second look included (the M5 plan's "M5a exit check results"); a test now pins the list of providers a check runs (`ScopedDrc::GetProvidersRun`, B625); the eight part-only providers that give only "full DRC only" types since M5-T11 still run, because skipping them showed no gain by the rule written first (B627)
- Date: 2026-11-07

## Context
M5's promise: after every edit, within milliseconds, what the edit broke or fixed, with no silent miss. A full DRC of One-Air-Max
takes about 0.67 s as loaded, and about 0.8 s after many edits. KiCad has no way to check only some items: its checks ("providers") walk the board's lists.

The plan weighed these before measuring (M5-T3, numbers written first, One-Air-Max, warm, p50 / p99):

| Way | Result | Verdict |
|---|---|---|
| D1: one `RunTests` with every type on "ignore" but one | 185 / 292 ms (target ≤ 15) | No. Its cache step is the cost |
| D2: a cheap provider alone, on the whole board | courtyards 7.0 / 15.0, connectivity 9.0 / 19.6, hole size 3.3 / 15.6, text mirroring 1.0 / 2.4 ms (target ≤ 5) | No. Most miss, and connectivity also needs the pour map a commit clears |
| D3 as planned: our own copy of KiCad's pair tests | not built: about 300 lines copied, to be kept equal to KiCad's at every upgrade | Not needed |
| A KiCad patch so providers take an item set | not built: the plan called it big | Not needed |

While reading the code for D3, a simpler way appeared, so the spike tried it first.

## Decision
1. **Run KiCad's own providers, with `BOARD::Tracks()`, `Footprints()`, `Drawings()` and `Zones()` narrowed for the length of
   the run.** Then put the lists back. No item changes, and no commit is made. The rules, shapes, special cases and message
   texts are KiCad's, so they can't drift from KiCad's. One small class holds the narrowing, and puts the lists back even if
   a check throws.
2. **Each provider sees what it needs:**
   - pairs of items (`clearance`, `courtyard_clearance`, `hole_to_hole_clearance`, `silk_clearance`, `solder_mask_issues`,
     and since M5-T8a `physical_clearance`): everything within the board's reach of the moved part, all board edges,
     rule areas;
   - one item at a time (`disallow`, `edge_clearance`, `footprint checks`, `hole_size`, `miscellaneous`,
     `text_dimensions`, `text_mirroring`, `annular_width`, and the track and via size checks `width` and `diameter`):
     the moved part, all board edges, rule areas (since M5-T11 only `disallow` and `edge_clearance` give types an
     answer keeps; the rest still run: B627);
   - `connectivity`: the tracks and vias of the touched nets, and those near the part's old and new places;
   - **"full DRC only", and the answer lists them as not checked:** `solder_mask_bridge`, whose provider runs for `silk_over_copper` but
     whose bridges aren't promised (see below); and these, not run: `copper width`, `sliver checker`, `zone connections`, `length`, `microvia_stack`, which read pads, whole nets or pours;
     `creepage`, which no test board exercises; and since
     M5-T7a `library_parity` (a move can't change its answer, and it draws KiCad IDs). (`physical_clearance` was on
     this list until M5-T8a; it reports `clearance` and `hole_clearance`, so it runs now: point 8.)
   - **Since M5-T11 (2026-11-18, the proof's gate, exit check 4):** the 29 types whose providers run here but that the
     proof did not show with enough findings about an edit are "full DRC only" too: their findings are left out and
     each is listed not checked (`kicad::NotShownYetTypes`, the M5 plan's covered-type table names them). A type comes
     back when a proof run shows it on a planted board (BACKLOG B628).
3. **Don't call `DRC_ENGINE::RunTests`.** Its cache step rebuilds connectivity from the board's lists, so a narrowed run would
   lose the rest of the board's connections. We build what the providers read ourselves: about 85 lines, based on
   `DRC_CACHE_GENERATOR::Run` (the copper tree, courtyard and net-tie caches, the largest clearances). It skips KiCad's barcode case.
4. **"Moved" includes what KiCad re-netted.** Moving a pad can give a track another net by itself. Those items come from the
   commit's own list (`UndoRecord::netChanges`) and count as moved, so what is near them is judged again.
5. **Copper pours stay out,** as the plan's "pending refill": a finding that names a zone is left out on both sides.
6. **A small thread pool for the narrowed run:** 2 threads, back to all of them for a full DRC. Waking 8 threads costs more
   than the checking: on One-Air-Max the copper checks take 12.8 / 25.5 ms with 8 threads and 4.3 / 7.4 ms with 2, on the same
   edits. Cutting the pool and restoring it takes 2.6 / 3.3 ms, needed only around a full DRC. **Checked once in M5-T7b**
   (the rule written first: 2 stays unless another size has a p99 at least 20 % lower). The build machine (AMD EPYC 7B13, 16
   threads), quiet by `scripts/timing-rule.py` (cm5 one-part scores 1.69 million a second, One-Air-Max full DRC 412 ms),
   110 edits a size, the first 10 untimed, the same edits and answers at every size; `Apply` plus the scoped check, p50 / p99 ms:

   | board | 1 thread | 2 threads | 4 threads |
   |---|---|---|---|
   | **One-Air-Max** (the rule's board) | 15.1 / 26.2 | 14.8 / 25.1 | 15.7 / 24.0 |
   | ecc83 | 6.1 / 22.5 | 6.3 / 22.9 | 6.2 / 22.4 |
   | cm5 | 51.4 / 191.2 | 42.2 / 157.5 | 40.5 / 129.2 |
   | multichannel | 6.1 / 13.0 | 6.2 / 12.7 | 6.4 / 11.8 |
   | kit-dev | 21.0 / 40.8 | 20.6 / 39.5 | 19.8 / 34.7 |
   | tinytapeout | 124.0 / 168.7 | 80.6 / 126.3 | 95.2 / 138.9 |

   4 threads is 4.4 % lower than 2 at p99 on One-Air-Max, so **2 stays** (`kicad::k_scopedDrcThreads`; a `Session` can set
   another through `SessionOptions::scopedDrcThreads`, which only the check program does). cm5 is 18 % lower at 4 threads,
   tinytapeout is best at 2.
7. **An edit that moves a board edge** (M5-T7b): a part that carries any graphic on Edge.Cuts or Margin changes the board
   outline for every item, near or far. For such an edit (an `Apply` of any number of ops, or its undo) the six types that read
   the outline are "not checked", with the reason "the edit moved a board edge: run a full DRC": `copper_edge_clearance`,
   `copper_outside_board`, `silk_edge_clearance` (the edge provider), `invalid_outline` (the misc provider), `silk_overlap` and
   `silk_over_copper` (the silk provider checks a target only where it meets the outline). On tinytapeout this left 3 of 112
   edits' outline types, 165 changes, to the full DRC.
8. **Things found by place or by name** (M5-T8a, on the test board `tests/boards/custom-rules`):
   - `physical_clearance` runs on the near view (B458): it reports `clearance` and `hole_clearance`, which the answer
     lists as checked. Its pairs lie within the largest physical clearance, part of the board's reach. That largest
     clearance is worked out as KiCad's cache step does, its barcode branch included: with no physical rule of the
     user's, KiCad's own rule keeps 1 mm round a barcode, so on a board with a barcode the check runs (M5-T8a's review).
   - A **place part** changes, by moving, which rules hold for items under its old and new place that didn't move: a
     part that carries a keepout (KiCad's own keepout rules), and on a board whose rules find things by place
     (`intersectsArea`, `intersectsCourtyard` and the like: KiCad's `HasGeometryDependentRules`) every part, since any
     rule may name its courtyard or one of its zones. For an edit that moves one, every provider judges again the items
     within the reach of the part's old and new place (the place view) against everything within the reach of those
     items' own boxes (a long track or a big part reaches far), and the answer names the place view's items
     (`placeScope`, never a board edge or a board zone, which are in every list): a finding that names one is about
     the edit.
   - On a board whose rules find things by place, the narrowed lists keep every zone (a rule may name a pour) and every
     part that carries one, and the courtyard index rules read is the whole board's, so a lookup by name never misses
     a far area or courtyard.
   - A rule that uses `fromTo()` reads a cache only a full DRC builds, and its answer can change far along a touched net.
     If such a rule sets anything the scoped run checks, every type is "not checked" on that board (`k_FromToRule`); one
     that sets only what a full DRC alone checks (a length, a skew: vme-wren's) changes nothing.
   - A part that carries a copper zone: its zone is a pour ("pending refill"). KiCad unfills a part's zones whenever
     the part moves.
9. **A check of parts named, not of an edit** (M5-T8b: `RunDrc` by items or region): the same narrowed runs, each
   part's box as it is now standing for its place before and after, nothing re-netted. The answer keeps only the
   findings that name an item of those parts or of their place view, and the `unconnected_items` on their nets
   (counted per net: KiCad picks which pairs it names). Findings with a pour are never looked at there, and every
   report says so, with each type it left out and why.
10. **An edit's check feeds the findings kept since the last full DRC** (M5-T9): `Apply` and `Undo` with `scoped_drc`
   run point 1's check on the committed edit, and `kernel::FindingSet` (no KiCad) turns it into the edit's new,
   changed and resolved findings, judged edit by edit by full DRCs in the check program (no drift, the sum, the
   lists). The types a check leaves out go stale near the edit, and the answer counts them.
11. **A refill resets the kept findings** (M5-T10, B614): a refill on request changes the pours' fills, and through
   them which pads are joined, so the findings kept since the last full DRC are no longer known afterwards (as after a
   route). A refill moves no part, so it has no scoped check, and neither has an undo back over one; both answers say
   why. Point 5 stays: a scoped check never looks at pours, fresh or stale (B497); after a refill a full DRC is the one
   that checks them, and it starts the kept findings again.

## Evidence (`perfboard-drc-spike`, M5-T3's program, now deleted, 2026-11-07, quiet by `scripts/timing-rule.py`; the plan's "M5-T3 results" has all of it; and M5-T7b's check program)
- **Exact, at 8 threads and at 2:** 0 differences from a full DRC on ecc83, One-Air-Max and the mixer (100 edits each), and at 8 threads on vme-wren (20 edits, rules by area)
  and Jetson (10), leaving out any type at KiCad's cut-off in that edit. On cm5, kit-dev and tinytapeout, 263 `clearance` findings were
  missing at 8 threads (266 at 2). All say an actual of 0, are shorts in the near run on the same pair and layer, and `shorting_items` was at its cut-off.
  Past that cut-off, a full DRC calls an overlap `clearance`. M5-T4 removes the cut-off and must show these at 0.
- **Fast (One-Air-Max, 2 threads, on a board 100 edits have messed up):** copper checks 4.3 / 7.4 ms; the whole `Apply` with every near
  check 20.5 / 35.0 ms, the slowest of 100 at 49.9 ms. Against a full DRC of 801 / 1,178 ms. The user set the target to 40 ms p99.
- **It leaves nothing behind, as far as the tests reach.** 60 near checks a board in a row, from the board as loaded: the board's fingerprint and unrouted count never changed; 72 judged by a full DRC with 0 differences and all per-net counts equal. The same edits with near checks off give the same full DRC results on ecc83, One-Air-Max and the mixer. On the 3 boards at the cut-off, two runs with near checks off differ as much as on against off, so this test can't tell there: T4 decides. It only sees what outlives a full `RunTests`, and nobody has planted a leak yet to see it caught (T11). (M5-T11 did: the break "lists not put back" is caught, 123 problems on ecc83, and stays one of the proof's breaks.) One per-net mismatch in an earlier chain is unexplained (B289).

- **M5-T4, with KiCad's limit lifted (patch 0008):** 0 differences on all 8 boards, over 17,000 findings compared, and the
  same full DRC with near checks on and off on all six. It found two misses the spike's engine reset had hidden: a turned part's
  cached box is the old one until the board's time stamp moves, so the near check moves it first; and a re-netted via needs the
  size checks. Both fixed.

- **M5-T7b, the engine code judged (2026-11-17, cloud machine, `scripts/scoped-drc-check.sh judged six`, pool 2):** 100
  one-op and 10 five-part edits a board, each judged by a full DRC; the answer's own claims checked (its board-edge flag,
  its list of types not checked); every scoped finding outside the edit also in the full DRC; a chain of 60 checks from the
  board as loaded:

  | board | findings compared | differences | misses | outside the edit (not in full DRC) | unconnected per-net counts compared (touched / all) | mismatches | chain compared / differences |
  |---|---:|---:|---:|---|---|---:|---|
  | ecc83 | 2,995 | 0 | 0 | 2,553 (0) | 228 / 777 | 0 | 200 / 0 |
  | One-Air-Max | 1,800 | 0 | 0 | 3,063 (0) | 315 / 5,997 | 0 | 85 / 0 |
  | cm5 | 3,614 | 0 | 0 | 7,835 (0) | 335 / 7,044 | 0 | 266 / 0 |
  | multichannel | 1,090 | 0 | 0 | 762 (0) | 326 / 7,810 | 0 | 37 / 0 |
  | kit-dev | 5,447 | 0 | 0 | 1,773 (0) | 576 / 14,102 | 0 | 217 / 0 |
  | tinytapeout | 3,976 | 0 | 0 | 4,159 (0) | 322 / 5,232 | 0 | 177 / 0 |

  The chain's fingerprint and unrouted list never changed. vme-wren (20 + 2 edits) and Jetson (10 + 1), recorded: 0
  differences, 0 misses. The first run of this program found a silent miss: a five-part edit moved tinytapeout's J15, a part
  that carries Edge.Cuts shapes, and 28 `copper_edge_clearance` findings of copper that never moved, two `invalid_outline` and
  two far `copper_outside_board` were missed. Hence the board-edge rule (point 7).
- **What the product changed from the spike (M5-T7a, T7b):** the library checks don't run (a move can't change their answer,
  and their footprint copy draws KiCad IDs), so their types are "full DRC only"; findings go through the full DRC's own steps
  (the rule's severity, the board's exclusions, names looked up on the board thread); the pool rule of point 6; each moved
  part's box from just before the edit, kept in memory beside the journal entry; any number of parts in one edit, and an
  undo; it works before any full DRC (KiCad's `RunTests` stopped at its first progress question sets the providers up); the
  throw-away shapes KiCad makes to report a finding get nil IDs, so a check draws no ID on the board thread.

## What it costs, and what could still go wrong
- **A `const_cast`.** BOARD hands out its lists read-only. The board object isn't const, so the cast is legal, but it goes
  around what KiCad meant. Only this one class does it, single-threaded, and an upgrade that changes the lists fails to
  compile or fails the oracle. The rule "change the board only through commits" still holds: no item changes and nothing
  else can see the narrowed lists. A small patch could replace the cast later.
- **Solder mask bridges can't be promised** (`solder_mask_bridge` stays full DRC only). A mask shape pairs all it exposes at any
  distance (`drc_test_provider_solder_mask.cpp:616-623`), and One-Air-Max has mask strips 6.3 mm long against a reach of 2 mm, so a far
  track under a strip isn't in the near view. We also keep only 2 of a bridge's 3 items until M5-T5. Nothing shows this happening yet: it's from reading the code.
- **Rules that look things up by name read the narrowed lists** (closed in M5-T8a, point 8): on a board with such rules
  every zone and every part with a zone stay in the lists, the courtyard index is the whole board's, and every edit is
  judged on its place view; `fromTo()` that sets anything checked leaves every type to the full DRC. Shown on
  custom-rules: an area found by name that is a pour, a courtyard found by name whose finding is of a via that never
  moves; each test fails with the fix taken out (a probe build). Not shown by a planted case, written from KiCad's code:
  the whole-board courtyard index and the kept zone parts matter only for an item at the far side of a place view
  (B478). A rules file that doesn't read leaves every type "not checked" (`k_RulesUnreadable`); the board still opens.
- **The place view's cost** (B478): on a board whose rules find things by place, every edit is a place edit (every
  part counts, though a rule may name only some), and the pair view is one box round all the place items grown by the
  reach, so its pair checks can come close to a full DRC's. Items named per place edit (`t8a-all2`): Jetson about
  12,000, vme-wren about 1,450, RoyalBlue54L about 880, layer-rules about 184, custom-rules about 27. Paid on every
  check: the component classes counted again for every part; on such a board also every footprint's courtyard rebuilt
  and every zone in the lists, so `disallow`'s keepout-by-pour cache and `physical_clearance`'s pour self-checks run each
  time. No time was taken (T9's). The pair view's share of the board's tracks, parts and drawings on place edits
  (`t8a-all3`): RoyalBlue54L 96 %, Jetson 94 %, layer-rules 59 %, custom-rules 51 %, vme-wren 13 %.
- **The check of parts named (point 9)** was judged on one board only after M5-T8b (its review, B499). Since M5-T9 the
  check program judges `RunDrc` by items on every board of its run (`PartsPass`: about 20 seeded parts, every edge
  and keepout part and one shared refdes, at load and after each jump, flip and planted edit; the M5 plan's "M5-T9
  notes" has the counts). Its `BOARD_EDGE` is also
  over-careful: a named edge part's own pads against the outline are left out with the far findings (B453).
- **Parts that carry board edges** (done, point 7): an edit that moves one leaves six types to the full DRC. Checking the whole
  edge again would give an answer instead (B453). **Parts that carry keepouts or copper zones** (closed in M5-T8a, point 8):
  a keepout part's edit is judged on its place view (custom-rules' K1, Jetson's BT1 planted in every run); a part's copper
  zone is a pour. An undo can't give a part's zone fill back (KiCad unfills it on a move; B477), which is the editor's gap,
  not this check's.
- **The `physical_clearance` gap** (closed in M5-T8a, B458): the provider runs on the near view. custom-rules' P1 planted
  0.85 mm from a copper line under a 1 mm physical rule: the full DRC's two `clearance` findings are in the scoped
  answer, and without the provider they are missed (a probe build).
- **A near run before any full DRC** (B285): done in M5-T7a (KiCad's own set-up, the board outline built). Shown in
  M5-T8a (B457): custom-rules' S1, a silk text swept across a 1 mm slot, gives the same answers before and after a
  full DRC at 235 places; without the outline, 68 places differ (a probe build).
- **Big parts and big nets are slow:** cm5's largest parts take 100 to 130 ms at the slow end, and on tinytapeout `connectivity` over the touched nets takes 45 / 56 ms at 2 threads. The speed target is written for One-Air-Max.
- **Silk findings' places can't match.** Which point KiCad reports for two text shapes depends on its search tree, and an edit
  far away can change it. Two full DRCs with no edit agree, and two with an edit between them don't, on pairs nothing touched.
  So the plan's "position must match" can't hold for `silk_overlap` and `silk_over_copper`, by any method short of a full run. The user dropped it for these two types (T3's Q2 a), and the report must say so.

## Consequences
- M5-T7 and T8 get much smaller, and cover silk, which the plan had as full DRC only. T7's list of special cases to copy goes away; its tests stay.
- `perfboard-scoped-drc-check` (`scripts/scoped-drc-check.sh`, M5-T7b) judges it on any board; the M5-T3 spike that showed it is deleted, its evidence kept in `build/spike-t3/`.
- The oracle (`tests/integration/kernel/ScopedDrcOracle.*`) stays, and runs at every KiCad upgrade.
- `scripts/vs-kicad.sh` gets its scoped row from this.
