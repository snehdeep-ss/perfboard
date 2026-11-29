# shared-ids (L1-F3, B612)

Two small boards made by hand in KiCad 5.1's file format (`version 20171130`), for
`tests/integration/kicad/OpenFactsTest.cpp`, `tests/integration/kernel/SessionSharedIdsTest.cpp` and the MCP
adapter's `tests/test_open_warnings_engine.py`. Both have a 30 x 20 mm outline, two copper layers, nets `+5V`, `N1`
and `GND`, two 0805 resistors R1 and R2, a track on `N1` from R1 to R2, a track on `+5V` from R1 to a via, and two
vias, one on `+5V` and one on `GND` (the `GND` via is not joined to R2: one connection is left for a route).

**`shared-ids.kicad_pcb`: opens, warns, and every change is refused.**
- R1 and the `N1` track are saved with `(tstamp 0)`: the all-zero ID, which KiCad reads as "no item".
- The two vias are both saved with `(tstamp 5F000010)`: two vias that share one ID.
- R2 (`5F000002`) and the `+5V` track (`5F000020`) have IDs of their own: they must not be named.

What must happen: the facts at open name R1 (all-zero ID), the `N1` track (all-zero ID) and both vias (shared ID),
in that order; the MCP adapter's `open_board` warns; `move_parts`, `refill_zones`, `place_parts` and `route_board`
refuse with `SHARED_ITEM_IDS` before the engine is asked; and the engine refuses every change by itself too, the
board unchanged.

**`shared-parts.kicad_pcb`: does not open.** The same board with R1 and R2 both saved with `(tstamp 5F000001)`
(two parts that share one ID); every track and via has its own. Our model keeps parts by their ID, so the engine
refuses the load (`SHARED_ITEM_IDS` at `OpenSession`: "not opened: two or more parts share one ID (part R1 (shared
ID), part R2 (shared ID)) ..."), and `serve` goes on. Before L1-F3 the engine stopped on a failed check inside the model (`BoardBuilder: a part ID repeats`).

In both, reading the facts changes no ID (nothing is repaired) and draws no KiCad ID.

Why such a board is dangerous for perfboard: the engine finds parts, tracks and vias by their ID to change, undo,
check and record an edit (its part list, the model, the undo snapshots, the routing record, the saved pour states,
the findings), so an edit could land on, or be undone onto, another item than the one meant.

Not in `tests/boards/corpus.txt`, on purpose: every corpus test that changes a board (or, for `shared-parts`, opens
one) would be refused on them.

Made for perfboard; under the repository's licence.
