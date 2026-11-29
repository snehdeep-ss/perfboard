// The readable drawing's geometry of symbols and texts (M8b2-T6a-1). See TidyShapes.hpp.

#include "perfboard/schematic/TidyShapes.hpp"

#include "perfboard/schematic/LayoutRules.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <optional>
#include <set>
#include <utility>

namespace perfboard::schematic::tidy_detail {

namespace {

// KiCad's no-connect flag: its size (48 mil) and its pen (6 mil), half of both on each side of its point.
constexpr std::int64_t k_noConnectHalfNm = 685'800;
// The engine's power symbols' bodies (EngineSymbols.cpp): half their width across, their length along, and
// where their Value field's centre sits along the body.
constexpr std::int64_t k_groundHalfNm = 1'270'000;
constexpr std::int64_t k_groundLengthNm = 1'270'000;
constexpr std::int64_t k_railHalfNm = 762'000;
constexpr std::int64_t k_railLengthNm = 2'540'000;
constexpr std::int64_t k_groundValueNm = 3'810'000;
constexpr std::int64_t k_positiveValueNm = 3'556'000;
// A Value text along the body starts 0.635 mm past the body's end.
constexpr std::int64_t k_valueGapNm = 635'000;
// The engine's PWR_FLAG (KiCad's): its diamond 1.905 mm to each side and 3.81 mm long, its pin's mark behind
// its point, its Value "PWR_FLAG" centred 4.572 mm along.
constexpr std::int64_t k_flagHalfNm = 1'905'000;
constexpr std::int64_t k_flagLengthNm = 3'810'000;
constexpr std::int64_t k_flagValueNm = 4'572'000;
constexpr std::string_view k_flagValue = "PWR_FLAG";

Box BoxOfPoints(const std::vector<PointNm>& points) noexcept
{
    Box box{points.front(), points.front()};
    for (const PointNm point : points) {
        box.minNm = PointNm{std::min(box.minNm.xNm, point.xNm), std::min(box.minNm.yNm, point.yNm)};
        box.maxNm = PointNm{std::max(box.maxNm.xNm, point.xNm), std::max(box.maxNm.yNm, point.yNm)};
    }
    return box;
}

Box TurnedBox(const Box& box, const SymbolTurn turn) noexcept
{
    return BoxOfPoints({TurnPoint(box.minNm, turn), TurnPoint(box.maxNm, turn),
                        TurnPoint({box.minNm.xNm, box.maxNm.yNm}, turn),
                        TurnPoint({box.maxNm.xNm, box.minNm.yNm}, turn)});
}

bool IsOfUnit(const std::int32_t itemUnit, const std::int32_t unit) noexcept
{
    return itemUnit == unit || itemUnit == 0;
}

std::string MmText(const std::int64_t valueNm)
{
    constexpr std::int64_t k_nmPerUm = 1'000;
    constexpr std::int64_t k_umPerMm = 1'000;
    const std::int64_t um = valueNm / k_nmPerUm;
    return std::format("{}{}.{:03}", valueNm < 0 ? "-" : "", std::abs(um) / k_umPerMm,
                       std::abs(um) % k_umPerMm);
}

// A pin of length 0 has no body to say which way is out (A4): when one step out lands inside the closed box
// round the unit's pin ends and one step the other way does not, it leaves the other way.
Direction OutwardOf(const PinEnd& end, const Box& endsBox) noexcept
{
    if (end.lengthNm != 0) {
        return end.outward;
    }
    const bool isOutInside = Holds(endsBox, Step(end.endNm, end.outward, k_gridNm));
    const bool isBackInside = Holds(endsBox, Step(end.endNm, Opposite(end.outward), k_gridNm));
    return isOutInside && !isBackInside ? Opposite(end.outward) : end.outward;
}

} // namespace

PointNm Plus(const PointNm a, const PointNm b) noexcept
{
    return PointNm{a.xNm + b.xNm, a.yNm + b.yNm};
}

PointNm Minus(const PointNm a, const PointNm b) noexcept
{
    return PointNm{a.xNm - b.xNm, a.yNm - b.yNm};
}

Direction Opposite(const Direction direction) noexcept
{
    constexpr std::int32_t k_half = 2;
    constexpr std::int32_t k_ways = 4;
    return static_cast<Direction>((static_cast<std::int32_t>(direction) + k_half) % k_ways);
}

bool IsAlongX(const Direction direction) noexcept
{
    return direction == Direction::k_Left || direction == Direction::k_Right;
}

Box Moved(const Box& box, const PointNm by) noexcept
{
    return Box{Plus(box.minNm, by), Plus(box.maxNm, by)};
}

Box Joined(const Box& first, const Box& second) noexcept
{
    return BoxOfPoints({first.minNm, first.maxNm, second.minNm, second.maxNm});
}

bool Holds(const Box& box, const PointNm point) noexcept
{
    return point.xNm >= box.minNm.xNm && point.xNm <= box.maxNm.xNm && point.yNm >= box.minNm.yNm &&
           point.yNm <= box.maxNm.yNm;
}

bool Overlaps(const Box& first, const Box& second) noexcept
{
    constexpr std::int64_t k_sliverNm = 254'000; // BoxOverlaps.hpp's k_overlapSliverNm
    const std::int64_t deepX =
        std::min(first.maxNm.xNm, second.maxNm.xNm) - std::max(first.minNm.xNm, second.minNm.xNm);
    const std::int64_t deepY =
        std::min(first.maxNm.yNm, second.maxNm.yNm) - std::max(first.minNm.yNm, second.minNm.yNm);
    return deepX > k_sliverNm && deepY > k_sliverNm;
}

Box BoxAlong(const PointNm at, const Direction way, const std::int64_t behindNm, const std::int64_t aheadNm,
             const std::int64_t leftNm, const std::int64_t rightNm) noexcept
{
    switch (way) {
    case Direction::k_Right:
        return Box{{at.xNm - behindNm, at.yNm - leftNm}, {at.xNm + aheadNm, at.yNm + rightNm}};
    case Direction::k_Left:
        return Box{{at.xNm - aheadNm, at.yNm - rightNm}, {at.xNm + behindNm, at.yNm + leftNm}};
    case Direction::k_Up:
        return Box{{at.xNm - leftNm, at.yNm - aheadNm}, {at.xNm + rightNm, at.yNm + behindNm}};
    case Direction::k_Down:
        return Box{{at.xNm - rightNm, at.yNm - behindNm}, {at.xNm + leftNm, at.yNm + aheadNm}};
    }
    return Box{at, at};
}

Box RoundedOut(const Box& box) noexcept
{
    return Box{{RoundDownToGrid(box.minNm.xNm), RoundDownToGrid(box.minNm.yNm)},
               {RoundUpToGrid(box.maxNm.xNm), RoundUpToGrid(box.maxNm.yNm)}};
}

std::int64_t TextNm(const std::string_view text) noexcept
{
    return static_cast<std::int64_t>(text.size()) * k_charNm;
}

std::int32_t LabelSteps(const bool isGlobal, const std::string_view text) noexcept
{
    const std::int64_t lengthNm = TextNm(text) + (isGlobal ? k_globalExtraNm : k_localExtraNm);
    return static_cast<std::int32_t>((lengthNm + k_gridNm - 1) / k_gridNm);
}

Box LabelBoxNm(const bool isGlobal, const std::string_view text, const PointNm at,
               const Direction runs) noexcept
{
    if (isGlobal) {
        return BoxAlong(at, runs, k_globalBehindNm, TextNm(text) + k_globalExtraNm - k_globalBehindNm,
                        k_globalHalfNm, k_globalHalfNm);
    }
    // A local label sits above its wire along x, left of it along y, whichever way its text runs.
    const bool isUpperLeft = runs == Direction::k_Right || runs == Direction::k_Up;
    const std::int64_t aheadNm = TextNm(text) + k_localExtraNm - k_localBehindNm;
    return BoxAlong(at, runs, k_localBehindNm, aheadNm, isUpperLeft ? k_localUpperNm : k_localLowerNm,
                    isUpperLeft ? k_localLowerNm : k_localUpperNm);
}

std::int64_t TextBoxLengthNm(const std::string_view text) noexcept
{
    return TextNm(text) + k_fieldExtraNm;
}

Box TextBoxNm(const std::string_view text, const PointNm centre) noexcept
{
    const std::int64_t halfNm = (TextBoxLengthNm(text) + 1) / 2;
    const std::int64_t halfHeightNm = (k_fieldHeightNm + 1) / 2;
    return Box{{centre.xNm - halfNm, centre.yNm - halfHeightNm},
               {centre.xNm + halfNm, centre.yNm + halfHeightNm}};
}

// A Value field's box: across, centred `centreNm` along the body; along, from `startNm` along it.
// NOLINTBEGIN(bugprone-easily-swappable-parameters): two places along one body, named at both calls.
Box ValueBoxNm(const std::string_view text, const PointNm at, const Direction body, const ValueForm form,
               const std::int64_t centreNm, const std::int64_t startNm) noexcept
{
    const std::int64_t halfLengthNm = (TextBoxLengthNm(text) + 1) / 2;
    const std::int64_t halfHeightNm = (k_fieldHeightNm + 1) / 2;
    if (form == ValueForm::k_Across) {
        return BoxAlong(at, body, -(centreNm - halfHeightNm), centreNm + halfHeightNm, halfLengthNm,
                        halfLengthNm);
    }
    return BoxAlong(at, body, -startNm, startNm + TextBoxLengthNm(text), halfHeightNm, halfHeightNm);
}
// NOLINTEND(bugprone-easily-swappable-parameters)

Box PowerBodyBoxNm(const std::string_view net, const PointNm at, const Direction body) noexcept
{
    const bool isGround = PowerShapeOf(net) == PowerShape::k_Ground;
    const std::int64_t halfNm = isGround ? k_groundHalfNm : k_railHalfNm;
    return BoxAlong(at, body, 0, isGround ? k_groundLengthNm : k_railLengthNm, halfNm, halfNm);
}

Box PowerValueBoxNm(const std::string_view net, const PointNm at, const Direction body,
                    const ValueForm form) noexcept
{
    const PowerShape shape = PowerShapeOf(net);
    const bool isGround = shape == PowerShape::k_Ground;
    return ValueBoxNm(net, at, body, form,
                      shape == PowerShape::k_PositiveRail ? k_positiveValueNm : k_groundValueNm,
                      (isGround ? k_groundLengthNm : k_railLengthNm) + k_valueGapNm);
}

Box PwrFlagBodyBoxNm(const PointNm at, const Direction body) noexcept
{
    return BoxAlong(at, body, k_pinMarkNm, k_flagLengthNm, k_flagHalfNm, k_flagHalfNm);
}

Box PwrFlagValueBoxNm(const PointNm at, const Direction body, const ValueForm form) noexcept
{
    return ValueBoxNm(k_flagValue, at, body, form, k_flagValueNm, k_flagLengthNm + k_valueGapNm);
}

std::string PowerFieldName(const DrawnKind kind, const std::string_view pin)
{
    return std::format("{} {}", kind == DrawnKind::k_PwrFlag ? "flag" : "power", pin);
}

std::string PowerOwnerName(const std::string_view owner, const std::string_view fieldName)
{
    return std::format("{}:{}", owner, fieldName);
}

Box NoConnectBoxNm(const PointNm at) noexcept
{
    return Box{{at.xNm - k_noConnectHalfNm, at.yNm - k_noConnectHalfNm},
               {at.xNm + k_noConnectHalfNm, at.yNm + k_noConnectHalfNm}};
}

std::variant<SymbolGeometry, SchErrorInfo> ReadGeometry(const Part& part, const std::string& text)
{
    auto read = ReadSymbolText(text);
    if (auto* problem = std::get_if<std::string>(&read)) {
        return SchErrorInfo{std::string(draw_error_code::k_badSymbol),
                            std::format("the symbol of {} does not read: {}", part.refdes, *problem),
                            "send the symbol's full text, as a schematic's lib_symbols holds it"};
    }
    SymbolInfo info = std::get<SymbolInfo>(std::move(read));
    SymbolGeometry geometry;
    geometry.ends = std::move(info.pinEnds);
    geometry.shapes = std::move(info.shapeBoxes);
    std::set<std::int32_t> units;
    for (std::size_t index = 0; index < geometry.ends.size(); ++index) {
        geometry.endIndex.emplace(geometry.ends[index].number, index);
        if (geometry.ends[index].unit != 0) {
            units.insert(geometry.ends[index].unit);
        }
    }
    geometry.units =
        units.empty() ? std::vector<std::int32_t>{1} : std::vector<std::int32_t>(units.begin(), units.end());
    for (const Pin& pin : part.pins) {
        if (!geometry.endIndex.contains(pin.number)) {
            return SchErrorInfo{std::string(draw_error_code::k_badSymbol),
                                std::format("the symbol of {} has no pin {}", part.refdes, pin.number),
                                "the part's symbol text must be the one it was added with"};
        }
    }
    for (const PinEnd& end : geometry.ends) {
        if (!IsOnGrid(end.endNm)) {
            return SchErrorInfo{
                std::string(draw_error_code::k_pinOffGrid),
                std::format(
                    "pin {} of {} ({}) ends at ({}, {}) mm from the symbol's origin (page axes, y down), "
                    "off the 1.27 mm grid",
                    end.number, part.refdes, part.libId, MmText(end.endNm.xNm), MmText(end.endNm.yNm)),
                "use a symbol whose pin ends are all on the 1.27 mm (50 mil) grid, as KiCad's libraries are"};
        }
    }
    return geometry;
}

std::vector<TurnedPin> PinsOfUnit(const SymbolGeometry& geometry, const std::int32_t unit,
                                  const SymbolTurn turn)
{
    std::vector<PointNm> endPoints;
    for (const PinEnd& end : geometry.ends) {
        if (IsOfUnit(end.unit, unit)) {
            endPoints.push_back(end.endNm);
        }
    }
    std::vector<TurnedPin> pins;
    if (endPoints.empty()) {
        return pins;
    }
    const Box endsBox = BoxOfPoints(endPoints);
    for (const PinEnd& end : geometry.ends) {
        if (IsOfUnit(end.unit, unit)) {
            pins.push_back(
                TurnedPin{&end, TurnPoint(end.endNm, turn), TurnDirection(OutwardOf(end, endsBox), turn)});
        }
    }
    // By number; a full tie-break (a symbol may repeat a number: unit 0's pins and the unit's own).
    std::ranges::sort(pins, [](const TurnedPin& a, const TurnedPin& b) {
        return std::tie(a.end->number, a.end->unit, a.atNm.xNm, a.atNm.yNm, a.outward) <
               std::tie(b.end->number, b.end->unit, b.atNm.xNm, b.atNm.yNm, b.outward);
    });
    return pins;
}

Box BodyBoxNm(const SymbolGeometry& geometry, const std::int32_t unit, const SymbolTurn turn)
{
    std::vector<PointNm> points;
    for (const ShapeBox& shape : geometry.shapes) {
        if (IsOfUnit(shape.unit, unit)) {
            points.push_back(shape.minNm);
            points.push_back(shape.maxNm);
        }
    }
    for (const PinEnd& end : geometry.ends) {
        if (!IsOfUnit(end.unit, unit)) {
            continue;
        }
        for (const PointNm point : {end.endNm, end.RootNm()}) {
            points.push_back(PointNm{point.xNm - k_pinMarkNm, point.yNm - k_pinMarkNm});
            points.push_back(PointNm{point.xNm + k_pinMarkNm, point.yNm + k_pinMarkNm});
        }
    }
    if (points.empty()) {
        return Box{};
    }
    return RoundedOut(TurnedBox(BoxOfPoints(points), turn));
}

Box PinsBoxNm(const SymbolGeometry& geometry, const std::int32_t unit, const SymbolTurn turn)
{
    std::vector<PointNm> points;
    for (const PinEnd& end : geometry.ends) {
        if (IsOfUnit(end.unit, unit)) {
            points.push_back(end.endNm);
            points.push_back(end.RootNm());
        }
    }
    if (points.empty()) {
        return Box{};
    }
    return TurnedBox(RoundedOut(BoxOfPoints(points)), turn);
}

} // namespace perfboard::schematic::tidy_detail
