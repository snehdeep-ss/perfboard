// The step-by-step drawing's new parts placed on the live page (M8b2-T7, T2.11 T7 rules 2 to 4). See
// TidyStep.hpp.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/SchematicRelayout.hpp"
#include "perfboard/schematic/TidySmallParts.hpp"
#include "perfboard/schematic/TidyStep.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace perfboard::schematic::tidy_detail {

namespace {

// T2.11 rule 3: places are tried on a raster of 4 grid steps.
constexpr std::int64_t k_rasterNm = 4 * k_gridNm;
// Part 1's sheet symbol (SchematicDrawing.hpp), as the tidy layout draws it (TidyPage.cpp).
constexpr std::int64_t k_sheetSymbolWidthNm = 27'940'000;
constexpr std::int64_t k_sheetSymbolHeightNm = 15'240'000;

// How the raster's places are tried.
enum class Order : std::uint8_t {
    k_Nearest,      // in growing distance from a target, ties by y, then x (T2.11 rule 3)
    k_ReadingOrder, // top row first, each row from the left (rule 3: nothing to be near)
    k_BottomFirst,  // the bottom row first, each from the left, then the rows above (rule 4: no group)
};

PointNm CentreOf(const Box& box) noexcept
{
    return {box.minNm.xNm + ((box.maxNm.xNm - box.minNm.xNm) / 2),
            box.minNm.yNm + ((box.maxNm.yNm - box.minNm.yNm) / 2)};
}

SchErrorInfo Full(const SheetInputs& inputs, const std::string& what)
{
    return SchErrorInfo{std::string(draw_error_code::k_sheetFull),
                        std::format(R"(the page of sheet "{}" has no free place for {})", inputs.sheet, what),
                        "put the new parts on another sheet (AddSheet), or leave this change out. " +
                            RelayoutNote(inputs.sheet)};
}

// The offset that puts `footprint` at the first free place of the raster inside `area`, in `order` (the
// footprint's own middle measured against `target`), or nullopt.
std::optional<PointNm> FindPlace(const Canvas& canvas, const Footprint& footprint, const PageArea& area,
                                 const Order order, const PointNm target)
{
    const std::optional<Box> bounds = footprint.Bounds();
    if (!bounds) {
        return PointNm{};
    }
    const PointNm max = area.MaxNm();
    const std::int64_t firstX = RoundUpToGrid(k_pageAreaMinNm.xNm - bounds->minNm.xNm);
    const std::int64_t firstY = RoundUpToGrid(k_pageAreaMinNm.yNm - bounds->minNm.yNm);
    const PointNm middle = CentreOf(*bounds);
    std::vector<std::tuple<std::int64_t, std::int64_t, std::int64_t>> places; // (key, y, x) of each offset
    for (std::int64_t yNm = firstY; bounds->maxNm.yNm + yNm <= max.yNm; yNm += k_rasterNm) {
        for (std::int64_t xNm = firstX; bounds->maxNm.xNm + xNm <= max.xNm; xNm += k_rasterNm) {
            std::int64_t key = 0;
            switch (order) {
            case Order::k_Nearest:
                key = std::abs(middle.xNm + xNm - target.xNm) + std::abs(middle.yNm + yNm - target.yNm);
                break;
            case Order::k_ReadingOrder:
                break;
            case Order::k_BottomFirst:
                key = -yNm;
                break;
            }
            places.emplace_back(key, yNm, xNm);
        }
    }
    std::ranges::sort(places);
    for (const auto& [key, yNm, xNm] : places) {
        if (canvas.IsFree(footprint, PointNm{xNm, yNm})) {
            return PointNm{xNm, yNm};
        }
    }
    return std::nullopt;
}

// A block's whole footprint: its parts', its items' (rail rows, title) and its lanes'.
Footprint FootprintOf(const Block& block)
{
    Footprint footprint;
    for (const PartDrawing& part : block.parts) {
        footprint.Append(part.footprint);
        AddOpenPinLabels(part, footprint);
    }
    for (const DrawnItem& item : block.items) {
        AddItemFootprint(item, item.text, footprint);
    }
    for (const Lane& lane : block.lanes) {
        for (std::int32_t step = 1; step <= lane.lastSteps; ++step) {
            footprint.points.push_back(
                FootPoint{Step(lane.fromNm, lane.way, step * k_gridNm), lane.net, PointKind::k_Wire, {}});
        }
    }
    return footprint;
}

void MoveItem(DrawnItem& item, const PointNm by)
{
    item.aNm = Plus(item.aNm, by);
    if (item.kind == DrawnKind::k_Wire || item.kind == DrawnKind::k_Title ||
        item.kind == DrawnKind::k_Field || item.kind == DrawnKind::k_SheetSymbol) {
        item.bNm = Plus(item.bNm, by);
    }
}

// The signal nets of a part's pins (power nets and open pins aside).
std::set<std::string> SignalNetsOf(const SheetInputs& inputs, const std::string& refdes)
{
    std::set<std::string> nets;
    for (const Pin& pin : inputs.parts.at(refdes)->pins) {
        const auto net = inputs.facts->netOf.find(PinRef{refdes, pin.number});
        if (net != inputs.facts->netOf.end() && !inputs.facts->powerNets.contains(net->second) &&
            !inputs.facts->noConnects.contains(PinRef{refdes, pin.number})) {
            nets.insert(net->second);
        }
    }
    return nets;
}

// The block a drawn part counts in for rule 3: its home's, or its own.
std::string GroupOfPart(const SheetInputs& inputs, const std::string& refdes)
{
    const auto small = std::ranges::find(inputs.roles->small, refdes, &SmallPart::refdes);
    return small != inputs.roles->small.end() && !small->home.empty() ? small->home : refdes;
}

// T2.11 rule 3: the middle of the drawn blocks that share nets with `nets`, weighted by the nets shared
// (whole-number division); nullopt when none shares one.
std::optional<PointNm> TargetOf(const SheetInputs& inputs, const std::vector<PartDrawing>& drawn,
                                const std::set<std::string>& nets)
{
    std::map<std::string, Box> boxes;
    std::map<std::string, std::set<std::string>> shared;
    for (const PartDrawing& part : drawn) {
        const std::string group = GroupOfPart(inputs, part.refdes);
        for (const auto& [unit, box] : part.bodyBoxes) {
            const auto found = boxes.find(group);
            boxes.insert_or_assign(group, found == boxes.end() ? box : Joined(found->second, box));
        }
        for (const std::string& net : SignalNetsOf(inputs, part.refdes)) {
            if (nets.contains(net)) {
                shared[group].insert(net);
            }
        }
    }
    std::int64_t weight = 0;
    PointNm sum{};
    for (const auto& [group, groupNets] : shared) {
        const auto count = static_cast<std::int64_t>(groupNets.size());
        const PointNm centre = CentreOf(boxes.at(group));
        sum = PointNm{sum.xNm + (centre.xNm * count), sum.yNm + (centre.yNm * count)};
        weight += count;
    }
    if (weight == 0) {
        return std::nullopt;
    }
    return PointNm{sum.xNm / weight, sum.yNm / weight};
}

// The live page as one block: its canvas, every part drawn on it, its lanes.
class LivePlacer
{
public:
    LivePlacer(const SheetInputs& inputs, const StepInputs& step, const LivePage& page, const PageArea& area)
        : m_inputs(&inputs), m_step(&step), m_area(&area)
    {
        m_live.canvas = CanvasOf(page, area);
        m_live.parts = page.oldParts;
        m_live.lanes = page.lanes;
    }

