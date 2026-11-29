# layer-rules (M7-T8)

A copy of KiCad's `demos/ecc83/ecc83-pp` (2 copper layers, through-hole parts) with its own rules file, for Loom's
layer limits (`kicad::ReadRouting`, `tests/integration/kicad/LayerLimitsTest.cpp`). No board in our corpus had a
"disallow" rule.

- `layer-rules.kicad_dru`: `Net-(U1A-G)` kept off B.Cu; no vias on GND; the net class `Output` kept off B.Cu; no holes
  on `Net-(U1B-K)` (so no vias either); no vias inside U1's courtyard (a rule that names a place: named and left to
  the DRC, not read).
- `layer-rules.kicad_pro`: ecc83's project with one more net class, `Output`, for the nets `Net-(P4-*`.
- `layer-rules.kicad_pcb`: ecc83-pp's board, unchanged.

KiCad's demos are under CC BY-SA 4.0 (`third_party/kicad/LICENSE.README`: "All the demo files provided in
demos/*"), by the KiCad project. These are changed copies (a rules file and one net class added), so they stay under
CC BY-SA 4.0.
