# unused-layers (M5-T10)

A small 4-layer board, written by hand (`unused-layers.kicad_pcb`, 40 × 30 mm, KiCad 9's format), for the refill on
request (BACKLOG B7, B8, B477). No corpus board as shipped had a via or a through-hole pad with "remove unused
layers", nor a part whose own copper zone is saved filled. The laptop runs no KiCad, so the file was written by a
small script, not by `kicad-cli`; KiCad reads it as it is.

- Layers: F.Cu, In1.Cu (`GNDPLANE`, a GND pour over the whole board), In2.Cu (`PWRPLANE`, a +3V3 pour over the whole
  board), B.Cu. Both pours are **unfilled in the file** (no `filled_polygon`), so the first refill fills them and sets
  the zone-layer overrides below; an undo of that refill must clear every override and empty the pours again.
- "Remove unused layers" (`remove_unused_layers yes`, `keep_end_layers no`) on:
  - the three vias at (14, 14) GND, (24, 14) SIG and (34, 14) +3V3: after a refill the GND via keeps its copper on
    In1.Cu only, the +3V3 via on In2.Cu only, the SIG via on neither;
  - both pads of J1 (a 2-pin through-hole part at (8, 22): pad 1 GND, pad 2 +3V3).
  KiCad's zone filler sets these overrides outside any commit (`zone_filler.cpp`) and its writer keeps them in the
  board text (`zone_layer_connections`), so an undo that gets one wrong changes the fingerprint.
- Z1 (at (32, 8)) carries its own copper zone (GND, F.Cu, 3 × 3 mm), **saved filled**: its `filled_polygon`, written by
  hand, equals its outline. KiCad empties a part's own zones whenever the part moves, turns or flips, and its zone
  fill never fills them again (it fills the board's zones only), so only the placement undo's saved part fills give
  this one back (B477). The corpus's generic undo tests (`BoardEditorTest`'s, every footprint changed and put back)
  cover it.
- R1, R2, C1, C2: plain parts (0603) for the seeded edits; two short tracks on F.Cu (SIG, +3V3) from R1 and R2 to
  their vias. C1's and C2's pad 1 share the net N1, which has pads alone (no track, via or pour), as the model's
  wire-length check needs on every edge board.

KiCad's library names (`perfboard_test:...`) are in no library table, so the library checks say "not checked".

Made for perfboard; under the repository's licence.