    [[nodiscard]] std::optional<SchErrorInfo> PlaceSheetSymbols(const std::vector<std::string>& names);
    [[nodiscard]] std::optional<SchErrorInfo> PlaceBlocks();
    [[nodiscard]] std::optional<SchErrorInfo> PlaceSmallParts();
    [[nodiscard]] std::optional<SchErrorInfo> PlaceLeftOver();
    [[nodiscard]] NewParts Gather();

private:
    [[nodiscard]] bool IsNew(const std::string& refdes) const { return m_step->newParts.contains(refdes); }
    [[nodiscard]] const PartDrawing* Drawn(const std::string& refdes) const;
    [[nodiscard]] std::optional<SchErrorInfo> PlaceAlone(const std::string& refdes, Order order,
                                                         PointNm target);

    const SheetInputs* m_inputs;
    const StepInputs* m_step;
    const PageArea* m_area;
    Block m_live;
    std::vector<DrawnItem> m_items;       // new blocks' own items, new sheet symbols
    std::vector<SheetPlacement> m_sheets; // new sheet symbols
    std::vector<std::string> m_leftOver;  // new parts with a group that found no place by A8
};

const PartDrawing* LivePlacer::Drawn(const std::string& refdes) const
{
    const auto found = std::ranges::find(m_live.parts, refdes, &PartDrawing::refdes);
    return found == m_live.parts.end() ? nullptr : &*found;
}

std::optional<SchErrorInfo> LivePlacer::PlaceSheetSymbols(const std::vector<std::string>& names)
{
    for (const std::string& name : names) {
        Footprint footprint;
        const Box box{{0, 0}, {k_sheetSymbolWidthNm, k_sheetSymbolHeightNm}};
        footprint.boxes.push_back(FootBox{box, BoxKind::k_Sheet, {}, {}});
        const std::optional<PointNm> offset =
            FindPlace(m_live.canvas, footprint, *m_area, Order::k_ReadingOrder, {});
        if (!offset) {
            return Full(*m_inputs, std::format(R"(the symbol of sheet "{}")", name));
        }
        m_live.canvas.Add(footprint, *offset);
        const SheetPlacement placed{name, *offset, Plus(box.maxNm, *offset)};
        DrawnItem item;
        item.kind = DrawnKind::k_SheetSymbol;
        item.owner = name;
        item.aNm = placed.minNm;
        item.bNm = placed.maxNm;
        m_items.push_back(std::move(item));
        m_sheets.push_back(placed);
    }
    return std::nullopt;
}

// T2.11 rule 3: each new anchor with the new small parts whose home it is, as a block (A8), at the free place
// nearest to the blocks it shares nets with.
std::optional<SchErrorInfo> LivePlacer::PlaceBlocks()
{
    for (const std::string& anchor : m_inputs->roles->anchors) {
        if (!IsNew(anchor)) {
            continue;
        }
        std::vector<const SmallPart*> members;
        for (const SmallPart& small : m_inputs->roles->small) {
            if (small.home == anchor && IsNew(small.refdes)) {
                members.push_back(&small);
            }
        }
        auto built = BuildBlock(*m_inputs, anchor, SymbolTurn{}, members);
        if (auto* refusal = std::get_if<SchErrorInfo>(&built)) {
            return std::move(*refusal);
        }
        auto& block = std::get<Block>(built);
        std::set<std::string> nets;
        for (const PartDrawing& part : block.parts) {
            const std::set<std::string> own = SignalNetsOf(*m_inputs, part.refdes);
            nets.insert(own.begin(), own.end());
        }
        const std::optional<PointNm> target = TargetOf(*m_inputs, m_live.parts, nets);
        const Footprint footprint = FootprintOf(block);
        const std::optional<PointNm> offset =
            FindPlace(m_live.canvas, footprint, *m_area, target ? Order::k_Nearest : Order::k_ReadingOrder,
                      target.value_or(PointNm{}));
        if (!offset) {
            return Full(*m_inputs, std::format("the block of {}", anchor));
        }
        m_live.canvas.Add(footprint, *offset);
        for (PartDrawing& part : block.parts) {
            MovePart(part, *offset);
            m_live.parts.push_back(std::move(part));
        }
        for (DrawnItem& item : block.items) {
            MoveItem(item, *offset);
            m_items.push_back(std::move(item));
        }
        for (Lane& lane : block.lanes) {
            lane.fromNm = Plus(lane.fromNm, *offset);
            m_live.lanes.push_back(std::move(lane));
        }
        m_leftOver.insert(m_leftOver.end(), block.loose.begin(), block.loose.end());
    }
    return std::nullopt;
}

// T2.11 rule 4: each new small part whose home was drawn before, alone by A8 at its home (on its attach pin's
// lane where the lane to it is free, else PlaceNear at its wanted place).
std::optional<SchErrorInfo> LivePlacer::PlaceSmallParts()
{
    SmallPlacer placer(*m_inputs, m_live);
    for (const SmallPart& small : m_inputs->roles->small) {
        if (!IsNew(small.refdes) || small.home.empty() || IsNew(small.home) || Drawn(small.home) == nullptr) {
            continue;
        }
        const PartDrawing* mate = small.mate.empty() ? nullptr : Drawn(small.mate);
        const PartDrawing owner = mate != nullptr ? *mate : *Drawn(small.home); // a copy: Place adds parts
        if (auto refusal = placer.Place(small, &owner)) {
            return refusal;
        }
        if (const auto loose = std::ranges::find(m_live.loose, small.refdes); loose != m_live.loose.end()) {
            m_live.loose.erase(loose);
            m_leftOver.push_back(small.refdes);
        }
    }
    return std::nullopt;
}

// A new part drawn alone (unturned, or its up pin up) at the first free place of the raster in `order`.
std::optional<SchErrorInfo> LivePlacer::PlaceAlone(const std::string& refdes, const Order order,
                                                   const PointNm target)
{
    const auto small = std::ranges::find(m_inputs->roles->small, refdes, &SmallPart::refdes);
    const std::optional<PinRef> up = small == m_inputs->roles->small.end() ? std::nullopt : small->upPin;
    std::optional<SymbolTurn> turn;
    if (up.has_value()) {
        turn = TurnPointing(m_inputs->geometries.at(refdes), up->pin, Direction::k_Up);
    }
    auto drawn = DrawOne(*m_inputs, refdes, turn.value_or(SymbolTurn{}), {}, std::nullopt);
    if (auto* refusal = std::get_if<SchErrorInfo>(&drawn)) {
        return std::move(*refusal);
    }
    auto& drawing = std::get<PartDrawing>(drawn);
    Footprint footprint = drawing.footprint;
    AddOpenPinLabels(drawing, footprint);
    const std::optional<PointNm> offset = FindPlace(m_live.canvas, footprint, *m_area, order, target);
    if (!offset) {
        return Full(*m_inputs, refdes);
    }
    m_live.canvas.Add(footprint, *offset);
    MovePart(drawing, *offset);
    m_live.parts.push_back(std::move(drawing));
    return std::nullopt;
}

// The new parts with a group that found no place by A8 (the nearest free place to their home, rule 4), then
// those with no group (the bottom row first, then anywhere: rule 4), in natural order.
std::optional<SchErrorInfo> LivePlacer::PlaceLeftOver()
{
    std::ranges::sort(m_leftOver,
                      [](const std::string& a, const std::string& b) { return NaturalRefLess(a, b); });
    for (const std::string& refdes : m_leftOver) {
        const auto small = std::ranges::find(m_inputs->roles->small, refdes, &SmallPart::refdes);
        const PartDrawing* home = small == m_inputs->roles->small.end() ? nullptr : Drawn(small->home);
        std::optional<Box> near;
        for (const auto& [unit, box] : home == nullptr ? std::map<std::int32_t, Box>{} : home->bodyBoxes) {
            near = near.has_value() ? Joined(near.value(), box) : box;
        }
        const Order order = near.has_value() ? Order::k_Nearest : Order::k_BottomFirst;
        if (auto refusal = PlaceAlone(refdes, order, near.has_value() ? CentreOf(near.value()) : PointNm{})) {
            return refusal;
        }
    }
    for (const auto& [refdes, part] : m_inputs->parts) {
        if (IsNew(refdes) && Drawn(refdes) == nullptr) {
            if (auto refusal = PlaceAlone(refdes, Order::k_BottomFirst, {})) {
                return refusal;
            }
        }
    }
    return std::nullopt;
}

NewParts LivePlacer::Gather()
{
    NewParts placed;
    for (PartDrawing& part : m_live.parts) {
        if (IsNew(part.refdes)) {
            placed.parts.push_back(std::move(part));
        }
    }
    for (Lane& lane : m_live.lanes) {
        if (lane.lastSteps > 0) {
            placed.lanes.push_back(std::move(lane));
        }
    }
    placed.items = std::move(m_items);
    placed.sheetSymbols = std::move(m_sheets);
    return placed;
}

} // namespace

std::variant<NewParts, SchErrorInfo> PlaceNewParts(const SheetInputs& inputs, const StepInputs& step,
                                                   const LivePage& page, const PageArea& area,
                                                   const std::vector<std::string>& newSheets)
{
    LivePlacer placer(inputs, step, page, area);
    std::optional<SchErrorInfo> refusal = placer.PlaceSheetSymbols(newSheets);
    refusal = refusal ? refusal : placer.PlaceBlocks();
    refusal = refusal ? refusal : placer.PlaceSmallParts();
    refusal = refusal ? refusal : placer.PlaceLeftOver();
    if (refusal) {
        return *std::move(refusal);
    }
    return placer.Gather();
}

} // namespace perfboard::schematic::tidy_detail
