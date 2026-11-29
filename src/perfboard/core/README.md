# perfboard_core

The basics every other library uses. No KiCad, no files, no network: just plain C++20.

- **Namespace:** `perfboard::core`
- **CMake target:** `perfboard_core` (static library)
- **May depend on:** the C++ standard library only. The build enforces this: this folder starts with
  no include paths or defines from KiCad's build, so a KiCad or wx include fails to compile.
- **Include as:** `#include "perfboard/core/Result.hpp"`
- **Tests:** `tests/unit/core` (run with `scripts/test.sh`)

## Main types
| File | What it is |
|---|---|
| `ErrorCode.hpp` | The fixed list of ways a call can fail (`k_NotFound`, `k_IoError`, ...) and `ToString()`, which gives each a stable name such as `"not_found"`. The names are part of the API: add new ones, never change old ones. |
| `Result.hpp` | `Result<T>`: a value or an `ErrorCode`. Never throws, never allocates, so it is safe in fast code (Zone A). For "no value", return a bare `ErrorCode`. |
| `EngineException.hpp` | The one exception type our code throws (setup code only, Zone B). Carries an `ErrorCode` and a plain message. |
| `Contracts.hpp` | Bug checks: `PB_PRECONDITION`, `PB_INVARIANT` (Debug builds only) and `PB_ASSERT_ALWAYS` (every build). A failed check prints file and line, then stops the program. |
| `Hash.hpp` | `Fnv1a64()` (and `Fnv1a64Step()` for hashing field by field): a small, fast 64-bit hash for "are these bytes the same?" (board fingerprints, the model digest). Not a security hash. |
| `KicadText.hpp` | B837: `UnescapeKicadText()`: a name as people read it, by KiCad's `UnescapeString` rule (`Net-(U4-RXD2{slash}RMIISEL)` reads `Net-(U4-RXD2/RMIISEL)`). For `api::BoardNetName`, which takes a net name in either form. B848: a loop with its own stack, not a call per brace level (any nesting, time linear in the length). |
| `NaturalOrder.hpp` | `NaturalLess()`: text in the order people sort names (R2 before R10, pad 2 before pad 10); total, no locale. For refdes in the AI views and pad numbers in the board model. |
| `Base64.hpp` | `EncodeBase64`, `DecodeBase64` (RFC 4648, padded, strict): bytes as text and back, for the schematic worker's pipe (M8b-T8: a picture or a saved file inside one JSON line). |
| `Quantity.hpp` | `Quantity<TTag, TRep>`: a whole number with a unit attached, so different units can't be mixed by mistake. |
| `Units.hpp` | The unit types: `Nm` (nanometres, 64-bit) and `Ddeg` (tenths of a degree, 32-bit), plus `k_nmPerMm` and `k_ddegPerDegree`. |

## Rules
- Error handling has three zones (fast code, setup code, process edge): see `docs/CODING_STANDARD.md` §3.
- Stored geometry is whole nanometres (`Nm`). Millimetres appear only at the API edge.
