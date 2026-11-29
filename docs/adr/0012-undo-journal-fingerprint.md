# ADR-0012: Exact undo by placement, text-state and net-change snapshots; board fingerprint; seeded item IDs
- Status: accepted (2026-10-13: `kicad::BoardEditor` (M2-T5), `kernel::Journal` (M2-T8) and `kernel::Session` (M2-T9) ship it; exit check 5 passes on the core boards). Proposed by the M2-T2 spike.
- Date: 2026-10-12

## Context
M2 needs undo to any revision and a replay that rebuilds the exact same board (feat 5). Headless,
KiCad keeps no undo after `Push()` (ADR-0011: we must pass `SKIP_UNDO`), so our journal must hold
whatever undo needs, and we need a way to *prove* "exactly the same board". The M2-T2 spike
(`perfboard-spike fingerprint | undo | trycost | teardrop`) measured the options on the core and
extended test boards. The spike code was deleted in M2-T11; it is still in git history (last in
commit `4075458`).

## Decision
1. **Board fingerprint** = FNV-1a 64-bit hash (`core::Fnv1a64`) of the board's text, written into
   memory with KiCad's own writer (`PCB_IO_KICAD_SEXPR::FormatBoardToFormatter` +
   `STRING_FORMATTER`, KiCad's compact form; no file is written): `kicad::ComputeBoardFingerprint`.
   Equal fingerprint = the text is almost certainly identical (64-bit hash). Too slow for every edit
   (3–84 ms on our test boards, about 1.5 s on the 81 MB Jetson board); used in tests, checks and replay.
2. **Seed KiCad's item-ID generator before EVERY board load, on the loading thread**
   (`KIID::SeedGenerator`; the generator is per thread). Some files have items saved without an ID;
   KiCad gives them a random one at every load. Seeded, the same file gives the same board in every
   process. The seed changes the result (seed 1 and seed 2 give different fingerprints), so it is a
   fixed engine constant, recorded in the journal header. `BoardLoader` does it (`k_itemIdSeed`, M2-T4).
   *M2-T4 addition:* seeding alone did not make a process's first load equal to its later loads.
   KiCad creates a shared "orphaned net" object (`NETINFO_LIST::OrphanedItem()`) the first time it
   builds any item that can carry a net (pad, track, via, zone), and that takes 3 values from the
   generator, so every ID after it moved (`line_ending_drc_pass`: 492 field IDs). `BoardLoader` now
   creates that object before seeding. The integration test "loading again gives the same
   fingerprint" guards against more such objects.
   **Duplicate IDs later (not a problem in M2):** the seed fixes the IDs of everything made after a
   load too. Once edits create items AND boards are saved, session 1 could create an item with ID X
   and save it; session 2 loads that file, seeds again, creates an item, and it also gets X. Before
   that milestone: seed again after loading (e.g. from the journal) or check new IDs against the board.
