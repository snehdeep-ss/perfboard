# The beacon-like reference design

A small Bluetooth beacon's schematic, for the schematic engine's tests (the M8b plan's exit check 4; BACKLOG
B520): about 30 parts on 2 sheets, drawn from nothing by schematic transactions alone. It is a cut of a real board,
so the wiring the engine must reproduce is engineers' wiring, not ours.

## Source

- **KiCad's demo `royalblue54L_feather`** (the RoyalBlue54L Feather by Lords Boards, an nRF54L15 Bluetooth board:
  <https://www.crowdsupply.com/lords-boards/royalblue54l-feather>), as it is in KiCad's source at commit
  `137344c0` (`third_party/kicad/demos/royalblue54L_feather/` in this repo, a git submodule).
- **Licence: CERN Open Hardware Licence Version 2 - Permissive (CERN-OHL-P v2).** The demo's own words: "Hardware
  files are released under CERN-OHL-V2-P." Its full text is in `LICENSE` here, copied unchanged from the demo.
- **Two licence lines, and the one we follow.** KiCad's `LICENSE.README` puts all of KiCad's demo files
  (`demos/*`) under CC BY-SA 4.0, while this demo's own README and `LICENSE` say CERN-OHL-P v2. We follow the
  demo's own licence: it is the design owners' statement for this one design, and the KiCad project kept it when it
  changed the demo (its note below). A legal reader is asked to confirm this (BACKLOG B706).
- **The KiCad project's note of its changes**, from the demo's README, kept as it is:

  > Modified by KiCad Project Feb 17, 2025
  >  - Removed Manufacturing files
  >  - Update README.md

## Our notice of changes (CERN-OHL-P v2, section 3.3 (b))

**Modified by the perfboard project on 2026-11-19, and again on 2026-11-22 (nets with no name, below).** What we
changed, in brief:

- **Cut** to 29 of the demo's parts on 2 sheets, from the demo's own netlist (`kicad-cli sch export netlist`, by
  `scripts/beacon-like.py`): our sheet `radio` holds parts of the demo's sheet `nRF54L15` (the BM15x radio module
  with its decoupling, the 32.768 kHz crystal, the NFC antenna's tuning capacitors, the reset and user buttons, the
  I2C pull-ups, the user LED and its resistor, the external flash); our sheet `power` holds parts of the demo's
  sheet `nPM1300` (the nPM1300 PMIC with its capacitors, inductor, voltage-set resistor and jumper, the RGB LED) and
  the battery connector J1 (the demo's J4) from the demo's sheet `Connectors`. `parts.tsv` lists every part kept, the demo's
  reference beside ours.
- **Left out:** the whole `Debugger` sheet (the nRF52833 CMSIS-DAP debugger, the USB-C connector, its ESD
  protection, the level shifter, their crystal and passives), the Feather headers and the Qwiic connector (the demo's J1, J2,
  J5), the NFC antenna connector (the demo's J6), every test point (TP1 to TP12), the mounting holes, the logos, the root sheet's own
  items and the separate NFC antenna project (`nfc_antenna/`). A pin whose net reached only parts we left out stays
  on that net, alone.
- **Redrawn:** nothing of the demo's drawing is kept (no positions, wires or labels); the engine draws every part
  by its own plain method. Every net is drawn by global labels or power symbols, so its name holds across sheets.
- **References renumbered** by the engine (each prefix counted from 1 in the order the transactions add the
  parts); `parts.tsv` gives the mapping.
- **Net names:** the demo's names with their sheet path taken off (`/nPM1300/NPM1300.SDA` is `NPM1300.SDA`); a net
  KiCad named itself (`Net-(D3-RK)`) is named as KiCad would name it in our design, by its first kept pin with
  our reference and the pin's name as KiCad's netlist gives it (`D2-RK_2`: the demo's D3 is our D2); a `/` (KiCad's netlist writes it `{slash}`) as `_`; KiCad's overbar `~{RESET}`
  is written `RESET_N`, `{slash}` as `_`, and any other bracket as `_` (our planner refuses braces and brackets in
  net names: bus forms, B503). `nets.tsv` lists every net kept, the demo's name beside ours.
- **Nets with no name (2026-11-22, the M8b2 plan's Q99 and T2.7b rule 10):** a net the demo left unnamed (KiCad
  named it itself, `Net-(...)`) is connected with an empty name when the engine's rule takes it: 2 or more kept
  pins, all on one of our sheets, none `power_in` or `power_out`. That is 11 nets; the engine names them `N$1` to
  `N$11` in the order the transactions make them (`nets.tsv` and `expected-netlist.txt` give those names). Such a
  net's first `Connect` waits for the transaction that brings its second pin. The twelfth `Net-(` net,
  `Net-(JP1-A)` (`C12.1 JP1.1 L1.1 U3.32`), holds a `power_out` pin and keeps its made-up name `C12-1`. A `Net-(`
  net cut to one pin would be left out, as an open pin (there is none here).
- **Symbols unchanged:** every symbol is the demo's own `lib_symbols` text. The radio module's stacked GND and
  VDD pins are drawn on one stub each (the engine's drawing learned this in M8b-T6, B525).
- **Fields:** each part keeps the demo's Value, Footprint, Datasheet, Description and its own user fields.

## Files

| File | What |
|---|---|
| `transactions.jsonl` | The design as schematic transactions, one a line, grouped by function, for `perfboard-schematic run` (the form: `src/perfboard/schematic/TransactionJson.hpp`). The first adds the two sheets, the radio module and its decoupling. |
| `expected-netlist.txt` | The intended design's netlist in the engine's canonical text (`ToCanonicalText`), with the engine's references: the test checks the design after the last transaction against it. |
| `parts.tsv`, `nets.tsv` | What was kept: the demo's reference and net names beside ours. |
| `LICENSE` | CERN-OHL-P v2, the demo's licence text, unchanged. |

All but this README are written by `scripts/beacon-like.py` (Python 3, standard library; run it on the cloud
machine, where `kicad-cli` is built): `scripts/beacon-like.py --kicad-cli build/Release/kicad/kicad-cli`.

## What it holds

29 parts (radio: 15, power: 14), 2 sheets, 51 nets (11 of them with no name), 4 no-connect marks (unused pins of
the nPM1300), in 11 transactions. The first adds both sheets, the radio module U1 and its decoupling (C1 4.7 uF, C2 100 nF).

## Results (M8b-T6)

On the build machine (KiCad `137344c0`, check commit `58c75f9`), `BeaconLikeTest`: every transaction accepted, the
proof equal after **11 of 11** (100 %), the design at the end equal to `expected-netlist.txt`, the saved copy a
fixed point. Two PWR_FLAGs, on `+BATT` and `GND` (fed through the battery connector J1, the demo's J4).

**ERC, shown, not judged** (exit check 4's ERC part, 0 errors, is judged at M8b-T10), by the engine's `RunErc`:
**7 errors** and 110 warnings (`lib_symbol_issues` 90: the demo's symbols are in no library table here;
`isolated_pin_label` 20: a net whose other pins were cut away, one pin and its label). The errors:
`pin_not_driven` U3.15 (SHPHLD) and U1.K3 (SWD_TRG.SWDCLK), inputs whose drivers were cut away; `pin_to_pin`
U3.1 with U3.20 (VSYS) and U3.29 with U3.31 (GND), the nPM1300's own pin types, and U3.31 with the GND
PWR_FLAG; `power_pin_not_driven` twice, on power symbols of rails nothing in the cut feeds (`#PWR01`, `#PWR29`).
