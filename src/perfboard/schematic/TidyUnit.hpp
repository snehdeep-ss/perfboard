// TidyUnit: one unit of a part drawn alone (M8b2-T6a-1), the working parts TidyParts.cpp (the unit's pins and
// rooms), TidyUnit.cpp (rooms, stubs, fields) and TidyPower.cpp (power symbols and PWR_FLAGs) share. Not API:
// use TidyParts.hpp.
#pragma once

#include "perfboard/schematic/TidyParts.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::tidy_detail {

// How far a power pin's stub (and a PWR_FLAG's place on it) may grow before its symbols are free, in steps.
constexpr std::int32_t k_maxStubGrowSteps = 40;
constexpr std::int32_t k_maxFlagGapSteps = 20;
// How far a field may move out from A6's place, step by step, when that place is not free (A6's list of a
// field's places: its place, then one step at a time the way FieldAway gives).
constexpr std::int32_t k_maxFieldMoveSteps = 20;

// The way the `index`th shown field of a unit moves out from A6's place when that is not free: right for a
// part of 2 pins standing, else up for the first field and down for the others.
[[nodiscard]] Direction FieldAway(bool isTwoPins, bool isLying, std::size_t index) noexcept;

// The way `quarters` quarter turns counter-clockwise on from `direction`.
[[nodiscard]] Direction TurnedQuarter(Direction direction, std::int32_t quarters) noexcept;

// A refusal (DRAWING_OVERLAP) naming the part and what of its own shape clashes.
[[nodiscard]] SchErrorInfo Overlap(const Part& part, const std::string& what);

// One unit drawn alone, at its own origin: its footprint, items, pins, staggered labels and boxes.
struct UnitDrawing
{
    Footprint footprint;
    std::vector<DrawnItem> items;
    std::vector<PinPlace> pins;
    std::int32_t staggeredPairs = 0;
    Box bodyBox;
    Box pinsBox;
};

// What drawing one unit works with: its part and the design's facts, its own canvas (what it has drawn so
// far, and the lanes it keeps while its power symbols are placed) and what it has drawn.
struct UnitContext
{
    const NetFacts* facts = nullptr;
    const Part* part = nullptr;
    std::int32_t unit = 1;
    std::optional<Direction> fieldRow; // D2: the side of one text row of fields (DrawPartAlone)
    Canvas canvas;
    UnitDrawing out;
    std::vector<std::pair<Box, PinRef>> labelBoxes; // the rooms' label boxes so far

    void Put(const FootPoint& point)
    {
        Footprint one;
        one.points.push_back(point);
        canvas.Add(one, {});
        out.footprint.points.push_back(point);
    }
    // Kept on the unit's own canvas while it is drawn, not part of its footprint.
    void Reserve(const FootPoint& point)
    {
        Footprint one;
        one.points.push_back(point);
        canvas.Add(one, {});
    }
    void Put(const FootBox& box)
    {
        Footprint one;
        one.boxes.push_back(box);
        canvas.Add(one, {});
        out.footprint.boxes.push_back(box);
    }
    [[nodiscard]] bool IsFree(const FootPoint& point) const
    {
        Footprint one;
        one.points.push_back(point);
        return canvas.IsFree(one, {});
    }
    [[nodiscard]] bool IsFree(const FootBox& box) const
    {
        Footprint one;
        one.boxes.push_back(box);
        return canvas.IsFree(one, {});
    }
    [[nodiscard]] DrawnItem PinItem(const DrawnKind kind, const PinPlace& pin) const
    {
        DrawnItem item;
        item.kind = kind;
        item.sheet = part->sheet;
        item.owner = part->refdes;
        item.pin = pin.pin.pin;
        item.unit = unit;
        item.text = pin.net;
        return item;
    }
};

// The pin's net, or the net of its own an open pin has.
[[nodiscard]] std::string NetOrOpen(const PinPlace& pin);

// A5: the pin's room and its label's box (TidyUnit.cpp).
[[nodiscard]] std::optional<SchErrorInfo> AddRoom(UnitContext& context, PinPlace& pin);
// A stub's points from the pin's end, steps 1 to `steps`: free on the unit's canvas; put there with its wire.
[[nodiscard]] bool StubIsFree(const UnitContext& context, const PinPlace& pin, std::int32_t steps);
void PutStub(UnitContext& context, PinPlace& pin, std::int32_t steps);
// A6: the unit's shown fields (D3: the part's marks; the first two at A6's places, each later one a text row
// farther out on the Value's side; in one row on `fieldRow`'s side for a part of 2 pins: D2); DRAWING_OVERLAP
// when one finds no free place.
[[nodiscard]] std::optional<SchErrorInfo> AddFields(UnitContext& context);
// The ways a power symbol may point at a stub's end. A13's first: up for a positive rail, down for ground and
// a negative one, when free; else along the stub. Then the two ways across the stub (the helper's reading for
// the lead: so a symbol finds a place whenever one exists at that length). Never back into the part.
[[nodiscard]] std::vector<Direction> PowerWays(const PinPlace& pin);
// A13: a power pin's stub, power symbol and PWR_FLAG (TidyPower.cpp).
[[nodiscard]] std::optional<SchErrorInfo> AddPower(UnitContext& context, PinPlace& pin, bool isFlagged);

} // namespace perfboard::schematic::tidy_detail
