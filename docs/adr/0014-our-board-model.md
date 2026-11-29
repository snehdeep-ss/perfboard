# ADR-0014: Our board model: flat arrays next to KiCad, KiCad's exact pad math, lib-frame courtyards
- Status: accepted (2026-10-14, when M4a closed: every exit check of M4a passes, M4-T13); proposed by the
  M4-T3 spike
- Date: 2026-10-14

## Context
M6's placement search must score hundreds of thousands to millions of candidate placements per second
(North Star feat 2). KiCad's objects can't do that: every pad position goes through a `FOOTPRINT`
transform, and a commit costs milliseconds. M4 builds our own model, `perfboard::model`, with no KiCad
inside, kept equal to the KiCad board after every edit. The M4-T3 spike (`perfboard-model-spike`, deleted
in M4-T9; still in git history) measured all 11 corpus boards (core, extended, stress) to decide its shape.
Numbers: the M4 plan, "Spike results".

## Decision
1. **Layout: structure of arrays.** Parts as columns: anchor `x`, `y` (int32 nm), angle (int16 tenths of a
   degree), flags (bottom, locked, estimated courtyard). Pads grouped by part (each part's pads are one
   contiguous range): lib-frame offsets `dx`, `dy` (int32 nm) and a net index (−1: no net). Nets as a
   compressed list of pad indices per net; each part's nets as a compressed list too (for the one-part
   change). Names, IDs and everything the hot loops never read live in a separate "design" part of the
   model. The spike measured cm5's search arrays at 16.7 KiB and Jetson's (1,125 parts, 4,862 pads) at 138.6
   KiB; the final model, with courtyard boxes and net lists, holds 28.1 KiB and 278 KiB (M4a close, T13).
2. **Pad positions are KiCad's exact math.** A pad's board position is `TRANSFORM_TRS::Apply` of its lib
   position (`PAD::GetLibraryPosition`): scale, then KiCad's `RotatePoint` (its exact shortcuts at 0/90/180/270°
   and its exact sine/cosine at multiples of 45°), then the anchor, then `KiROUND`. Our copy matched
   `PAD::GetPosition()` on **every pad of all 11 boards (0 mismatches)**. The search form keeps the angle in
   tenths of a degree and uses integer steps at multiples of 90° (also 0 mismatches: every corpus angle is a
   multiple of 0.1°). Never `GetFPRelativePosition()`: it rounds twice.
3. **Flip rule:** flipping a part about its anchor negates its pads' lib-frame `y` exactly
   (`PAD::Flip` mirrors `m_libPos` about the lib-frame anchor, which is (0, 0)), negates the rotation and
   folds it into (−180°, 180°] (`FOOTPRINT::Flip`, `Normalize180`). Read from KiCad's code; tested through
   real commits in M4-T6/T7. So the model keeps one set of offsets and mirrors them for the other side, with no rounding.
4. **Courtyards in the part's own frame:** each courtyard's box is taken back through the transform once,
   at build time; the board-axes box for any pose is the box of its four turned corners. At multiples of
   90° this equals KiCad's own courtyard box exactly, and at odd angles it is larger (by construction, the box
   of a turned box: never misses an overlap). The model builder checks
   this on every load (`courtyard_mismatches`, 0 on all 15 corpus boards). KiCad's courtyard polygon itself
   sits 5 µm inside the drawn lines' centres (`FOOTPRINT::BuildCourtyardCaches`: `Inflate(-maxError)`, so
   touching courtyards are legal); the model uses KiCad's polygon, as KiCad's own courtyard DRC does.
   Parts with no courtyard on their side get the box around their pads' copper + 0.25 mm, marked
   "estimated" (M4-Q7 a; IPC-7351 measures the courtyard margin from the land pattern, so from the copper,
   not the pad centres; the copper box comes from KiCad's own exact pad shapes, as its DRC sees them, not
   its pad polygons, which KiCad rebuilds after every move: too slow for the sync after a commit, M4-T6); so do parts whose courtyard lines KiCad can't close into an outline (vme-wren: 7).
   **D1-T5 (D1-Q2 a):** the estimate also holds the part's body lines on its fab layer (F.Fab, or B.Fab when
   flipped), so it is the body + 0.25 mm and never less than the copper + 0.25 mm; `Board::GetCourtyardSource`
   says which. On One-Air-Max 197 of 203 estimates now come from fab lines. Tried on parts that have a real
   courtyard too, it lands a median 5 µm (ecc83), 20 µm (multichannel) and 105 µm (cm5) from KiCad's. The
   bigger, truer boxes make the engineer's own One-Air-Max show 14 overlapping pairs and 3 parts past the edge
   (BACKLOG B124, B121).
   **This is common, not rare:** One-Air-Max 203 of 210 parts, tinytapeout 162 of 309, cm5 39 of 112 (their
   footprints have no courtyard at all), so the overlap score on such boards is mostly estimated (BACKLOG B53).