3. **Undo = "method A+"**: before an edit, the journal keeps, for each footprint the edit touches
   (keyed by the footprint's ID): its exact position, KiCad's exact angle (a double, not a value
   converted back from tenths of a degree), side and lock; **for every text in the footprint**
   (fields such as the reference, and texts; keyed by the text's ID): its exact angle, horizontal and
   vertical alignment, and mirror flag; and **every net KiCad changed by itself during the edit's Push**
   (item ID + the net it had before). Those are the side effects KiCad produces:
   - turning a text upright changes its angle **and both alignments** (`PCB_TEXT::KeepUpright`,
     `pcb_text.cpp:390-408`, called from `FOOTPRINT::Rotate`, `footprint.cpp:3428-3436`); a flip
     changes the mirror flag;
   - when connectivity is rebuilt, KiCad gives floating vias and tracks the net of what they now touch
     (`CN_CONNECTIVITY_ALGO::propagateConnections`, `connectivity_algo.cpp:710-713`). It stages such an
     item into our commit first, so a `BOARD_COMMIT` subclass (overriding `makeEntry`) records the item
     and its old net; with `SKIP_UNDO` KiCad would throw that entry away. Moving a part back does
     **not** change such a via back, unless the via then touches only a zone (see the amendment at the end).
   Undo restores all of it in one commit: flip back if the side differs, set the angle, set the
   position, set the lock, restore each text's state, then put back the changed nets (newest first).
   About 160–390 bytes per footprint per entry (1 KB on multichannel's 1-pad parts with many texts),
   plus 20 bytes per changed net; plain data, no KiCad objects.
   *Added in D1-T17c (B173):* KiCad's own net changes are stored sorted by item ID, since the order KiCad
   lists them in changes after a full connectivity rebuild (every DRC runs one); a replay compares them per
   item, so journals saved before still replay.
4. **"Try and take back" (ADR-0005's T2 tier) = Push + undo with A+**, not KiCad's
   `RevertToCheckpoint` (see the amendment in ADR-0005).
5. **Always `SKIP_TEARDROPS`** in M2 (ADR-0011 rule 3 confirmed): teardrops near a moved part go
   stale, like zone fills, and `ApplyResult` reports it.

## Evidence (M2-T2, Release, 2026-10-12)
**Fingerprint** (5 runs per process, 2 processes per board):
| Board | Text | p50 | Same 5× | Same in 2 processes |
|---|---|---|---|---|
| ecc83 | 133 KB | 3.1 ms | yes | yes |
| One-Air-Max | 2.1 MB | 40 ms | yes | yes |
| cm5_minima | 2.9 MB | 59 ms | yes | yes |
| RoyalBlue54L | 3.2 MB | 61 ms | yes | **no**: 4 fields saved without an ID got random IDs; **yes with the seeded generator** (3 processes) |
| tinytapeout, coldfire, pic_programmer, multichannel, and one more board, no longer used (2026-11) | 0.5–3.8 MB | 10–84 ms | yes | yes |

**Undo exactness** (random move / rotate incl. 33.3°, 0.1°, -123.4° / flip / lock edits, each undone,
fingerprint before the edit vs after the undo; every edit's fingerprint changed, so the check works):
| Method | Result |
|---|---|
| A: position, exact angle, side, lock | **fails on every board**: 157 of 1,000 on ecc83, 8–14 of 100 on the others; all rotates and flips. KiCad turns footprint texts by 180° to keep them readable, and that depends on the path the part took (e.g. a reference text at 270° before, 90° after). |
| A+ v1: A + every text's exact angle | 0 in ~5,500 checked edits on 6 boards, then **broken by the M2-T2 review**: texts with left/right/top/bottom alignment that keep themselves upright (33 of 300 on an ecc83 copy with left-aligned references; 3 of 12 on Jetson). |
| A+ v2: v1 + text alignments + mirror | fixed that (0 of 1,000), but the full re-run found **plain moves** failing: 1 of 40 on Jetson, 1 of 50 stacks on RoyalBlue, 6 of 150 on multichannel. A via changed its net (e.g. Jetson GND → +3V3) and moving the part back didn't change it back. |
| **A+ (final): v2 + nets KiCad changed by itself** | **0 mismatches in 2,400 checks covering 6,540 checked edits (19,140 edits run) on 11 boards** (ecc83, One-Air-Max, cm5, RoyalBlue54L, tinytapeout, coldfire, pic_programmer, multichannel, Jetson, the left-aligned ecc83 copy, and one more board, no longer used since 2026-11). Most boards: 1,000 single edits checked every 10th, and 100 stacks of 10 edits undone newest-first, checked every 2nd; Jetson: 40 single edits and 10 stacks, all checked; the ecc83 copy: 1,000 single edits (seed 2), all checked. Undo p50 / p99 (final runs): 0.46 / 1.6 ms (ecc83), 2.8–2.9 / 5.6–6.0 ms (One-Air-Max), 3.3–3.4 / 6.2–7.0 ms (cm5), 39–41 / 60–63 ms (Jetson). (The v2 failure runs were overwritten by the final run; their counts are from the run log.) |
| B: a KiCad copy of the footprint (`MakeImage`), swapped back like KiCad's own revert (`board_commit.cpp:961-978`) | exact on ecc83 and coldfire, but **fails on 4 boards even for plain moves** (36–94 of 100): KiCad's footprint copy gives custom (non-mandatory) fields such as "LCSC Part" a new ID. The footprint copy clones them (`footprint.cpp:256-274`), and `PCB_FIELD`'s copy keeps the clone's new ID because the ID member is const (`pcb_field.cpp:57-61`); mandatory fields get their ID set back. 6–22 KB per entry. **Rejected.** (Probably an upstream KiCad bug: a one-line patch would make B and `RevertToCheckpoint` exact, but A+ needs no patch and is 100× smaller.) |

**Try and take back** (move 1 or 10 footprints and take it back; 500 tries, checked every 50):
| Board | KiCad stage + `RevertToCheckpoint` p50 / p99 | Push + A+ undo p50 / p99 |
|---|---|---|
| ecc83, 1 / 10 parts | 0.37 / 1.2 · 2.2 / 5.3 ms, exact | 0.68 / 2.2 · 4.5 / 11.1 ms, exact |
| One-Air-Max, 1 / 10 | 2.3 / 5.0 · 4.7 / 7.4 ms, **not exact (10 / 10)** | 5.0 / 8.8 · 10.4 / 15.0 ms, exact |
| cm5_minima, 1 / 10 | 2.8 / 5.5 · 5.6 / 9.5 ms, **not exact (5 / 10, 10 / 10)** | 5.9 / 12.5 · 12.2 / 26.4 ms, exact |

**Teardrops** (RoyalBlue54L, footprint U6 with 76 teardrops near it, moved 1 mm and back):
with `SKIP_TEARDROPS` the board comes back exactly (263 teardrops, same IDs); without it KiCad
rebuilds them: 263 → 270 → **262**, 43 new IDs, fingerprint differs.

## Consequences
+ Undo is exact on every board we tried, with small plain-data journal entries (no KiCad objects in
  the kernel), as fast as one commit.
+ Replays can be proven with one number, in any process.
− **A+ is a hand-made list of "what KiCad changes as a side effect", and it was wrong twice before it
  held.** Version 1 (text angles) passed ~5,500 checked edits on 6 boards; the M2-T2 review broke it
  with left/right-aligned upright texts (none of those 6 boards has one; Jetson has 5,656). Version 2
  then failed on plain moves through net changes on 3 more boards. Each gap only showed on a board
  that had the feature, which is why the corpus has many boards. If KiCad adds another side
  effect, or a board has item types we haven't seen, undo silently stops being exact. Guards: the
  M2 integration test "random edits, then undo to revision 0, fingerprint equal" on the core boards
  in every `scripts/test.sh` and on the extended boards in smoke; a test board with left/right-aligned
  upright texts; Jetson in the stress tier. A mismatch means: find the new side effect (`--dump` shows
  it) and add it to the snapshot. Untested so far: reference images inside footprints (KiCad moves and
  rotates them by deltas, so they could drift), text boxes, dimensions in footprints.
− **The seed only makes LOADING repeatable.** Every `BOARD_COMMIT::Modify` copies the item, and the copy
  uses up generator values (new IDs for its custom fields). So an item created by a later edit gets an
  ID that depends on every earlier KiCad call, dry runs included. M2's edits create no items, so M2 is
  safe; once edits add items (tracks, vias, teardrops), the journal must record the IDs they got and
  replay must give them the same IDs.
− A+ covers placement edits only. Edits that add or remove items need another journal form.
− Capturing the net changes needs a `BOARD_COMMIT` subclass in `src/perfboard/kicad` that overrides
  `Push` and `makeEntry` (protected, virtual), recording only modifications. No KiCad patch, but it has
  limits: it only sees items KiCad stages for the FIRST time during Push (an item already staged by us
  is not staged again, `commit.cpp:125-127`), and a footprint child is staged as its footprint. That
  is safe for placement edits (pads and zones never change net; only footprints are staged by us), but
  not for an undo commit that stages vias itself. So `BoardEditor` (M2-T5) must, after every Push,
  check that the connected items it staged still have the net it set, keep each undo commit's own
  side effects in the journal (an undo is a new revision), and reset its "pushing" flag even if Push
  throws (and treat a throwing Push as fatal for the session: the board state is then unknown).
− KiCad's own `RevertToCheckpoint` is about twice as fast but not exact on real boards and gives the
  candidate no connectivity; we don't use it.
− The fingerprint changes the board for boards that embed fonts (KiCad's writer embeds or removes them
  first) and then depends on the fonts installed; untested (no test board embeds fonts). M2-T4 adds a test.
− Text shapes depend on the fonts installed on the machine (tinytapeout asks for "FreeMono", which
  this machine doesn't have, and KiCad substitutes another). The fingerprint hashes file text, so it
  isn't affected, but DRC results on text could differ between machines (M2-T12, M5).

## Amendment (SK-T10, B241, 2026-11-05)
A via that touches only a zone takes the zone's net when KiCad looks at it again, and only a full rebuild looked at all
of them. So a part moved off such a via left it on the part's net until the next DRC, which then changed the board
outside any commit, and the journal didn't replay. Patch 0006 makes a removed item mark the vias it touched for a new
look, and passes that net change through the commit, so it is recorded like any other. Moving the part away now gives the
via the zone's net back in that same edit. Journals made before this patch with such a via don't replay.

## Amendment (M5-T10, B7, B8, B477, 2026-11-18): a refill entry, and a part's own zone fill in the placement undo
Two additions, both decided in M5-T10 (the lead reads them with the task).

1. **A new journal entry kind, `REFILL`.** A refill of every copper pour on request is one journal entry of its own, so an
   undo can step over it. Its undo step is the route step's form (ADR-0016 point 7): a routing step with no created or
   removed items, whose summary holds the fills after it (one 128-bit hash per pour and layer, `fills_after`). The
   saved fill polygons and the pad and via zone-layer overrides stay in memory (`RoutingRecord`), so the undo is exact
   in the session that made it; replay fills again and compares the hashes. The reader checks a `REFILL` entry's shape
   (no ops, no footprints after, one routing step with no items). The file format grows by one value of `kind`: journals
   without a refill are byte for byte as before, and an engine older than M5-T10 refuses a journal that has one.
2. **A part's own zone fill in the placement undo record.** KiCad empties a footprint's copper zones whenever the
   footprint moves, turns or flips (`ZONE::OnFootprintTransformed`), and its zone fill fills the board's zones only, so
   a placement undo (A+, point 3) gave the board back without that fill (B477). Each placement commit now saves the fills
   of the copper zones inside the footprints it touches, before it changes them (`UndoRecord::partFills`, an opaque
   shared handle in memory only, as `RoutingRecord::fillsBefore`), and `RestorePlacements` writes them back in its own
   commit after the footprints are back. Records merged by `UndoPath` keep every save, oldest first, and the oldest save
   of a zone is the one put back, as a footprint gets its oldest snapshot. Nothing of it is written to the journal, and
   a record compares equal without it, so journals and replay are unchanged: a replay makes the same edits and saves the
   same fills again. Boards whose parts carry no copper zone save nothing.
