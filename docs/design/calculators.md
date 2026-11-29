# The calculators (SK, ADR-0018)

The engine's `Calculate` RPC works out the numbers an electronics design keeps asking for: a crystal's load
capacitors, a regulator's heat, an average current, a power budget, a battery's life, a track's width. **Every number
in and out has a source.** An input is a `CitedNumber` (a value and the document, page and line it came from); a
result cites the run that made it. The harness's critic can then reject any number without a source (the user's rule,
BACKLOG B175), and a reader can check each one.

The messages are in `proto/perfboard/engine/v2/perfboard_engine.proto` (`CalculateRequest`, `CalculateResponse` and
the messages after them). The documents behind each method, with their pages and short quotes:
`docs/research/calc-sources/README.md` (`scripts/get-calc-sources.sh` fetches them). This file is the contract the
harness plans against (announced to it 2026-11-03); after SK-T3 it only grows, and `Calculate`
answers since SK-T7.

A few words used below: **θJA** (theta-JA) is how many °C a chip rises above the air per watt it turns into heat;
**η** (eta) is a regulator's efficiency; **I_GND** is a linear regulator's own (ground-pin) current; a **oneof** is a
group of proto fields of which at most one is set.

## How a calculation works
- **A request sets exactly one `calculation`** (`crystal_load`, `regulator_heat`, `average_current`, `power_budget`,
  `battery_life`, `track_width`), the typed form. The old form (`kind` and a map of `inputs`) carries no sources: a
  kind that has a typed message is refused with `SOURCE_MISSING` and a hint to use it; one that has none
  (impedance, voltage divider, RC filter, clearance by voltage) with `NOT_IMPLEMENTED`; via current with
  `UNSUPPORTED_CASE`.
- **Every input is cited:** a `CitedNumber`, or a `CitedLength` for a length (integer nm, the unit in `value_nm`),
  is refused unless its `source` has a `kind`, a `title` and a `locator`. The kind is one of `datasheet`, `app_note`,
  `standard`, `paper`, `measurement`, `fab_rule`, `calc` (a calculator run), `user` (a what-if or a choice of ours),
  `block_library`; any other kind is refused. A what-if: `{"kind": "user", "title": "what-if", "locator": "design
  review 2026-11-03", "quote": "trying 4.1 V in"}`. The engine checks that a source is named, not that it says what
  is claimed: that is the critic's job, with the document.
- **Units are in the field names:** `_pf`, `_v`, `_ma`, `_mw`, `_c` (°C), `_c_per_w`, `_percent` (0–100), `_ms`,
  `_mah`, `_nm`. No fractions: efficiency is a percent, and a mode's part of the time is a duration.
- **Names of inputs:** a reply's `inputs` and every refusal name an input by its path in the request: field names, a
  list item by its own name in brackets, e.g. `power_budget.rails[1V2].efficiency_percent[sleep]` or
  `average_current.states[standby].current_ma`.
