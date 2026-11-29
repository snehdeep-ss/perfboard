# zone-twins (B601)

The smallest board that made KiCad's zone fill wait forever (BACKLOG B601), made by hand in KiCad 5.1's file format
(`version 20171130`), for `tests/integration/kicad/ZoneTwinsTest.cpp`.

- A 40 x 30 mm outline, no parts, no tracks.
- Two copper zones on F.Cu that overlap: `+5V` and `+12V` (different nets), both `(priority 2)`, both saved with
  `(tstamp 0)`, as KiCad 5 saved zones. So both load with the same ID (all zeros).

Why it hung: KiCad's zone fill decides which of two zones of the same priority goes first by their IDs
(`ZONE::HigherPriority`). With equal IDs neither goes first, so each zone waits for the other's fill, and the fill's
wait loop (`run_fill_waves` in `pcbnew/zone_filler.cpp`) never ends. `BoardLoader` now gives each zone its own new
ID at load (the all-zero ID is KiCad's "no item"), so the fill ends. Found on the open launch board `sol-mainboard`
(its `+5V` and `+12V` pours on F.Cu).

Made for perfboard; under the repository's licence.

Two copies for L1-T4's pour warning (B613; `tests/integration/kicad/OpenFactsTest.cpp`), made by hand from this file:
- `zone-twins-apart.kicad_pcb`: the `+12V` zone starts at x 125.708 mm instead of 115, so the two zones are 0.708 mm
  apart: 0.2 mm more than their clearance (each zone's own 0.508 mm, which KiCad's DRC takes over the net class's
  0.2 mm). The fill order then changes no copper: no warning.
- `zone-twins-own-ids.kicad_pcb`: the two zones overlap as here, but carry their own different IDs (`(tstamp
  5E166C80)` and `(tstamp 5E166C81)`), so the load gives them none: the designer's file decides the order, not
  perfboard: no warning.
