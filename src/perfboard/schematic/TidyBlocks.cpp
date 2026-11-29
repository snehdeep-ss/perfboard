// One block of the readable drawing, laid out alone (M8b2-T6a-1, T2.9 A8, A14, A16). See TidyBlocks.hpp; the
// rail rows (A9) are in TidyRailRows.cpp, one small part's place (A8) in TidySmallParts.cpp.

#include "perfboard/schematic/TidyBlocks.hpp"

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidySmallParts.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <tuple>
#include <utility>

namespace perfboard::schematic::tidy_detail {

namespace {

// A8's order round the anchor: the side of the attach pin, from the top-left corner clockwise (top left to
// right, right top to bottom, bottom right to left, left bottom to top), then the place along it.
std::pair<std::int32_t, std::int64_t> OutlineKey(const PinPlace& pin)
{
    switch (pin.outward) {
    case Direction::k_Up:
        return {0, pin.atNm.xNm};
    case Direction::k_Right:
        return {1, pin.atNm.yNm};
    case Direction::k_Down:
        return {2, -pin.atNm.xNm};
    case Direction::k_Left:
        return {3, -pin.atNm.yNm};
    }
    return {4, 0};
}

// A block's small parts in three lists: those for its rail rows (A9), those on the anchor, those behind a
// small part. A row's nets are power nets by the drawing's one rule (NetFacts::powerNets), the rule that
// gives a pin its power symbol; a decoupling part on a net that rule does not call power goes the general
// way.
struct Members
{
    std::vector<const SmallPart*> decoupling;
    std::vector<const SmallPart*> onAnchor;
    std::vector<const SmallPart*> behind;
};
Members SplitMembers(const SheetInputs& inputs, const std::vector<const SmallPart*>& members)
{
    const auto isOnPowerNets = [&inputs](const SmallPart& small) {
        return std::ranges::all_of(inputs.parts.at(small.refdes)->pins, [&](const Pin& pin) {
            const auto net = inputs.facts->netOf.find(PinRef{small.refdes, pin.number});
            return net != inputs.facts->netOf.end() && inputs.facts->powerNets.contains(net->second);
        });
    };
    Members split;
    for (const SmallPart* small : members) {
        if (small->role == PartRole::k_Decoupling && isOnPowerNets(*small)) {
            split.decoupling.push_back(small);
        } else if (small->rule == GroupRule::k_BehindSmall) {
            split.behind.push_back(small);
        } else {
            split.onAnchor.push_back(small);
        }
    }
    return split;
}

// A16: the anchor's reference and value over the block's top-left corner.
void AddTitle(const SheetInputs& inputs, Block& block)
{
    const std::optional<Box> bounds = block.canvas.Bounds();
    if (!bounds || IsConnectorRef(block.anchor)) {
        return;
    }
    const Part& anchor = *inputs.parts.at(block.anchor);
    const std::string text = anchor.value.empty() ? anchor.refdes : anchor.refdes + " " + anchor.value;
    const std::int64_t lengthNm = TextBoxLengthNm(text);
    const PointNm centre{bounds->minNm.xNm + ((lengthNm + 1) / 2),
                         bounds->minNm.yNm - (k_fieldGapSteps * k_gridNm) - ((k_fieldHeightNm + 1) / 2)};
    const Box box = TextBoxNm(text, centre);
    Footprint footprint;
    footprint.boxes.push_back(FootBox{box, BoxKind::k_Text, {}, {}});
    block.canvas.Add(footprint, {});
    DrawnItem title;
    title.kind = DrawnKind::k_Title;
    title.sheet = inputs.sheet;
    title.owner = block.anchor;
    title.text = text;
    title.aNm = box.minNm;
    title.bNm = box.maxNm;
    block.items.push_back(std::move(title));
}

} // namespace

SchErrorInfo InternalFault(const std::string& what)
{
    return SchErrorInfo{std::string(draw_error_code::k_internal),
                        std::format("the readable drawing broke its own rules: {}", what),
                        "this is the engine's fault: report it with the design"};
}

std::variant<PartDrawing, SchErrorInfo> DrawOne(const SheetInputs& inputs, const std::string& refdes,
                                                const SymbolTurn turn,
                                                const std::map<std::string, std::int32_t>& joined,
                                                const std::optional<Direction> fieldRow)
{
    return DrawPartAlone(*inputs.facts, *inputs.parts.at(refdes), inputs.geometries.at(refdes), turn, joined,
                         fieldRow);
}

std::optional<SymbolTurn> TurnPointing(const SymbolGeometry& geometry, const std::string& pin,
                                       const Direction toward)
{
    const std::int32_t unit =
        geometry.GetEndConst(pin).unit == 0 ? geometry.units.front() : geometry.GetEndConst(pin).unit;
    for (std::int32_t quarters = 0; quarters < 4; ++quarters) {
        const SymbolTurn turn{quarters, false};
        for (const TurnedPin& turned : PinsOfUnit(geometry, unit, turn)) {
            if (turned.end->number == pin && turned.outward == toward) {
                return turn;
            }
        }
    }
    return std::nullopt;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a sheet and a net name, then two ends, named at
// calls.
DrawnItem WireItem(const std::string& sheet, const std::string& net, const PointNm a, const PointNm b)
{
    DrawnItem wire;
    wire.kind = DrawnKind::k_Wire;
    wire.sheet = sheet;
    wire.text = net;
    wire.aNm = a;
    wire.bNm = b;
    return wire;
}

std::int64_t GapNm(const Box& first, const Box& second) noexcept
{
    const auto gapX =
        std::max<std::int64_t>({0, first.minNm.xNm - second.maxNm.xNm, second.minNm.xNm - first.maxNm.xNm});
    const auto gapY =
        std::max<std::int64_t>({0, first.minNm.yNm - second.maxNm.yNm, second.minNm.yNm - first.maxNm.yNm});
    return gapX + gapY;
}

std::optional<PointNm> PlaceNear(const Canvas& canvas, const Footprint& footprint, const PointNm wanted)
{
    for (std::int64_t distance = 0; distance <= k_placeScanSteps; ++distance) {
        for (std::int64_t dy = -distance; dy <= distance; ++dy) {
            const std::int64_t dx = distance - std::abs(dy);
            for (const std::int64_t sx : {-dx, dx}) {
                const PointNm offset{wanted.xNm + (sx * k_gridNm), wanted.yNm + (dy * k_gridNm)};
                if (canvas.IsFree(footprint, offset)) {
                    return offset;
                }
                if (dx == 0) {
                    break;
                }
            }
        }
    }
    return std::nullopt;
}

std::variant<Block, SchErrorInfo> BuildBlock(const SheetInputs& inputs, const std::string& anchor,
                                             const SymbolTurn anchorTurn,
                                             const std::vector<const SmallPart*>& members)
{
    Block block;
    block.anchor = anchor;
    auto drawn = DrawOne(inputs, anchor, anchorTurn, {}, std::nullopt);
    if (auto* refusal = std::get_if<SchErrorInfo>(&drawn)) {
        return std::move(*refusal);
    }
    block.canvas.Add(std::get<PartDrawing>(drawn).footprint, {});
    block.parts.push_back(std::get<PartDrawing>(std::move(drawn)));
    auto [decoupling, onAnchor, behind] = SplitMembers(inputs, members);
    if (auto refusal = AddRailRows(inputs, block.parts.front(), decoupling, block)) {
        return *std::move(refusal);
    }
    // A8's order: by where the attach pin sits round the anchor, then natural reference; taps first on a
    // lane.
    const PartDrawing anchorDrawing = block.parts.front();
    const auto key = [&anchorDrawing](const SmallPart* small) {
        const PinPlace* attach = small->attachPin ? LeaderOf(anchorDrawing, small->attachPin->pin) : nullptr;
        const auto outline =
            attach != nullptr ? OutlineKey(*attach) : std::pair<std::int32_t, std::int64_t>{4, 0};
        return std::make_tuple(outline, small->role != PartRole::k_Tap);
    };
    std::ranges::stable_sort(onAnchor, [&key](const SmallPart* a, const SmallPart* b) {
        const auto first = key(a);
        const auto second = key(b);
        return first != second ? first < second : NaturalRefLess(a->refdes, b->refdes);
    });
    SmallPlacer placer(inputs, block);
    for (const SmallPart* small : onAnchor) {
        if (auto refusal = placer.Place(*small, &anchorDrawing)) {
            return *std::move(refusal);
        }
    }
    // Parts behind a small part: on the lane of their mate's pin, in natural order.
    for (const SmallPart* small : behind) {
        const auto mate = std::ranges::find(block.parts, small->mate, &PartDrawing::refdes);
        const PartDrawing mateDrawing = mate == block.parts.end() ? PartDrawing{} : *mate;
        if (auto refusal = placer.Place(*small, mate == block.parts.end() ? nullptr : &mateDrawing)) {
            return *std::move(refusal);
        }
    }
    AddTitle(inputs, block);
    return block;
}

std::variant<Block, SchErrorInfo> BuildLooseRow(const SheetInputs& inputs,
                                                const std::vector<std::string>& refdes)
{
    Block block;
    std::int64_t leftNm = 0;
    for (const std::string& part : refdes) {
        auto drawn = DrawOne(inputs, part, SymbolTurn{}, {}, std::nullopt);
        if (auto* refusal = std::get_if<SchErrorInfo>(&drawn)) {
            return std::move(*refusal);
        }
        auto& drawing = std::get<PartDrawing>(drawn);
        const Box bounds = drawing.footprint.Bounds().value_or(Box{});
        PointNm offset{RoundUpToGrid(leftNm - bounds.minNm.xNm), RoundUpToGrid(-bounds.minNm.yNm)};
        while (!block.canvas.IsFree(drawing.footprint, offset)) {
            offset.xNm += k_gridNm;
        }
        block.canvas.Add(drawing.footprint, offset);
        MovePart(drawing, offset);
        leftNm = drawing.footprint.Bounds().value_or(Box{}).maxNm.xNm + (k_blockGapSteps * k_gridNm);
        block.parts.push_back(std::move(drawing));
    }
    return block;
}

} // namespace perfboard::schematic::tidy_detail