- **The reply** gives the result message, the working step by step (`steps`: name, formula as text, value, unit and
  the equation's source), every input as read with its unit and source (`inputs`), the documents behind the method
  (`method_sources`; `method` is the first), the warnings the sources give and what the answer leaves out
  (`warnings`), a `method_version` (e.g. `crystal_load/1`: a changed method gets a new number) and a `calc_id`.
  `outputs` (the old form's map) stays empty: the result message holds the numbers, as full doubles (the examples
  below show them rounded).
- **`calc_id`** is `"sha256:"` and a digest of the method version and the typed calculation (`kind` left out, so
  setting it or not gives the same id). It is opaque: the same calculation gives the same id in one build, but its
  bytes may change between builds. The engine keeps no runs, so it checks a `calc` source like any other (kind,
  title, locator) and cannot check its number: to check a result again, keep its request and run it again.
- **A step of plain arithmetic** (a sum, a product, the largest, hours to days) cites the calculation itself:
  `{"kind": "calc", "title": "power_budget/1", "locator": "arithmetic on the cited inputs"}`. A step that uses a
  method cites its document and equation.
- **Citing a result:** a template field (or another calculation's input) that holds a calculator's number is
  `{"value": 20, "source": {"kind": "calc", "title": "crystal_load/1", "locator": "sha256:…"}}`: the same shape as a
  number from a datasheet.
- **No session, no board.** A calculation never opens or waits for a board: it answers while a placement or a route
  runs. The same request gives the same reply, byte for byte, in any engine of the same build. Calculations are not
  journaled (they change no board; the Evidence Pack, M9, will list them: B215).
- **JSON:** the examples use the proto's field names (`load_capacitance_pf`); protobuf's JSON printer writes them in
  lowerCamelCase unless told to keep them, and reads both. An `int64` (`value_nm`, `width_nm`) is a string in proto
  JSON. Sources shown as `{"…": "…"}` are cited the same way as the first one in each example.
- **Refusals:** the call fails with an `ErrorInfo` (in the trailing metadata `perfboard-error-bin`, as every
  call-level error): its `code`, `message`, `hint`, and `input`, the path of what is wrong, as `inputs` names it
  (`track_width.width`), or the calculation's name for a result too large (`crystal_load`), or a field of the request
  itself (`calculation`, `kind`, `inputs`, `stackup_preset`). The checks run in the table's order, and the first that
  fails answers, with two checks ahead of the table:
  - **the request's form** (`INVALID_INPUT`), before any calculator runs: a typed calculation whose `kind` is set and
    isn't its own, or that also sets the old form's `inputs` or `stackup_preset`;
  - **the request's size** (`INVALID_INPUT`), before even a calculator's `SOURCE_MISSING`, since every other check
    costs in proportion to it (SK-T7): a list over its cap, and a name or a reference to one over 100 bytes (a reply
    repeats names in its paths). `average_current` and `power_budget` have lists.

  | # | Code | gRPC status | When |
  |---|---|---|---|
  | 1 | `NOT_IMPLEMENTED` | `UNIMPLEMENTED` | the old form with a kind that has no typed message (impedance, voltage divider, RC filter, clearance by voltage: B217) |
  | 2 | `UNSUPPORTED_CASE` | `UNIMPLEMENTED` | a case with no sourced method yet: via current (B224); inner layers outside 2 oz (B225) |
  | 3 | `SOURCE_MISSING` | `INVALID_ARGUMENT` | the old form with a kind that has a typed message; an input whose source lacks a kind, a title or a locator, or has an unknown kind |
  | 4 | `INVALID_INPUT` | `INVALID_ARGUMENT` | no `calculation`, or a `kind` that isn't the calculation's; a missing input, or one the case doesn't use (an efficiency for a linear regulator); a number that is not a number or infinite, or out of its range (below 0; an efficiency of 0 or above 100 %; a duration of 0; a linear regulator's output above its input; ...); a name used twice; inputs whose result is too large for a number (named by the calculation, e.g. `crystal_load`) |
  | 5 | `UNKNOWN_NAME` | `INVALID_ARGUMENT` | a load's rail, a rail's feed or a mode that the request doesn't define |
  | 6 | `RAIL_LOOP` | `INVALID_ARGUMENT` | a rail fed, directly or not, by itself |

  An answer over the server's message limit (64 MB by default; only very long sources can reach it) fails with
  `RESOURCE_EXHAUSTED`, `ANSWER_TOO_BIG`.
- **The worked examples as requests:** `tests/integration/requests/calc/<calculator>.json` holds every worked example
  below as a `CalculateRequest`, with each number its source prints and how far off a reply may be (half the last
  printed digit, with one exception: LM26420's 42.8 °C/W allows 0.1, because the sheet divides by a rounded number and we
  give 42.73). SNVA951's "about 1.57 W" isn't checked, for the same kind of reason: we give 1,617 mW. The API's tests run
  them in process and over gRPC (SK-T7).

## Crystal load capacitors (`crystal_load/1`)
- **Method:** ST AN2867 Rev 25 §3.3, p. 12–13: CL = CL1·CL2/(CL1 + CL2) + Cs; with CL1 = CL2, each = 2 × (CL − Cs).
- **In:** `load_capacitance_pf` (CL, from the crystal's datasheet), `stray_capacitance_pf` (Cs: the microcontroller's
  pin capacitance plus the board's). **Out:** `each_capacitor_pf`. **Refused:** Cs ≥ CL.
- **Warnings:** Cs is the pins' plus the board's capacitance (p. 11) and moves with the board's manufacture (p. 28);
  the circuit must show the crystal the load it was trimmed for (p. 12); (practice) pick the nearest standard value
  and check the frequency on the board.
- **Worked example** (p. 13: CL 15 pF, Cs 5 pF):
  ```json
  {"crystal_load": {
    "load_capacitance_pf":  {"value": 15, "source": {"kind": "app_note", "title": "ST AN2867 Rev 25", "locator": "§3.3, p. 13"}},
    "stray_capacitance_pf": {"value": 5,  "source": {"…": "…"}}}}
  ```
  ```json
  {"calc_id": "sha256:…", "method_version": "crystal_load/1",
   "crystal_load": {"each_capacitor_pf": 20},
   "steps": [{"name": "each_capacitor_pf", "formula": "CL1 = CL2 = 2 × (CL − Cs), from CL = CL1·CL2/(CL1 + CL2) + Cs",
              "value": 20, "unit": "pF",
              "source": {"kind": "app_note", "title": "STMicroelectronics AN2867 Rev 25", "locator": "§3.3, p. 12–13"}}],
   "method_sources": [{"kind": "app_note", "title": "STMicroelectronics AN2867 Rev 25", "locator": "§3.3, p. 12–13"}],
   "inputs": [{"name": "crystal_load.load_capacitance_pf", "value": 15, "unit": "pF", "source": {"…": "…"}},
              {"name": "crystal_load.stray_capacitance_pf", "value": 5, "unit": "pF", "source": {"…": "…"}}],
   "warnings": ["Cs is the microcontroller's pin capacitance plus the board's (AN2867 p. 11) ...", "..."]}
  ```

## Regulator heat (`regulator_heat/1`)
- **Method:** linear, TI SBVA027 §2, p. 2: loss = (Vin − Vout) × Iout + I_GND × Vin; switching, LM26420 §8.2.1.2.5
  (Eq. 17–18) and SNVA951: loss = Pout × (1/η − 1), and the chip's part is the loss less the part outside it (the
  inductor's). Both: junction = ambient + chip loss × θJA (SBVA027 Eq. 2; LM26420 Eq. 36); the hottest ambient =
  max junction − chip loss × θJA (LM26420 Eq. 43–44); the largest θJA = (max junction − ambient) / chip loss
  (SNVA951 §9); linear only, the largest drop and the largest current at the given ones (SBVA027 Eq. 3).
- **In:** `kind` (`REGULATOR_KIND_LINEAR` or `REGULATOR_KIND_SWITCHING`), `input_voltage_v`, `output_voltage_v`,
  `output_current_ma`, linear `ground_current_ma` (optional), switching `efficiency_percent` and `outside_loss_mw`
  (optional), `theta_ja_c_per_w`, `ambient_c` (from discovery's temperature range), `max_junction_c` (from the
  regulator's datasheet). **Out:** `loss_mw`, `chip_loss_mw`, `junction_c`, `margin_c`, `max_ambient_c`,
  `max_theta_ja_c_per_w`, linear `max_drop_v` and `max_output_current_ma`. `max_theta_ja_c_per_w` is infinite when the
  chip loses nothing; `max_output_current_ma` is not set when Vin = Vout (the current adds no heat); a linear limit
  below 0 means even none is cool enough (the regulator's own current alone overheats it). **Refused:** a kind not
  linear or switching (`REGULATOR_KIND_NONE` too); Vin, Vout, Iout or θJA not above 0; `ground_current_ma` or
  `outside_loss_mw` below 0; an efficiency not above 0 or above 100; an ambient below −273.15 °C, or not below
  `max_junction_c`; linear Vout > Vin (Vin = Vout is allowed); an outside loss above the whole loss; an input the
  kind doesn't use (`efficiency_percent` or `outside_loss_mw` for a linear regulator, `ground_current_ma` for a
  switching one).
- **Warnings:** θJA is measured on a standard test board, "not thermally representative" of yours (SBVA027 p. 2), and
  the board's copper, layers and thermal vias "can greatly affect" it (LM26420 p. 34); datasheet efficiency is
  usually at 25 °C and lower when hot (SNVA951 p. 4), may include the inductor (p. 3), and the loss table assumes a
  25 °C junction (LM26420 p. 25); without `ground_current_ma` the linear loss leaves it out, and a non-zero one has no
  worked example yet (B228); (practice) a chip with several regulators (the LM26420 has two) heats by all of their
  losses together.
- **Worked example, linear** (SBVA027 p. 2–3, TPS73401: 200 °C/W, 250 mA, 85 °C ambient, 125 °C maximum; the note's
  answer, "less than 0.8 V", is `max_drop_v`; 4.1 V and 3.3 V are our choice, a drop of exactly that):
  ```json
  {"regulator_heat": {"kind": "REGULATOR_KIND_LINEAR",
    "input_voltage_v":   {"value": 4.1, "source": {"kind": "user", "title": "worked example", "locator": "calculators.md", "quote": "0.8 V above 3.3 V"}},
    "output_voltage_v":  {"value": 3.3, "source": {"…": "…"}},
    "output_current_ma": {"value": 250, "source": {"kind": "app_note", "title": "TI SBVA027", "locator": "§2, p. 2"}},
    "theta_ja_c_per_w":  {"value": 200, "source": {"…": "…"}},
    "ambient_c":         {"value": 85,  "source": {"…": "…"}},
    "max_junction_c":    {"value": 125, "source": {"…": "…"}}}}
  ```
  ```json
  {"method_version": "regulator_heat/1",
   "regulator_heat": {"loss_mw": 200, "chip_loss_mw": 200, "junction_c": 125, "margin_c": 0, "max_ambient_c": 85,
                      "max_theta_ja_c_per_w": 200, "max_drop_v": 0.8, "max_output_current_ma": 250},
   "warnings": ["no ground_current_ma: the regulator's own current is left out", "..."], "...": "..."}
  ```
  The note's other reading: at a 1.7 V drop, `max_output_current_ma` is 117.6 (its graph shows "above 115 mA").
- **Worked example, switching** (LM26420 Table 3, p. 25: 5 V to 1.2 V, 2 A, 86.2 %, 80 mW in the inductor; §10.3:
  42.8 °C/W, 125 °C maximum; 25 °C ambient is our choice):
  ```json
  {"regulator_heat": {"kind": "REGULATOR_KIND_SWITCHING",
    "input_voltage_v":    {"value": 5,    "source": {"kind": "datasheet", "title": "TI LM26420 (SNVS579L)", "locator": "Table 3, p. 25"}},
    "output_voltage_v":   {"value": 1.2,  "source": {"…": "…"}},
    "output_current_ma":  {"value": 2000, "source": {"…": "…"}},
    "efficiency_percent": {"value": 86.2, "source": {"…": "…"}},
    "outside_loss_mw":    {"value": 80,   "source": {"…": "…"}},
    "theta_ja_c_per_w":   {"value": 42.8, "source": {"kind": "datasheet", "title": "TI LM26420 (SNVS579L)", "locator": "§10.3.2, p. 35"}},
    "ambient_c":          {"value": 25,   "source": {"kind": "user", "title": "worked example", "locator": "calculators.md"}},
    "max_junction_c":     {"value": 125,  "source": {"…": "…"}}}}
  ```
  ```json
  {"method_version": "regulator_heat/1",
   "regulator_heat": {"loss_mw": 384.2, "chip_loss_mw": 304.2, "junction_c": 38.0, "margin_c": 87.0,
                      "max_ambient_c": 112.0, "max_theta_ja_c_per_w": 328.7}, "...": "..."}
  ```
  The datasheet: 384 mW, 304 mW, and 112.0 °C (Eq. 44). SNVA951 §9 (9.9 W out at 85 %): `loss_mw` 1747 ("about
  1.7 W").

## Average current (`average_current/1`)
- **Method:** TI SWRA478D §6.3.3, Eq. 1 and 3, p. 23: Σ current × time / Σ time over the cycle. A day of modes is a
  cycle too (each mode's hours as its duration in ms).
- **In:** `states`, each a `name`, `current_ma`, `duration_ms`. **Out:** `average_ma`, `peak_ma`, `cycle_ms`.
  **Refused:** first of all (the request's size), no states, more than 256, or a name over 100 bytes; then, after
  `SOURCE_MISSING`, a state with no name, or named twice; a current below 0; a duration not above 0 (leave out a state
  that never happens).
- **Steps:** `cycle_ms`, `average_ma` (Eq. 1 and 3), `peak_ma`.
- **Warnings:** a measured average can differ (SWRA478D p. 21: about 10.2 µA measured, 9.74 µA calculated); measure
  on the hardware (p. 3).
- **Worked example** (SWRA478D Eq. 4, p. 24):
  ```json
  {"average_current": {"states": [
    {"name": "connection event", "current_ma": {"value": 3.619,    "source": {"kind": "app_note", "title": "TI SWRA478D", "locator": "§6.3.3, Eq. 4, p. 24"}},
                                 "duration_ms": {"value": 2.425,    "source": {"…": "…"}}},
    {"name": "standby",          "current_ma": {"value": 0.000965, "source": {"…": "…"}},
                                 "duration_ms": {"value": 997.575,  "source": {"…": "…"}}}]}}
  ```
  ```json
  {"method_version": "average_current/1",
   "average_current": {"average_ma": 0.009739, "peak_ma": 3.619, "cycle_ms": 1000}, "...": "..."}
  ```
  The note: 9.74 µA. The eight states of its spreadsheet, with standby, give 0.009741 mA.

## Power budget (`power_budget/1`)
- **Method:** each rail's output current in each mode is its loads' currents plus what the rails it feeds draw; a
  rail's input is its output through its regulator (`REGULATOR_KIND_NONE`: the same current; linear: plus that
  mode's `ground_current_ma`, SBVA027 Eq. 1; switching: input power = output power / efficiency, LM26420 Eq. 17–18);
  the battery's current in each mode is what the rails it feeds draw; its average weights each mode by its duration
  (SWRA478D's averaging).
- **In:** `battery_voltage_v`; `modes` (a name and a `duration_ms`); `rails` (a name, `fed_by` a rail or empty for
  the battery, `voltage_v`, `regulator`, linear `ground_current_ma` per mode, switching `efficiency_percent` per
  mode); `loads` (a name, a `rail`, `current_ma` per mode). **Out:** `rail_modes` (per rail and mode: current, power,
  regulator loss), `battery` (per mode: current and power), `battery_average_ma` (cite this run's `calc_id` in
  `battery_life`), `battery_peak_ma`.
- **Refused**, in this order. First of all, the request's size (`INVALID_INPUT`, before even `SOURCE_MISSING`: every
  other check costs in proportion to it, SK-T7): no modes, rails or loads, or more than 32 modes, 64 rails or 256
  loads; then, item by item, a name, `fed_by`, `rail` or `mode` over 100 bytes, or a list of values by mode with more
  than 32 items. Then `SOURCE_MISSING` for any input; then `INVALID_INPUT` for
  1. an item with no name, or a name used twice (names are case-sensitive);
  2. a rail's `regulator` not set (or not a kind at all); a `ground_current_ma` list on a rail that isn't linear, or
     an `efficiency_percent` list on one that isn't switching; a load with no `rail`;
  3. a value with no number in it, or one that is not finite;
  4. a value out of range: a voltage or duration not above 0, a current below 0, an efficiency not above 0 or above
     100;
  5. a value missing for a mode or given twice: a load's current and a switcher's efficiency in every mode, a linear
     rail's `ground_current_ma` in every mode or in none;
  6. a `REGULATOR_KIND_NONE` rail whose voltage isn't exactly its feed's, or a linear rail above its feed.

  Then `UNKNOWN_NAME` for a rail's `fed_by`, a load's `rail` or a mode that the request doesn't define; then
  `RAIL_LOOP` for a rail fed, directly or not, by itself.
- **Steps,** for each rail and mode in the request's order: `rail_modes[1V2][on].current_ma`, `.power_mw`,
  `.regulator_loss_mw` and `.input_current_ma` (what it draws from its feed); then `battery[on].current_ma` and
  `.power_mw` for each mode; then `battery_average_ma` and `battery_peak_ma`.
- **Warnings:** a switcher's efficiency must be read at each mode's own load (its switching losses "remain
  relatively fixed and dominate at lower output loads", LM26420 p. 23); a switcher carrying 0 mA in a mode still
  draws its own current, which this leaves out (B232); (practice) a switcher fed by the battery draws more as the
  cell's voltage falls; a linear regulator without `ground_current_ma` leaves its own current out, and a non-zero
  one has no worked example yet (B228); each mode's current is its average, so peaks inside a mode are not here.
- **Worked example** (LM26420 Table 3: 5 V in, 1.2 V out, 2 A, 86.2 %), then battery life from its run:
  ```json
  {"power_budget": {
    "battery_voltage_v": {"value": 5, "source": {"kind": "datasheet", "title": "TI LM26420 (SNVS579L)", "locator": "Table 3, p. 25"}},
    "modes": [{"name": "on", "duration_ms": {"value": 1000, "source": {"kind": "user", "title": "worked example", "locator": "calculators.md"}}}],
    "rails": [{"name": "1V2", "fed_by": "", "voltage_v": {"value": 1.2, "source": {"…": "…"}},
               "regulator": "REGULATOR_KIND_SWITCHING",
               "efficiency_percent": [{"mode": "on", "value": {"value": 86.2, "source": {"…": "…"}}}]}],
    "loads": [{"name": "load", "rail": "1V2", "current_ma": [{"mode": "on", "value": {"value": 2000, "source": {"…": "…"}}}]}]}}
  ```
  ```json
  {"calc_id": "sha256:aaaa…", "method_version": "power_budget/1",
   "power_budget": {"rail_modes": [{"rail": "1V2", "mode": "on", "current_ma": 2000, "power_mw": 2400, "regulator_loss_mw": 384.2}],
                    "battery": [{"mode": "on", "current_ma": 556.8, "power_mw": 2784.2}],
                    "battery_average_ma": 556.8, "battery_peak_ma": 556.8}, "...": "..."}
  ```
  A battery-life request then cites this run: `"average_current_ma": {"value": 556.8445, "source": {"kind": "calc",
  "title": "power_budget/1", "locator": "sha256:aaaa…"}}`.

## Battery life (`battery_life/1`)
- **Method:** TI SWRA478D Eq. 5, p. 24: life = capacity / average current.
- **In:** `capacity_mah` (at the load and temperature the cell will see: discovery's temperature range picks which
  datasheet figure to cite), `average_current_ma` (e.g. a `power_budget` or `average_current` run, source kind
  `calc`). **Out:** `life_h`, `life_days`, `life_years` (of 365 days). **Refused:** a capacity or current not
  above 0.
- **Warnings** (SWRA349): the rated capacity is for a low, steady current (p. 4); pulsed loads gave some cells only
  about half of it (p. 4); the internal resistance rises with use and in the cold (p. 6, 9); self-discharge is not in
  this answer (B229): take it off the capacity yourself, cited.
- **Steps:** `life_h` (Eq. 5), `life_days`, `life_years`.
- **Worked example** (SWRA478D Eq. 6, p. 24):
  ```json
  {"battery_life": {
    "capacity_mah":       {"value": 230,     "source": {"kind": "app_note", "title": "TI SWRA478D", "locator": "§6.3.3, Eq. 6, p. 24"}},
    "average_current_ma": {"value": 0.00974, "source": {"…": "…"}}}}
  ```
  ```json
  {"method_version": "battery_life/1",
   "battery_life": {"life_h": 23613.96, "life_days": 983.9, "life_years": 2.696},
   "warnings": ["self-discharge is not included (B229)", "..."], "...": "..."}
  ```
  The note prints "23613 hrs" (cut, not rounded) and "approximately 984 days".

## Track width (`track_width/1`)
- **Method:** Brooks and Adam (2015), a fit of IPC-2152's charts: outer layers, Eq. 3-2, p. 11, ΔT = 215.3 × I² ×
  W^-1.15 × Th^-1.0 (I in A, W and Th in mils, ΔT in °C), one fit for every copper thickness; inner layers at 2 oz,
  Table 3-1, p. 15, ΔT = 300 × I² × W^-1.15 × Th^-1.52. Given a temperature rise, the width is solved from the same
  equation and rounded up to the next nm (never narrower than the fit says; a value within 1e-6 nm of a whole nm
  counts as that nm).
- **In:** `layer` (outer, inner), `current_ma`, `copper_thickness` (a `CitedLength`: the fab's thickness; Brooks and
  Adam's calculator uses 1.35 mil per oz), and either `temperature_rise_c` (gives the width) or `width` (gives the
  rise). **Out:** `width_nm` (at least 1 nm: for a tiny current the fit gives less) and `temperature_rise_c` (the given
  one echoed). The steps convert to the fit's units first (`current_a`, `copper_thickness_mil`, `width_mil`), then
  give `temperature_rise_c`, or `width_mil` solved from the fit and `width_nm` rounded up.
- **Refused:** an inner layer with a thickness outside 2 oz's ±10 % (2.43–2.97 mil, 61 722–75 438 nm):
  `UNSUPPORTED_CASE` (B225), checked first; a thickness of 0 or below is `INVALID_INPUT`, not a case. Then, after the
  sources, `INVALID_INPUT`: `track_width.layer` not set; `track_width.given` (the proto's oneof) with neither the rise
  nor the width (or, from code that isn't the proto, both); a current, thickness, rise or width not above 0.
- **Warnings** (seven in every answer): the method is Brooks and Adam's fit of IPC-2152's charts, and IPC-2152 itself may give
  another width (B221); on an outer layer, the fit was checked against IPC-2152's 2 oz and 3 oz charts only, and at
  1 oz it is the formula's own curve: IPC-2152 has no separate 1 oz external data (p. 12–13; an inner layer is 2 oz
  only, so its answers give instead that the inner fits are weaker, p. 13); the fit is for a steady current (at
  30 MHz the skin effect takes p. 33's 39.97 °C to "almost 114", p. 34; a pulsed current heats by its RMS value, not
  its average: practice); the IPC data came from polyimide boards, and FR4 runs hotter (122.9 °C
  against 94.7 °C in their run, p. 31), so for FR4 the fit may read low; a shorter trace or a plane nearby runs
  cooler (p. 26, 28–31); a narrow track heats fast and one etched narrower than drawn runs hotter, so be
  conservative (p. 25–26); "thermal simulation models are required" for the full answer (p. 1).
- **The inner fit's constant** is Table 3-1's 300: Appendix 6 (p. 46) prints 300.3, which gives 33.26 °C for p. 33's
  example where the calculator shows 33.22 °C.
- **Worked examples** (p. 33, the authors' calculator: 100 mil, 2 oz, 10 A: 39.97 °C outer, 33.22 °C inner; 2 oz at
  2.70 mil, worked out from the 39.97 °C):
  ```json
  {"track_width": {"layer": "LAYER_OUTER",
    "current_ma":       {"value": 10000, "source": {"kind": "paper", "title": "Brooks and Adam, Trace Currents and Temperatures Revisited (2015)", "locator": "Figure 6-1, p. 33"}},
    "copper_thickness": {"value_nm": "68580", "source": {"…": "…"}},
    "width":            {"value_nm": "2540000", "source": {"…": "…"}}}}
  ```
  ```json
  {"method_version": "track_width/1", "track_width": {"width_nm": "2540000", "temperature_rise_c": 39.97}, "...": "..."}
  ```
  The inner layer (`LAYER_INNER`, the same inputs) gives 33.22 °C. Back the other way, 10 A with a 39.97 °C rise on
  an outer layer gives `width_nm` 2539726: the rise was rounded to two places (the exact rise of 100 mil is
  39.965 °C), so the width comes out 274 nm short of 100 mil. On an inner layer, 33.22 °C gives 2540248 (the exact
  rise is 33.224 °C).

## Not built (yet)
Via current (B224), inner layers at 0.5, 1 and 3 oz (B225), a warning for track widths outside the fitted data
(B233), self-discharge (B229), a linear regulator's own current with a worked example (B228), a coin cell's buffer
capacitor (B226), the crystal's gain margin (B218), and the proto's other kinds: impedance, voltage divider, RC
filter, clearance by voltage (B217).
