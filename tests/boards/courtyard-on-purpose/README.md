# courtyard-on-purpose (B602)

A small board made by hand in KiCad 5.1's file format, for `tests/integration/kernel/CourtyardOnPurposeTest.cpp`.

- An 8 x 2.6 mm outline. J1, a two-pin header (pins 5.08 mm apart, its courtyard 6.6 x 2.0 mm), in the middle.
- C1, an 0402 capacitor, between J1's pins, inside J1's courtyard: a part put under another on purpose, as
  moteus-r5's parts sit under its AUX2H1 header.
- No room anywhere else: outside J1's courtyard the board has strips 0.7 mm wide at the ends and 0.3 mm above
  and below, smaller than C1's courtyard (1.9 x 1.0 mm) either way round.

Our placement keeps J1 where it is (a connector) and must move C1 out of J1's courtyard, which no place on the
board allows: `place_parts`' default job answers PLACEMENT_NOT_LEGAL with C1 named, as on moteus-r5
(BACKLOG B602, `docs/research/no-legal-placement.md`). KiCad's own courtyard check finds the same overlap. Since
L1-P2 (B618) the answer names C1's rule (overlap), the part it overlaps (J1), and that the board as given breaks
the same rule.

Made for perfboard; under the repository's licence.
