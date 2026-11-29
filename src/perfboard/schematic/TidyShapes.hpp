// TidyShapes: the readable drawing's geometry of one symbol and of every text it draws (M8b2-T6a-1, T2.9 A2,
// A3, A5, A6, A13, A16), shared by its files and used nowhere else (not part of the library's API).
//
// The boxes are the ones T3 measured in KiCad (LayoutRules.hpp), so the layout's own H1 test (T2.5 rule 5)
// judges what KiCad's will at T6b:
// - a symbol's body box (A3): every drawn shape of the unit and of unit 0 (grown by half its stroke), every
//   pin end of the unit and of unit 0 grown by KiCad's pin mark (0.3811 mm), rounded out to the grid; after
//   the symbol's turn;
// - a label's box against its point (local: above or left of its wire; global: centred);
// - a field's and a title's box: n x 1.6933 + 0.2224 by 2.0433 mm, along x, centred on its point;
// - a power symbol's and a PWR_FLAG's body box (the engine's own symbol text) and its Value field's box,
//   which the layout places (as A6 does for parts' fields; the helper's reading for the lead): running the
//   way the body points from 0.635 mm past its end, so the symbol is no wider than the 2.54 mm between two
//   pins, or across the body at the library's place (KiCad's look) when that is not free;
// - a no-connect flag's: KiCad's (its size 1.2192 mm and its pen 0.1524 mm, half of both each side).
#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SymbolText.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::schematic::tidy_detail {

using Box = ScoredBoxNm;

[[nodiscard]] PointNm Plus(PointNm a, PointNm b) noexcept;
[[nodiscard]] PointNm Minus(PointNm a, PointNm b) noexcept;
[[nodiscard]] Direction Opposite(Direction direction) noexcept;
[[nodiscard]] bool IsAlongX(Direction direction) noexcept;

[[nodiscard]] Box Moved(const Box& box, PointNm by) noexcept;
[[nodiscard]] Box Joined(const Box& first, const Box& second) noexcept;
[[nodiscard]] bool Holds(const Box& box, PointNm point) noexcept; // edges included
// H1's test (T2.5 rule 5): the two share an area more than 0.254 mm deep both ways.
[[nodiscard]] bool Overlaps(const Box& first, const Box& second) noexcept;
// The box from `at`, `behindNm` back against `way` to `aheadNm` on along it, and `leftNm` / `rightNm` to each
// side of it ("left" as seen looking along `way` on the page: for k_Right it is up).
[[nodiscard]] Box BoxAlong(PointNm at, Direction way, std::int64_t behindNm, std::int64_t aheadNm,
                           std::int64_t leftNm, std::int64_t rightNm) noexcept;
// The smallest box on the grid that holds `box`.
[[nodiscard]] Box RoundedOut(const Box& box) noexcept;

// A text of n bytes at 1.27 mm: n x 1.6933 mm (T3's bound for its widest character).
[[nodiscard]] std::int64_t TextNm(std::string_view text) noexcept;
// The grid steps a label of this kind and text needs along its wire.
[[nodiscard]] std::int32_t LabelSteps(bool isGlobal, std::string_view text) noexcept;
// A label's box: its point `at`, its text running `runs`.
[[nodiscard]] Box LabelBoxNm(bool isGlobal, std::string_view text, PointNm at, Direction runs) noexcept;
// A field's or a title's box, its text along x, centred on `centre`.
[[nodiscard]] Box TextBoxNm(std::string_view text, PointNm centre) noexcept;
// A field's or a title's length along x.
[[nodiscard]] std::int64_t TextBoxLengthNm(std::string_view text) noexcept;
// Where a power symbol's or a PWR_FLAG's Value text goes.
enum class ValueForm : std::uint8_t {
    k_Across, // centred on the body's axis past its end, the text across the body (the library's place)
    k_Along,  // from 0.635 mm past the body's end, the text running the way the body points
};
// The body box of the engine's power symbol of `net` at `at`, pointing `body`; its Value field's box. The
// same for a PWR_FLAG (its Value "PWR_FLAG"). A no-connect flag's box.
[[nodiscard]] Box PowerBodyBoxNm(std::string_view net, PointNm at, Direction body) noexcept;
[[nodiscard]] Box PowerValueBoxNm(std::string_view net, PointNm at, Direction body, ValueForm form) noexcept;
[[nodiscard]] Box PwrFlagBodyBoxNm(PointNm at, Direction body) noexcept;
[[nodiscard]] Box PwrFlagValueBoxNm(PointNm at, Direction body, ValueForm form) noexcept;
[[nodiscard]] Box NoConnectBoxNm(PointNm at) noexcept;
// The name a power symbol's or PWR_FLAG's own Value field item has as its pin ("power 3", "flag 3"), and the
// owner name H1 gives the symbol and that field alike ("U1:power 3"), so the two never count against each
// other.
[[nodiscard]] std::string PowerFieldName(DrawnKind kind, std::string_view pin);
[[nodiscard]] std::string PowerOwnerName(std::string_view owner, std::string_view fieldName);

// One part's symbol as the readable drawing uses it.
struct SymbolGeometry
{
    std::vector<PinEnd> ends;
    std::map<std::string, std::size_t> endIndex; // pin number -> its place in `ends`
    std::vector<ShapeBox> shapes;
    std::vector<std::int32_t> units; // the units that have pins, ascending; {1} when every pin is shared

    [[nodiscard]] const PinEnd& GetEndConst(const std::string& number) const
    {
        return ends.at(endIndex.at(number));
    }
};

// The geometry of `part` from its symbol text, or a refusal: BAD_SYMBOL (a text that does not read, a pin the
// part has and the symbol lacks) or PIN_OFF_GRID (A1), with part 1's words.
[[nodiscard]] std::variant<SymbolGeometry, SchErrorInfo> ReadGeometry(const Part& part,
                                                                      const std::string& text);

// A pin of one unit after the symbol's turn, from the symbol's origin.
struct TurnedPin
{
    const PinEnd* end = nullptr;
    PointNm atNm;                          // its connection end
    Direction outward = Direction::k_Left; // the way a wire leaves it (A4 applied)
};

// The unit's pins (its own and unit 0's), in pin-number order, turned. A4: a pin of length 0 whose one step
// out lands inside the closed box round the unit's pin ends, where one step the other way does not, leaves
// the other way.
[[nodiscard]] std::vector<TurnedPin> PinsOfUnit(const SymbolGeometry& geometry, std::int32_t unit,
                                                SymbolTurn turn);
// The unit's body box (A3), from the origin, after the turn.
[[nodiscard]] Box BodyBoxNm(const SymbolGeometry& geometry, std::int32_t unit, SymbolTurn turn);
// The box round the unit's pin ends and roots (R4's box, part 1's BoxOf), rounded out to the grid, turned.
[[nodiscard]] Box PinsBoxNm(const SymbolGeometry& geometry, std::int32_t unit, SymbolTurn turn);

} // namespace perfboard::schematic::tidy_detail
