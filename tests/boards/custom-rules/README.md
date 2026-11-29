# custom-rules (M5-T8a)

A small 2-layer board, written by hand (`custom-rules.kicad_pcb`, 60 × 40 mm), for the scoped DRC's cases that need
rules or special parts. No board in the corpus had a physical clearance rule, a part with a keepout on a fast board,
or silk across a narrow slot. `ScopedDrcRulesTest` (tests/integration/kernel) moves each part below to its planted
place and checks that the scoped DRC finds what the full DRC finds; `scripts/scoped-drc-check.sh judged rules` judges
110 seeded edits on it.

- `custom-rules.kicad_dru`, one rule of each kind:
  - `hv_clearance`: the net class `HV` (the net `HV1`, by the pattern `HV*` in `custom-rules.kicad_pro`) keeps
    1.5 mm. H1's pad 1 is on `HV1`; planted next to R1.
  - `pour_holes`: a hole in the area `GNDPOUR` must be 1.2 mm or more. `GNDPOUR` is a copper pour (GND, B.Cu), not a
    rule area, so the rule finds a pour by name. T1 (two 0.8 mm holes) is planted on it.
  - `no_vias_under_r2`: no via under R2's courtyard, a courtyard found by name. The via at (20, 16) is where R2's
    courtyard lands when R2 is planted: the via never moves, its finding comes and goes with R2.
  - `physical_gap` (B458): what is on the net `PHYS` keeps 1 mm from any item on its layer. P1's pads are on `PHYS`;
    planted 0.85 mm from the copper line at y = 34 (more than the 0.2 mm copper clearance, less than 1 mm), so only
    KiCad's `physical_clearance` check reports it, as a `clearance` finding.
  - `fromto_length`: `fromTo()` with a length, which only a full DRC checks: the scoped answer must not change.
- `custom-rules.kicad_pro`: only the net classes (`Default`, and `HV` for `HV*`); KiCad's defaults for the rest.
- Parts:
  - K1 carries a keepout (no tracks, no vias, on both copper layers). At load it covers the via at (47, 31); planted,
    it covers the track at y = 22. Neither item moves.
  - Z1 carries a copper zone (GND), unfilled in the file: KiCad unfills a part's zones whenever the part moves, and an
    undo can't give the fill back (BACKLOG B477), so a filled one would break the corpus's exact-undo tests. Its zone
    is a pour: what names it is "pending refill".
  - E1 carries a round cutout on Edge.Cuts (a board edge).
  - S1 carries only a silk text, `I    I`, swept across the slot at x 40 to 41, y 8 to 14 (B457): where one stroke
    sits inside the slot and the other on the board, none touching the edge, only the board outline shows the text
    crosses the edge.
  - X1's pad (no net) sits on the via at (8, 36) (net `FLOAT`), which also touches `GNDPOUR` (B248). Moving X1 away
    leaves the via touching only the pour, so KiCad gives it the pour's net in the edit (patch 0006); the ratsnest of
    `FLOAT` (the via and Y1's pad) must lose its line at once.
  - R1, R2, R3, H1, P1, T1, Y1: plain parts for the planted moves and the seeded edits.
- Other items: `GNDPOUR`'s fill (B.Cu, 2 to 18 by 30 to 39) is written by hand and equals the zone's outline. A real
  KiCad fill would cut a gap round the via of another net at (8, 36), and B248's case needs the via to touch the pour.
  The via at (53.9, 10) (SIG) sits 0.1 mm from Z1's zone at load (unfilled, so no finding names the zone). The via at
  (47, 31) is under K1 at load, the one at (20, 16) where R2's courtyard lands, the track at y = 22 where K1 lands.
  A QR barcode (3 × 3 mm, F.Silkscreen, at (18, 21)): KiCad's own rule "barcode visual separation default" keeps
  1 mm round it, a physical clearance that applies with no rule of the user's (M5-T8a's review). R3 planted at
  (18, 25.2) puts its silk reference 0.2 mm from it.

KiCad's library names (`perfboard_test:...`) are in no library table, so the library checks say "not checked".
