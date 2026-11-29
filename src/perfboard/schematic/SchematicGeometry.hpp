// SchematicGeometry: points, directions and the grid of part 1's plain drawing (M8b-T6), in integer
// nanometres on the page: x to the right, y DOWN (a schematic page's own axes; a symbol library's y is up,
// and SymbolText turns it over when it reads a pin). KiCad's schematic unit is 100 nm; kicad_sch converts at
// its edge (ADR-0030, point 10). Every value here is a whole number of nanometres: no float.

#pragma once

#include <compare>
#include <cstdint>
#include <optional>
#include <string_view>

namespace perfboard::schematic {

// KiCad's schematic grid: 50 mil, 1.27 mm. Every point the drawing makes is on it (the lead's rule 1).
inline constexpr std::int64_t k_gridNm = 1'270'000;

struct PointNm
{
    std::int64_t xNm = 0;
    std::int64_t yNm = 0;

    auto operator<=>(const PointNm&) const = default;
};

// A direction on the page, in counter-clockwise order (each one a quarter turn on from the one before, as the
// page is seen: y down). k_Up is towards smaller y.
enum class Direction : std::uint8_t {
    k_Right,
    k_Up,
    k_Left,
    k_Down,
};

// "right", "up", "left", "down".
[[nodiscard]] std::string_view ToString(Direction direction) noexcept;
[[nodiscard]] std::optional<Direction> ParseDirection(std::string_view text) noexcept;

// The point `distanceNm` away from `from` in `direction`.
[[nodiscard]] PointNm Step(PointNm from, Direction direction, std::int64_t distanceNm) noexcept;

// The quarter turns, counter-clockwise on the page, from `from` to `to` (0 to 3).
[[nodiscard]] std::int32_t QuarterTurns(Direction from, Direction to) noexcept;

[[nodiscard]] bool IsOnGrid(PointNm point) noexcept;

// How a symbol is turned on the page (M8b2-T6a-1, T2.9 A2): first mirrored (left and right swapped) when
// isMirrored, then turned quarterTurns quarter turns (0 to 3) counter-clockwise as the page is seen. KiCad
// builds a symbol's transform the same way, step by step (K9: eeschema/sch_symbol.cpp:3723-3871, its quarter
// turn TRANSFORM(0, 1, -1, 0) takes the page's down to its right; SYM_MIRROR_Y is (-1, 0, 0, 1)). kicad_sch
// maps it to KiCad's orientation (T6b checks every one of the eight against KiCad's own pin places).
struct SymbolTurn
{
    std::int32_t quarterTurns = 0;
    bool isMirrored = false;

    bool operator==(const SymbolTurn&) const = default;
    // By quarter turns, then unmirrored before mirrored.
    std::strong_ordering operator<=>(const SymbolTurn& other) const noexcept
    {
        if (quarterTurns != other.quarterTurns) {
            return quarterTurns <=> other.quarterTurns;
        }
        return static_cast<std::int32_t>(isMirrored) <=> static_cast<std::int32_t>(other.isMirrored);
    }
};

// A point of a symbol, from its origin, as the turned symbol puts it (exact, whole nm): x' = -x when
// mirrored, then each quarter turn (x, y) -> (y, -x) in the page's axes (y down).
[[nodiscard]] PointNm TurnPoint(PointNm point, SymbolTurn turn) noexcept;

// A direction as the turned symbol points it: left and right swapped when mirrored, then each quarter turn
// one step on counter-clockwise (right, up, left, down).
[[nodiscard]] Direction TurnDirection(Direction direction, SymbolTurn turn) noexcept;

// The multiple of k_gridNm at or below (RoundDownToGrid) or at or above (RoundUpToGrid) a value.
[[nodiscard]] std::int64_t RoundDownToGrid(std::int64_t valueNm) noexcept;
[[nodiscard]] std::int64_t RoundUpToGrid(std::int64_t valueNm) noexcept;

// A length in millimetres as KiCad's files write it ("-7.62", "10.16", "0", "2.5400") into exact integer
// nanometres, read from the decimal text itself (never through a double, so 7.62 mm is 7,620,000 nm and
// not one nanometre off). An optional sign, digits, and an optional point with digits after it, of which
// only the first 6 may be other than 0 (a nanometre is 0.000001 mm; KiCad writes at most 4). Nullopt for
// anything else (exponents, a non-zero digit past the sixth decimal, more than 9 digits before the point, no
// digit at all).
[[nodiscard]] std::optional<std::int64_t> ParseMmAsNm(std::string_view text) noexcept;

} // namespace perfboard::schematic