5. **Scaled footprints:** supported (one multiply before the turn, as KiCad does): edge board
   `tests/boards/scaled-footprint` (R1 at 1.5×). **Angles off the 0.1° grid** (KiCad keeps 10 digits, e.g.
   12.345°; the same board's R2) are kept exactly and flagged (`Board::IsAngleOffGrid`); for such a part only
   the exact form gives KiCad's pad positions. Its search angle is rounded by up to 0.05°, so its search-form
   pads and courtyard box can be off by a few µm (about 9 µm at 10 mm from the anchor) and "never misses an
   overlap" doesn't hold for it; BACKLOG B66.
6. **Overlap on a uniform grid:** each part is listed in every cell its box covers (cell = the board's
   median part size; the space for the entries is set aside from the part sizes, so rebuilding never
   allocates); a query looks at the cells its own box covers. Top and bottom never overlap; touching is not
   overlapping. Checked: the grid's total equals checking every pair on all 11 boards.
7. **Added in D1-T4 (2026-10-22), for a real search:** the board outline is KiCad's own polygons (outer rings
   and holes; arcs as KiCad's short lines) instead of its box (BACKLOG B55); a part counts as outside unless its
   courtyard box lies wholly on the board, by an exact integer test made fast by grid cells sorted once into
   on, off and edge. Two more counted terms: a part of a placement area not wholly inside it, and a part
   touching a rule area that forbids footprints on its side (as KiCad's DRC). `Scorer::ApplyMove` keeps an
   accepted move by updating only that part (pads, box, grid entry, rule counts; the grid puts a moved part on
   a short list and is built again when it is full); a test checks 10,000 accepted moves against a full
   rescore. A part with Edge.Cuts lines reshapes KiCad's outline when it moves, so the refresh after a commit
   rebuilds the model's outline too (B100). Cost, in an interleaved A/B on the same machine: the one-part
   score is 8–12 % slower on cm5 and One-Air-Max, about 20 % on ecc83 and 29 % on multichannel (where 104 of 114
   parts sit in placement areas).

## Consequences
+ One-part score changes run fast enough for M6, on one thread, with no allocation. The spike measured
  1.7–6.9 million per second (cm5 2.65 million) for its simpler change; the final `Scorer` (old and new place,
  side changes) gives cm5 **1.28 million** per second (target 0.9 million). Building the model from a loaded
  KiCad board takes 1.4–5.1 ms on the core boards (cm5 5.0 ms; target 15 ms). Numbers at M4a close (T13).
  With the real outline and the rule terms (D1-T4): cm5 1.20 million, One-Air-Max 1.36 million; a kept try
  (`MoveChange`, then `ApplyMove` reusing its work) 0.70 and 0.67 million per second.
+ The model can be checked against KiCad pad by pad, to the nanometre (M4 exit check 2).
− Two copies of placement (KiCad and the model) that must stay equal: the Session re-reads every part a
  commit touched (M4-T6), and tests compare digests.
− Scoring a whole new candidate (every part placed anew) is slower than first guessed: cm5 28,500 per second in
  the spike, 25,200 with the final `Scorer` (first guess 100,000): about 0.3 µs of plain work per part (its pads, its box, its grid entries, its query).
  Fine for M6, which mostly makes one-part moves; the user set the target to 10,000 (2026-10-14). A faster
  whole-board pass is BACKLOG B64.
− Overlap uses boxes, not courtyard shapes (BACKLOG B54), and estimated boxes for parts with no courtyard (B53).
