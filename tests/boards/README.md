# The test boards: where each comes from, and its licence

Why each board is here, and which tests use it: `corpus.txt` and each folder's own `README.md`.

| Folder | Where it comes from | Licence |
|---|---|---|
| `courtyard-on-purpose/`, `custom-rules/`, `embedded-fonts/`, `locked-group/`, `placement-blind-copper/`, `pour-joins/`, `power-loops/`, `return-path/`, `shared-ids/`, `too-thin/`, `unused-layers/`, `zone-twins/` | made for perfboard, by hand or by the folder's `make-board.py` | the repository's licence (GPL-3.0-or-later, the root `LICENSE`) |
| `scaled-footprint/` | made for perfboard from a copy of `embedded-fonts/` | the repository's licence; but the board file also holds a font, see below |
| `layer-rules/` | a changed copy of KiCad's demo `ecc83` (`demos/ecc83/ecc83-pp`), by the KiCad project: a rules file and one net class added, the board itself unchanged | CC BY-SA 4.0, as KiCad's demos (`third_party/kicad/LICENSE.README`: "All the demo files provided in demos/*"); a changed copy stays CC BY-SA 4.0 |
| `routing/` | two Specctra session files (`.ses`: routes that Freerouting made for perfboard's tests) of KiCad's demos `multichannel` (by the KiCad project) and `openair-max` (One-Air-Max, by AirGradient) | CC BY-SA 4.0, as the boards they route: changed copies of parts of those demos |

**The font in `scaled-footprint/`:** the board file embeds the font `DejaVuSans.ttf` (KiCad's "embed fonts" option).
DejaVu fonts are under the Bitstream Vera fonts licence, with DejaVu's own changes in the public domain: free to use
and to pass on, but the font may not be sold by itself. Its full terms come with the
font (on Ubuntu: `/usr/share/doc/fonts-dejavu-core/copyright`).

KiCad's demo boards that the tests open in place (`third_party/kicad/demos/...`, listed in `corpus.txt`) come with
KiCad's source and keep their own licences; the open boards of `open-boards.txt` are fetched with each one's licence
named there.
