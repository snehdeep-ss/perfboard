# ADR-0031: The readable schematic drawing: a measured bar, two ways of drawing, our own wire router
- Status: **accepted** (2026-11-29, M8b2-T10; it was proposed on 2026-11-20 by M8b2-T2). The exit run (M8b2-T9) showed: 12 of the 15 checks of the 3 designs pass; beacon-like R5 (26 of 70 against the engineer's 35 of 75), `recovery_usb` R1 (74 labels on 46 nets against 1.3043) and R4 (9 of 43 against the engineer's 20 of 43) miss, and the user accepted that miss with the limits unchanged; the other reference designs pass (39 of 50 pairs, 78.0 %); the user's OK on all 3 pairs at G2; 0 hard-rule breaks; the proof, the guards, old parts, ERC and same bytes all hold. Check 6's speed bars missed (one op's p99 about 260 ms against 150; one undo after 200 transactions 3.0 to 3.15 s against 3 s) and the user accepted that too
- Date: 2026-11-20

## Context
Part 1 of the schematic engine (ADR-0030) draws a schematic that is correct, stable and plain: every pin gets a
short wire and a label, and no wire joins two pins. Launch C wants a sheet a reviewer can read (BACKLOG B74). The
user set the bar (Q65 a): a readability score at a number taken from engineers' sheets, plus the user's own OK on
three sheets side by side. A spike measured first (`docs/research/schematic-readability-spike.md`; KiCad `137344c0`;
20 engineers' sheets from 11 projects):
- **Engineers draw most connections as wires and use about one label a net** (medians: 64 % of the pins on signal
  nets are wired; 1.04 labels a net). Part 1's drawing wires none.
- **A netlist can't say which chip a small part "belongs" to.** The user chose the meaning "drawn at a chip it is
  connected to"; the grouping rule then agreed with marks made by eye on four sheets (93 to 100 %).
- **Engineers' sheets spread widely.** The three review designs' own engineers meet the median-based bar on only 8
  of 15 numbers.

The rules are in `docs/plan/milestones/M8b2-readable-drawing.md` ("T2: the lead's rules").

## Decision
1. **The bar is a score of five numbers, worked out from a layout or a file, never by eye,** each within 25 % of
   the engineers' median (R4 within 10 points): R1, labels for each signal net, at most 1.3043; R2, wire crossings
   for each signal net, at most 0.2528; R3, wire detour (wire length over the shortest a wire tree could be), at
   most 1.4973; R4, the share of small parts drawn at a chip of their group, at least 52.21 %; R5, the share of
   signal pins joined by wire, at least 47.68 % (the user's Q101). The numbers were set before any readable drawing
   of ours existed; only the user may lower them. Nets are counted as on the engineer's sheet (Q98).
2. **A check passes by the bar, or by being no worse than the engineer's own sheet of the same circuit** (Q100,
   Q102). On the three review designs that is 15 checks, and all must pass; on the other reference designs 75 % of
   the judged checks. Every limit is written in the plan before any drawing of ours is measured.
3. **What the score can't say stays the user's to judge** (gate G2). R4 says "at a chip it is connected to", not
   "at its own chip". R5 counts an ugly wire as a wire. Where an engineer's own sheet is poor, we are only asked
   to be no worse.
4. **Hard rules are pass or fail:** nothing overlaps, by KiCad's own boxes; everything on the 1.27 mm grid and the
   page; no wire touches another net's connection point or runs along another net's wire; the netlist proof after
   every change (ADR-0030, point 6); no new kind of ERC error.
5. **Two ways of drawing, both a function of the journal** (Q92 a). Every ordinary change places only its new parts:
   nothing drawn before moves, and only nets the change touched are drawn again. A tidy op (`LayoutSchematic`)
   lays out whole sheets anew, as its own journal entry; the AI calls it once before a person looks, and the tidy
   sheet is what the bar judges.
6. **Our own wire router, on KiCad's 1.27 mm grid, and no outside library** (Q96 a): a best-first search with
   whole-number prices and fixed tie-breaks, stopped by a count of states taken off its queue, never by a clock.
7. **A valid change is refused only for lack of space (`SHEET_FULL`), never for a wire, and never for a label's
   place in a tidy layout.** Parts are placed by rule, each pin with room for its own label. A wire the router
   can't draw leaves that label in place, and the score counts it. No language model picks a coordinate, and no
   search over layouts is in this part.
8. **Labels as engineers use them.** Local labels for nets that stay on a sheet (Q97 a): the proof accepts KiCad's
   sheet-path name for that one net and no other. A net may have no name (Q99): no label while it is one piece;
   the proof still compares it pin for pin.
9. **The plain method of part 1 is replaced.** The journal says which drawing method made it; a journal of another
   method is refused with a clear code.

## Considered, and not taken
| What | Why not |
|---|---|
| The user's eye alone as the bar | It can't run after every change or tune a layout. It stays the second judge |
| Every check against the bar alone; or 10 of 12 | The engineers of these very sheets meet the bar on about half the numbers (Q100) |
| No fifth number | With "the engineer's own" a drawing with almost no wires could pass on two designs (Q101) |
| Total wire length as a number | The less wire, the more labels: the worst sheet had the least wire. A ratio (R3) rewards straight wires |
| Every net must have a name | Engineers leave short nets unnamed; a made-up name is a label their sheets do not have (Q99) |
| Only step-by-step drawing; or a whole new layout on every change | The first can't order a sheet by signal flow; the second moves old parts and breaks "what changed" |
| Keep both drawing methods | Two sets of pinned bytes and tests to carry; nobody outside holds a journal of the plain one |
| libavoid; the board's path search | libavoid's licence, grid fit and repeatability are not checked (B539). The board's search is bound to the board model; its pattern is reused |
| KiCad's own field placement | It avoids other items only in its manual mode, and its result is known only after the layout is fixed |
| A seeded search over block order | It may come if the rules miss the bar; it needs a layer rule change: a re-plan, not this ADR |

## Consequences
- **Cost:** about 20 to 21 working days and 14 to 22 cloud hours by the plan's guess (weak). New code with no KiCad
  in `schematic` (roles, the router, the layout) and its KiCad half in `kicad_sch`. Part 1's pinned bytes move.
- **Every op now also places and routes;** its time bar (150 ms at the 99th percentile) and the tidy op's (2 s) are
  to be measured. Undo reads each step's layout from the journal and does not place or route again.
- **Rooms cost room:** a chip takes more of the page than an engineer's. A sheet too full is refused (`SHEET_FULL`).
- **The step-by-step sheet may be untidy;** the tidy op is the cure, and it moves every part it is given (B505).
- **The op rules gain one meaning** (an empty net name), with no proto field. Old schematic journals can't be replayed.
- **Seven of the 15 limits are an engineer's own sheet,** so the score is soft where he was. No KiCad patch is needed.

## What would make us look at this again
- The rules miss the bar after their tuning step, or the user says no twice at G2: a search, or libavoid, by a new plan.
- A KiCad move changes how wires, junctions or labels join (the facts are in the plan's T2.4, with file and line).
- People edit the engine's sheets by hand and want their placement kept (B505).
- The score and the user's eye disagree often at G2: the numbers, or R4's meaning, go back to the user.

## What changed since (2026-11-29, M8b2-T10: a note, the text above is not rewritten)
- **Point 7 and the step-by-step drawing.** The step-by-step drawing grew rules 5 to 5e (a label may stand further
  out along its pin's line or a few rows aside; the room rules move items by a counted amount; see the plan's
  "M8b2-T8b to T8f notes"). They cut the `SHEET_FULL` refusals, but a valid change can still be refused for a
  reason other than space: `DRAWING_OVERLAP` (B924: one reference design's part cannot be drawn). This is our own
  drawing limit, listed in BACKLOG. (`DRAWING_WOULD_JOIN` is a guard no measured valid change has met; B907.)
- **Consequences, "the tidy op is the cure".** It is not the cure for a `SHEET_FULL`: a re-layout makes room for
  the names a sheet has now, not for the longer label the change brings (measured: 2 of 92 refusals cured; 6 of
  the 92 re-layouts were themselves refused). The op is for looks, once the design is in; the
  notes to the API's callers say so.
- **Timing.** The time bars were measured at the exit and two missed (see Status); the user accepted that.
- **Score.** Exit check 1 was met on 12 of 15, not all 15 (see Status). Point 2's rule "all must pass" was
  waived by the user for these three numbers only; the limits stand.
