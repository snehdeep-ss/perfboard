// A9: the rail rows of a block (M8b2-T6a-1). See TidyBlocks.hpp.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyBlocks.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <tuple>
#include <utility>

namespace perfboard::schematic::tidy_detail {

namespace {

constexpr std::array<Direction, 4> k_sideOrder = {Direction::k_Up, Direction::k_Down, Direction::k_Left,
                                                  Direction::k_Right};

// A row as one footprint, from its own origin: the upper wire on y = 0.
struct Row
{
    std::vector<PartDrawing> parts;
    std::vector<DrawnItem> items;
    Footprint footprint;
};

std::optional<Box> UnionOf(const std::map<std::int32_t, Box>& boxes)
{
    std::optional<Box> joined;
    for (const auto& [unit, box] : boxes) {
        joined = joined ? Joined(*joined, box) : box;
    }
    return joined;
}

void AddWirePoints(Footprint& footprint, const std::string& net, const PointNm a, const PointNm b)
{
    Direction way = a.yNm < b.yNm ? Direction::k_Down : Direction::k_Up;
    if (a.yNm == b.yNm) {
        way = a.xNm < b.xNm ? Direction::k_Right : Direction::k_Left;
    }
    for (PointNm at = a; at != b; at = Step(at, way, k_gridNm)) {
        footprint.points.push_back(FootPoint{at, net, PointKind::k_Wire, {}});
    }
    footprint.points.push_back(FootPoint{b, net, PointKind::k_Wire, {}});
}

// A row's part's other pin than its up pin (a part of 2 pins), or empty.
std::string DownPin(const SheetInputs& inputs, const SmallPart& small, const std::string& up)
{
    const std::vector<Pin>& pins = inputs.parts.at(small.refdes)->pins;
    const auto other = std::ranges::find_if(pins, [&up](const Pin& pin) { return pin.number != up; });
    return up.empty() || other == pins.end() ? std::string() : other->number;
}

// One part of a row: drawn standing, its up pin up, both pins joined by stubs; its stubs' ends.
struct RowPart
{
    PartDrawing drawing;
    PointNm upperEndNm;
    PointNm lowerEndNm;
    std::string upperNet;
    std::string lowerNet;
    std::string upperPin;
    std::string lowerPin;
};
std::variant<RowPart, SchErrorInfo> DrawRowPart(const SheetInputs& inputs, const SmallPart& small)
{
    const std::string up = small.upPin ? small.upPin->pin : std::string();
    const std::string down = DownPin(inputs, small, up);
    const std::optional<SymbolTurn> turn =
        TurnPointing(inputs.geometries.at(small.refdes), up, Direction::k_Up);
    auto drawn = DrawOne(inputs, small.refdes, turn.value_or(SymbolTurn{}),
                         {{up, k_stubSteps}, {down, k_stubSteps}}, std::nullopt);
    if (auto* refusal = std::get_if<SchErrorInfo>(&drawn)) {
        return std::move(*refusal);
    }
    auto& drawing = std::get<PartDrawing>(drawn);
    const PinPlace* upper = LeaderOf(drawing, up);
    const PinPlace* lower = LeaderOf(drawing, down);
    if (upper == nullptr || lower == nullptr) {
        // A decoupling part has two pins and an up pin (T4), and the drawing has both: our own bug.
        return InternalFault(
            std::format("the row part {} has no drawn pin {} or {}", small.refdes, up, down));
    }
    return RowPart{drawing,
                   Step(upper->atNm, upper->outward, k_stubSteps * k_gridNm),
                   Step(lower->atNm, lower->outward, k_stubSteps * k_gridNm),
                   upper->net,
                   lower->net,
                   up,
                   down};
}

// The row's power symbol at a wire's free end and its Value field, across the symbol or along it (`form`).
// Each points the way its wire's free end goes, left: A9 puts the symbols there and leaves their turn open
// (A13's up and down are for pins not in a row); so the row is no taller than its parts and no symbol lies
// between them and their chip (the helper's reading for the lead).
void AddRowSymbol(const std::string& sheet, const std::string& owner, const std::string& pin,
                  const std::string& net, const PointNm at, const ValueForm form, Row& row)
{
    const Direction way = Direction::k_Left;
    const Box value = PowerValueBoxNm(net, at, way, form);
    row.footprint.boxes.push_back(FootBox{PowerBodyBoxNm(net, at, way), BoxKind::k_Power, net, {}});
    row.footprint.boxes.push_back(FootBox{value, BoxKind::k_Power, net, {}});
    DrawnItem power;
    power.kind = DrawnKind::k_PowerSymbol;
    power.sheet = sheet;
    power.owner = owner;
    power.pin = pin;
    power.text = net;
    power.aNm = at;
    power.direction = way;
    DrawnItem field = power;
    field.kind = DrawnKind::k_Field;
    field.pin = PowerFieldName(DrawnKind::k_PowerSymbol, pin);
    field.aNm = value.minNm;
    field.bNm = value.maxNm;
    row.items.push_back(std::move(power));
    row.items.push_back(std::move(field));
}

// The row of `parts` (decoupling parts of one rail), standing side by side, the up pin up: one wire through
// their upper stubs' ends and one through their lower ones, each one step past the first part's stub on the
// left, where its power symbol sits.
std::variant<Row, SchErrorInfo> MakeRow(const SheetInputs& inputs, const std::vector<const SmallPart*>& parts)
{
    Row row;
    std::int64_t rightNm = 0;
    std::vector<RowPart> drawn;
    for (const SmallPart* small : parts) {
        auto one = DrawRowPart(inputs, *small);
        if (auto* refusal = std::get_if<SchErrorInfo>(&one)) {
            return std::move(*refusal);
        }
        auto& part = std::get<RowPart>(one);
        const Box bounds = part.drawing.footprint.Bounds().value_or(Box{});
        const PointNm offset{RoundUpToGrid(rightNm - bounds.minNm.xNm), -part.upperEndNm.yNm};
        MovePart(part.drawing, offset);
        part.upperEndNm = Plus(part.upperEndNm, offset);
        part.lowerEndNm = Plus(part.lowerEndNm, offset);
        rightNm = part.drawing.footprint.Bounds().value_or(Box{}).maxNm.xNm + k_gridNm;
        row.footprint.Append(part.drawing.footprint);
        drawn.push_back(std::move(part));
    }
    // The lower wire runs through the lowest lower stub's end; a shorter part's stub is drawn on to it.
    std::int64_t lowerYNm = 0;
    for (const RowPart& part : drawn) {
        lowerYNm = std::max(lowerYNm, part.lowerEndNm.yNm);
    }
    const RowPart& first = drawn.front();
    for (const RowPart& part : drawn) {
        const PointNm end = part.lowerEndNm;
        if (end.yNm != lowerYNm) {
            row.items.push_back(WireItem(inputs.sheet, first.lowerNet, end, {end.xNm, lowerYNm}));
            AddWirePoints(row.footprint, first.lowerNet, end, {end.xNm, lowerYNm});
        }
    }
    const std::int64_t firstXNm = first.upperEndNm.xNm - k_gridNm;
    const std::int64_t lastXNm = drawn.back().upperEndNm.xNm;
    const PointNm upperStart{firstXNm, 0};
    const PointNm lowerStart{firstXNm, lowerYNm};
    row.items.push_back(WireItem(inputs.sheet, first.upperNet, upperStart, {lastXNm, 0}));
    row.items.push_back(WireItem(inputs.sheet, first.lowerNet, lowerStart, {lastXNm, lowerYNm}));
    AddWirePoints(row.footprint, first.upperNet, upperStart, {lastXNm, 0});
    AddWirePoints(row.footprint, first.lowerNet, lowerStart, {lastXNm, lowerYNm});
    const std::string& owner = parts.front()->refdes;
    // Both Values across their symbols (KiCad's look), unless the two would meet or lie over a part (names
    // longer than the row is high): then both run along their symbols.
    const Box upperAcross =
        PowerValueBoxNm(first.upperNet, upperStart, Direction::k_Left, ValueForm::k_Across);
    const Box lowerAcross =
        PowerValueBoxNm(first.lowerNet, lowerStart, Direction::k_Left, ValueForm::k_Across);
    const bool isAcrossFree = !Overlaps(upperAcross, lowerAcross) &&
                              std::ranges::none_of(row.footprint.boxes, [&](const FootBox& other) {
                                  return Overlaps(other.box, upperAcross) || Overlaps(other.box, lowerAcross);
                              });
    const ValueForm form = isAcrossFree ? ValueForm::k_Across : ValueForm::k_Along;
    AddRowSymbol(inputs.sheet, owner, first.upperPin, first.upperNet, upperStart, form, row);
    AddRowSymbol(inputs.sheet, owner, first.lowerPin, first.lowerNet, lowerStart, form, row);
    for (RowPart& part : drawn) {
        row.parts.push_back(std::move(part.drawing));
    }
    return row;
}

// The ranked sides of a home (A9): first those with no pin on a signal net (top, bottom, left, right), then
// the others, the fewest signal pins first, ties in that order.
std::vector<Direction> RankedSides(const SheetInputs& inputs, const PartDrawing& anchor)
{
    std::map<Direction, std::int32_t> signalPins;
    for (const PinPlace& pin : anchor.pins) {
        const auto net = std::ranges::find(inputs.roles->nets, pin.net, &RoleNet::name);
        if (pin.kind != PinKind::k_Stacked && net != inputs.roles->nets.end() &&
            net->kind == NetKind::k_Signal) {
            ++signalPins[pin.outward];
        }
    }
    std::vector<Direction> sides(k_sideOrder.begin(), k_sideOrder.end());
    std::ranges::stable_sort(
        sides, [&signalPins](const Direction a, const Direction b) { return signalPins[a] < signalPins[b]; });
    return sides;
}

// Where a row wants to be on `side`: k_railRowGapSteps outside the anchor's footprint, centred on its body.
PointNm WantedOn(const Direction side, const Box& anchorFootprint, const Box& anchorBody, const Box& row)
{
    const std::int64_t gapNm = k_railRowGapSteps * k_gridNm;
    const std::int64_t centreX = RoundDownToGrid(((anchorBody.minNm.xNm + anchorBody.maxNm.xNm) / 2) -
                                                 ((row.minNm.xNm + row.maxNm.xNm) / 2));
    const std::int64_t centreY = RoundUpToGrid(((anchorBody.minNm.yNm + anchorBody.maxNm.yNm) / 2) -
                                               ((row.minNm.yNm + row.maxNm.yNm) / 2));
    switch (side) {
    case Direction::k_Up:
        return {centreX, RoundDownToGrid(anchorFootprint.minNm.yNm - gapNm - row.maxNm.yNm)};
    case Direction::k_Down:
        return {centreX, RoundUpToGrid(anchorFootprint.maxNm.yNm + gapNm - row.minNm.yNm)};
    case Direction::k_Left:
        return {RoundDownToGrid(anchorFootprint.minNm.xNm - gapNm - row.maxNm.xNm), centreY};
    case Direction::k_Right:
        return {RoundUpToGrid(anchorFootprint.maxNm.xNm + gapNm - row.minNm.xNm), centreY};
    }
    return {};
}

// True when every part of `row`, at `offset`, keeps its pins' box within R4's range less 2 steps of the
// anchor's pins' box.
bool IsInRange(const Row& row, const PointNm offset, const Box& anchorPins)
{
    const std::int64_t limitNm = k_groupRangeNm - (2 * k_gridNm);
    return std::ranges::all_of(row.parts, [&](const PartDrawing& part) {
        const std::optional<Box> pins = UnionOf(part.pinsBoxes);
        return pins && GapNm(Moved(*pins, offset), anchorPins) <= limitNm;
    });
}

// Where a home's rows go: its ranked sides, its footprint's box, its body's box and its pins' box (R4's).
struct RowSite
{
    std::vector<Direction> sides;
    Box footprint;
    Box body;
    Box pins;
};

// A9, how wide: from parts[first] on, as many parts as keep every one within R4's range less 2 steps at the
// row's wanted place on `side` (at least one); the row and its wanted place.
std::variant<std::pair<Row, PointNm>, SchErrorInfo> WidestRow(const SheetInputs& inputs, const RowSite& site,
                                                              const Direction side,
                                                              const std::vector<const SmallPart*>& parts,
                                                              const std::size_t first)
{
    std::optional<std::pair<Row, PointNm>> taken;
    for (std::size_t count = 1; first + count <= parts.size(); ++count) {
        auto made = MakeRow(inputs, {parts.begin() + static_cast<std::ptrdiff_t>(first),
                                     parts.begin() + static_cast<std::ptrdiff_t>(first + count)});
        if (auto* refusal = std::get_if<SchErrorInfo>(&made)) {
            return std::move(*refusal);
        }
        auto& row = std::get<Row>(made);
        const PointNm at = WantedOn(side, site.footprint, site.body, row.footprint.Bounds().value_or(Box{}));
        if (count > 1 && !IsInRange(row, at, site.pins)) {
            break;
        }
        taken = std::pair{std::move(row), at};
    }
    if (!taken) { // never: a row of one part is always taken
        return InternalFault(std::format("no row was made from {}", parts[first]->refdes));
    }
    return *std::move(taken);
}

// A row of `rail` put at the free place nearest to `wanted` (PlaceNear decides), its parts and items into
// the block and its box into the block's rows. A row with no free place sends its parts to the loose row (D5,
// B586).
void PutRow(Row& row, const PointNm wanted, const std::string& rail, Block& block)
{
    const std::optional<PointNm> offset = PlaceNear(block.canvas, row.footprint, wanted);
    if (!offset) {
        for (const PartDrawing& part : row.parts) {
            block.loose.push_back(part.refdes);
        }
        return;
    }
    block.canvas.Add(row.footprint, *offset);
    const Box placed = Moved(row.footprint.Bounds().value_or(Box{}), *offset);
    const auto known = block.railRows.find(rail);
    block.railRows.insert_or_assign(rail,
                                    known == block.railRows.end() ? placed : Joined(known->second, placed));
    for (PartDrawing& part : row.parts) {
        MovePart(part, *offset);
        block.parts.push_back(part);
    }
    for (DrawnItem& item : row.items) {
        item.aNm = Plus(item.aNm, *offset);
        const bool hasEnd = item.kind == DrawnKind::k_Wire || item.kind == DrawnKind::k_Field;
        item.bNm = hasEnd ? Plus(item.bNm, *offset) : item.bNm;
        block.items.push_back(std::move(item));
    }
}

} // namespace

std::optional<SchErrorInfo> AddRailRows(const SheetInputs& inputs, const PartDrawing& anchor,
                                        const std::vector<const SmallPart*>& decoupling, Block& block)
{
    // One row for each rail and each pair of nets its parts join (up pin's net, other pin's net): a row's two
    // wires carry one net each, so a part to GND and one to AGND on one rail stand in two rows. By the rail's
    // name, then the two nets; parts in natural order.
    std::map<std::tuple<std::string, std::string, std::string>, std::vector<const SmallPart*>> rails;
    const auto netOf = [&inputs](const std::optional<PinRef>& pin) {
        const auto net = pin ? inputs.facts->netOf.find(*pin) : inputs.facts->netOf.end();
        return net == inputs.facts->netOf.end() ? std::string() : net->second;
    };
    for (const SmallPart* small : decoupling) {
        const std::string up = small->upPin ? small->upPin->pin : std::string();
        const std::string down = DownPin(inputs, *small, up);
        const std::optional<PinRef> downPin =
            down.empty() ? std::nullopt : std::optional(PinRef{small->refdes, down});
        rails[{netOf(small->attachPin), netOf(small->upPin), netOf(downPin)}].push_back(small);
    }
    const RowSite site{RankedSides(inputs, anchor), anchor.footprint.Bounds().value_or(Box{}),
                       UnionOf(anchor.bodyBoxes).value_or(Box{}), UnionOf(anchor.pinsBoxes).value_or(Box{})};
    std::size_t turn = 0;
    for (const auto& [rail, parts] : rails) {
        std::size_t first = 0;
        while (first < parts.size()) {
            const Direction side = site.sides[turn++ % site.sides.size()];
            auto made = WidestRow(inputs, site, side, parts, first);
            if (auto* refusal = std::get_if<SchErrorInfo>(&made)) {
                return std::move(*refusal);
            }
            auto& [row, wanted] = std::get<std::pair<Row, PointNm>>(made);
            first += row.parts.size();
            PutRow(row, wanted, std::get<0>(rail), block);
        }
    }
    return std::nullopt;
}

} // namespace perfboard::schematic::tidy_detail
