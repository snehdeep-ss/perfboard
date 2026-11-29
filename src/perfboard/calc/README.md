# calc

`perfboard::calc`, target `perfboard_calc`: **the calculators** (SK, ADR-0018), the sums a board design keeps
asking for, each number in and out with its source. Plain C++: it links `perfboard_core` only, no KiCad, no board,
no files, no network, so its unit tests (`tests/unit/calc`) link nothing else and `scripts/test-kicad-free.sh`
builds it alone. The `Calculate` RPC (SK-T7) maps the proto to it; the contract, with a request and reply per
calculator, is `docs/design/calculators.md`.

| File | What |
|---|---|
| `Cited.hpp` | `Source` (kind, title, locator, quote), `CitedNumber`, `CitedLength`, and the kinds a source may have. |
| `CalcReport.hpp` | What every answer carries besides its numbers (`CalcReport`: method version and sources, steps, inputs, warnings); `Refusal` and its codes; `CalcOutcome<T>`, an answer or a refusal. |
| `InputChecks.hpp` | The checks every calculator makes first, in the contract's order: each given input's source; a list's names; missing, unused, non-finite and out-of-range inputs (each `InputSlot` carries its `Range`); `RefuseInput` and `RefuseValue` for a calculator's own checks; the reply's echo of the inputs. |
| `MethodSources.hpp` | One constant per document and place a method comes from, so a reply and its test cite the same text. |
| `RegulatorKind.hpp` | Linear, switching, or none (a switch or a wire). |
| `CrystalLoad.hpp` | A crystal's two load capacitors (ST AN2867 Rev 25 §3.3). |
| `RegulatorHeat.hpp` | A regulator's loss, junction temperature and the limits that keep it cool enough: linear (TI SBVA027), switching (TI LM26420, TI SNVA951). |
| `AverageCurrent.hpp` | The average current over a cycle of states, or a day of modes (TI SWRA478D §6.3.3). |
| `PowerBudget.hpp` | What each rail carries in each mode, through its regulator, back to the battery; the battery's average and peak (SBVA027, LM26420, SWRA478D). |
| `BatteryLife.hpp` | Capacity over the average current (TI SWRA478D Eq. 5), with SWRA349's warnings; self-discharge left out (B229). |
| `TrackWidth.hpp` | A track's width for a current and temperature rise, or its rise at a width (Brooks and Adam's fit of IPC-2152's charts, 2015): outer layers at any copper thickness, inner layers at 2 oz (B225). |

Rules:
- **A method is built only with a worked example from a real source** (SK-T2's rule: a vendor note, a datasheet, a
  standard or a published paper), listed with its pages and quotes in `docs/research/calc-sources/README.md`. Its
  test is named after the source (`CrystalLoadTest.StAn2867Rev25Page13`) and reproduces the example to its printed
  precision, apart from two numbers a source works out from its own rounding (`docs/design/calculators.md`).
- **Every input is cited, and checked in a fixed order:** a list's size and its names' lengths first of all
  (`INVALID_INPUT`: every other check costs in proportion to them; at most 100 bytes a name); a case with no sourced
  method yet (`UNSUPPORTED_CASE`: track width's inner layers outside 2 oz); then a source with no kind, title or
  locator (`SOURCE_MISSING`); then a missing input, one the case doesn't use, a number that isn't finite, a value out of
  range, and the inputs against each other (`INVALID_INPUT`); then a name the request doesn't define
  (`UNKNOWN_NAME`) and rails that feed each other (`RAIL_LOOP`). A refusal names the input by its path in the
  request.
- **Units in the names, the contract's own** (pF, V, mA, mW, °C, °C/W, %, nm; CODING_STANDARD §2.2): the library works
  in the units the proto and the datasheets use, so the RPC copies numbers across and converts nothing. A formula
  its source writes in other units (track width's A and mils) converts inside the calculator, in a step of its own.
- **Every step says where its equation comes from,** and the answer lists the warnings its sources give and what it
  leaves out. A step of plain arithmetic (a sum, a product, the largest) cites the calculation itself (`Arithmetic`,
  kind `calc`); a warning taken from practice, not a source, says "(practice)".
- **Deterministic:** plain functions of their request; equal requests give equal answers, down to every string.
- **Zone B** (not a hot path): a calculation allocates its strings, so the calculators aren't `noexcept`; a wrong input
  is a `Refusal`, never an exception.
