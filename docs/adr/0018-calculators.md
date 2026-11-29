# ADR-0018: Calculators as engine tools: every number in and out has a source
- Status: accepted (2026-11-05, SK-T11, SK's close-out); proposed 2026-11-03 (SK-T3)
- Date: 2026-11-03

## Context
A board design keeps needing the same sums: a crystal's load capacitors, a regulator's heat, the average current and
power budget, a battery's life, a track's width. An AI asked for them guesses or half-remembers a formula, and a
reviewer can't tell a checked number from a made-up one. The user's rule for SK (BACKLOG B175, 2026-11-01): every
number from a tool run or a datasheet line with its page, and a critic that rejects any number without a source;
the calculators are engine tools that both the harness and the MCP adapter call, each checked against a vendor's
worked example. The harness asked (2026-11-03) for the calculators as engine tools or RPCs whose replies cite their
formula and source, so it can show and check them; it plans its own skills after its H6, against this contract. The
proto already had a `Calculate` RPC with a loose map of numbers and no sources. (θJA, below, is how many °C a
chip rises above the air per watt it turns into heat.)

## Decision
1. **A library with no KiCad: `src/perfboard/calc`.** It links only `core`. Plain, deterministic functions that
   return an answer or a `Refusal` naming the input (a `std::variant`, as the kernel's `ResolveJob` does:
   `core::Result` holds only an `ErrorCode`, too little to name an input; amended in SK-T4). Not a hot path (Zone B:
   allocation is fine, so not `noexcept`). It works in the contract's units (pF, V, mA, mW, °C), so the API's
   `Calculate` handler maps the proto to it field by field, with no unit conversion.
2. **Every number is cited.** An input is a `CitedNumber` (or `CitedLength`, integer nm) with a `Source`; it is refused
   unless the source has a kind (from a fixed list), a title and a locator, `SOURCE_MISSING` (the SK plan's Q5 a).
   Units are in the field names, with no fractions (efficiency in %, a mode's time as a duration). The old map form of
   `CalculateRequest` carries no sources, so it is refused too. A result cites its run: kind `calc`, title the
   `method_version`, locator the `calc_id`. The engine checks that a source is named, not that it says what is
   claimed; the harness's critic reads the document.
3. **One typed message per calculator,** in a `oneof` (a group of fields of which one is set) on `CalculateRequest`
   and on `CalculateResponse` (fields from
   10; additive to the M3 proto, so `buf breaking` stays clean). Units are in the field names. The reply also carries
   the working step by step, every input as read with its source, the method's sources, the warnings the sources give
   and what the answer leaves out.
4. **A run has an identity.** `method_version` (e.g. `crystal_load/1`) changes when a method changes; `calc_id` is
   `"sha256:"` and a digest of the method version and the typed calculation, so the same request gives the same id
   and reply, byte for byte, in any engine of the same build. It is opaque (its bytes may change between builds), and
   the engine keeps no runs: to check a result again, keep its request and run it again.
5. **No session, off the board thread.** A calculation needs no board, so it never waits for one: it answers while a
   placement or a route runs. It is not journaled (it changes no board); the Evidence Pack lists the runs (M9, B215).
6. **A method is built only with a worked example from a real source** (SK-T2's rule: a vendor note, a datasheet, a
   standard or a published paper). Each method's sources are constants in `MethodSources.hpp`, so a reply and its
   test cite the same text; tests are named after their source (`CrystalLoadTest.StAn2867Rev25Page13`) and
   reproduce the worked example to its printed precision. A case without one is refused, `UNSUPPORTED_CASE`, naming its
   BACKLOG item. The documents are listed with their pages, quotes and hashes in `docs/research/calc-sources/`;
   `scripts/get-calc-sources.sh` fetches them into `build/`, never into the repo (vendor copyright).
7. **First calculators** (SK-T2): crystal load capacitors (ST AN2867), regulator heat (TI SBVA027; LM26420, SNVA951),
   average current, power budget and battery life (TI SWRA478D; SWRA349's warnings), track width (Brooks and Adam's
   fit of IPC-2152's charts: outer layers, and inner layers at 2 oz). The contract: `docs/design/calculators.md`.

## Consequences
- The harness and the MCP adapter get the same numbers with the same sources; a template field holds a number the
  same way whether it came from a datasheet or a run (`CitedNumber`).
- Asking a quick what-if needs a source too (kind `user`, said so in `quote`): a little friction, on purpose.
- Some calculators ship narrower than the user's list until a worked example is found: via current (B224), inner
  layers at other weights (B225), self-discharge (B229), a linear regulator's own current (B228). Each answer says
  what it leaves out.
- A method is only as good as its source: θJA is measured on a standard test board, efficiency at 25 °C, IPC-2152's
  data on polyimide boards. The warnings go into every answer; they don't make the number right for every board.
- After SK-T3, changes to these messages are additive and announced to the API's callers.
