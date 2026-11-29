// One page of the readable drawing (M8b2-T6a-1, T2.9 A10 to A12, A17): the blocks placed on the page. See
// TidyPage.hpp; their order and the connectors' columns are in TidyBlockOrder.cpp.

#include "perfboard/schematic/TidyPage.hpp"

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/SchematicPage.hpp"
#include "perfboard/schematic/TidyBlockOrder.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

namespace perfboard::schematic::tidy_detail {

namespace {

// Part 1's sheet symbol (SchematicDrawing.hpp): 27.94 x 15.24 mm.
constexpr std::int64_t k_sheetSymbolWidthNm = 27'940'000;
constexpr std::int64_t k_sheetSymbolHeightNm = 15'240'000;

constexpr std::string_view k_addSheet = "add a sheet (AddSheet) and put some of this sheet's parts there";

// SHEET_FULL for the page: `what` says which case, `cure` what helps.
SchErrorInfo Full(const SheetInputs& inputs, const std::string& what,
                  const std::string_view cure = k_addSheet)
{
    return SchErrorInfo{std::string(draw_error_code::k_sheetFull),
                        std::format(R"(the page of sheet "{}" is full: {})", inputs.sheet, what),
                        std::string(cure)};
}

double Mm(const std::int64_t nm) noexcept
{
    return static_cast<double>(nm) / 1e6;
}

// A block bigger than the room it must stand in: no row or column of the page can hold it.
SchErrorInfo TooBig(const SheetInputs& inputs, const std::string& anchor, const Box& box,
                    const std::string& room)
{
    return Full(inputs,
                std::format("the block of {} ({:.2f} x {:.2f} mm) is bigger than {}", anchor,
                            Mm(box.maxNm.xNm - box.minNm.xNm), Mm(box.maxNm.yNm - box.minNm.yNm), room),
                "put some of this block's small parts on another sheet (AddSheet)");
}

// The two boxes meet, edges included, once `first` is grown by `gapNm` on every side (no sliver allowed).
bool MeetsWithin(const Box& first, const Box& second, const std::int64_t gapNm) noexcept
{
    return first.minNm.xNm - gapNm <= second.maxNm.xNm && second.minNm.xNm <= first.maxNm.xNm + gapNm &&
           first.minNm.yNm - gapNm <= second.maxNm.yNm && second.minNm.yNm <= first.maxNm.yNm + gapNm;
}

struct Placed
{
    Block block;
    Box box;
    PointNm offset;
};

// W3 (M8b2-T6a-2): each part's block by its place. The rows hold the chips in A11's order and come after the
// columns, and the loose row comes last, so counting the chips' blocks first and the others in the order they
// were placed gives the chips in A11's order, then the connectors' columns, then the loose row.
std::map<std::string, std::int32_t> PlacesOfBlocks(const std::vector<Placed>& placed)
{
    const auto isChip = [](const Placed& one) {
        return !one.block.anchor.empty() && !IsConnectorRef(one.block.anchor);
    };
    auto other = static_cast<std::int32_t>(std::ranges::count_if(placed, isChip));
    std::int32_t chip = 0;
    std::map<std::string, std::int32_t> places;
    for (const Placed& one : placed) {
        const std::int32_t place = isChip(one) ? chip++ : other++;
        for (const PartDrawing& part : one.block.parts) {
            places.emplace(part.refdes, place);
        }
    }
    return places;
}

Box BoxOf(const Block& block)
{
    return block.canvas.Bounds().value_or(Box{});
}

// A11.3 (the lead's rule, 2026-11-23): a block's offset is a whole number of grid steps that keeps its whole
// box at or inside an edge: against a left or top edge the smallest such offset, against a right edge the
// largest. Every width and height test is made on the box after the offset.
std::int64_t FromLowEdge(const std::int64_t boxMinNm, const std::int64_t edgeNm) noexcept
{
    return RoundUpToGrid(edgeNm - boxMinNm);
}
std::int64_t FromHighEdge(const std::int64_t boxMaxNm, const std::int64_t edgeNm) noexcept
{
    return RoundDownToGrid(edgeNm - boxMaxNm);
}

std::variant<Block, SchErrorInfo> Build(const SheetInputs& inputs, const BlockFacts& facts,
                                        const SymbolTurn turn)
{
    return BuildBlock(inputs, facts.anchor, turn, facts.members);
}

// One page's arrangement as it grows: the area's top below the sheet symbols, the columns' inner edges, and
// every block placed.
class PageArranger
{
public:
    // `area`: the drawing area of the page tried (SchematicPage.hpp).
    PageArranger(const SheetInputs& inputs, const PageArea& area)
        : m_inputs(&inputs), m_area{k_pageAreaMinNm, area.MaxNm()}, m_topNm(m_area.minNm.yNm),
          m_leftEdgeNm(m_area.minNm.xNm), m_rightEdgeNm(m_area.maxNm.xNm)
    {
    }

    [[nodiscard]] std::optional<SchErrorInfo> PlaceSheetSymbols(const std::vector<std::string>& names,
                                                                PageDrawing& page);
    [[nodiscard]] std::optional<SchErrorInfo> PlaceColumn(const Column& column, bool isLeft);
    [[nodiscard]] std::optional<SchErrorInfo> PlaceRows(const std::vector<const BlockFacts*>& order);
    [[nodiscard]] std::optional<SchErrorInfo> PlaceLooseRow(std::vector<std::string> loose,
                                                            PageDrawing& page);
    void Gather(PageDrawing& page);

private:
    const SheetInputs* m_inputs;
    Box m_area;
    std::int64_t m_topNm;
    std::int64_t m_leftEdgeNm;
    std::int64_t m_rightEdgeNm;
    std::vector<Placed> m_placed;
    std::vector<std::string> m_sentLoose; // D5: parts that found no place in their block
};

// The root page's sheet symbols first, in a row at the top left (A12), part 1's size.
std::optional<SchErrorInfo> PageArranger::PlaceSheetSymbols(const std::vector<std::string>& names,
                                                            PageDrawing& page)
{
    std::int64_t leftNm = m_area.minNm.xNm;
    for (const std::string& name : names) {
        const SheetPlacement placed{
            name, {leftNm, m_topNm}, {leftNm + k_sheetSymbolWidthNm, m_topNm + k_sheetSymbolHeightNm}};
        if (placed.maxNm.xNm > m_area.maxNm.xNm) {
            return Full(*m_inputs,
                        std::format(R"(the sheet symbols pass the page's right edge at sheet "{}")", name),
                        "use fewer sheets under this one");
        }
        page.sheetSymbols.push_back(placed);
        leftNm = placed.maxNm.xNm + (k_blockGapSteps * k_gridNm);
    }
    if (!names.empty()) {
        m_topNm += k_sheetSymbolHeightNm + (k_rowGapSteps * k_gridNm);
    }
    return std::nullopt;
}

// A11 point 2: a connector column against its edge, its blocks from the top down.
std::optional<SchErrorInfo> PageArranger::PlaceColumn(const Column& column, const bool isLeft)
{
    std::int64_t y = m_topNm;
    std::int64_t inner = isLeft ? m_area.minNm.xNm : m_area.maxNm.xNm; // the column's edge toward the page
    for (const auto& [connector, place] : column) {
        auto built = Build(*m_inputs, *connector, ConnectorTurn(*m_inputs, connector->anchor, isLeft));
        if (auto* refusal = std::get_if<SchErrorInfo>(&built)) {
            return std::move(*refusal);
        }
        auto& block = std::get<Block>(built);
        m_sentLoose.insert(m_sentLoose.end(), block.loose.begin(), block.loose.end());
        const Box box = BoxOf(block);
        const PointNm offset{isLeft ? FromLowEdge(box.minNm.xNm, m_area.minNm.xNm)
                                    : FromHighEdge(box.maxNm.xNm, m_area.maxNm.xNm),
                             FromLowEdge(box.minNm.yNm, y)};
        const Box moved = Moved(box, offset);
        if (moved.minNm.xNm < m_area.minNm.xNm || moved.maxNm.xNm > m_area.maxNm.xNm) {
            return TooBig(*m_inputs, connector->anchor, box, "the page's area across");
        }
        if (moved.maxNm.yNm > m_area.maxNm.yNm) {
            return Full(*m_inputs, std::format("the {} connector column passes the page's bottom at {}",
                                               isLeft ? "left" : "right", connector->anchor));
        }
        inner = isLeft ? std::max(inner, moved.maxNm.xNm) : std::min(inner, moved.minNm.xNm);
        y = moved.maxNm.yNm + (k_blockGapSteps * k_gridNm);
        m_placed.push_back(Placed{std::move(block), moved, offset});
    }
    if (!column.empty() && isLeft) {
        m_leftEdgeNm = inner + (k_blockGapSteps * k_gridNm);
    } else if (!column.empty()) {
        m_rightEdgeNm = inner - (k_blockGapSteps * k_gridNm);
    }
    return std::nullopt;
}

// A11 point 3: rows of blocks between the columns, left to right in the order; a block that would pass the
// right limit starts a new row under the tallest box of the row above.
std::optional<SchErrorInfo> PageArranger::PlaceRows(const std::vector<const BlockFacts*>& order)
{
    std::int64_t x = m_leftEdgeNm;
    std::int64_t rowTop = m_topNm;
    std::int64_t rowBottom = m_topNm;
    for (const BlockFacts* chip : order) {
        auto built = Build(*m_inputs, *chip, SymbolTurn{});
        if (auto* refusal = std::get_if<SchErrorInfo>(&built)) {
            return std::move(*refusal);
        }
        auto& block = std::get<Block>(built);
        m_sentLoose.insert(m_sentLoose.end(), block.loose.begin(), block.loose.end());
        const Box box = BoxOf(block);
        const auto offsetAt = [&box](const std::int64_t left, const std::int64_t top) {
            return PointNm{FromLowEdge(box.minNm.xNm, left), FromLowEdge(box.minNm.yNm, top)};
        };
        PointNm offset = offsetAt(x, rowTop);
        if (Moved(box, offset).maxNm.xNm > m_rightEdgeNm) {
            x = m_leftEdgeNm;
            rowTop = rowBottom + (k_rowGapSteps * k_gridNm);
            offset = offsetAt(x, rowTop);
        }
        const Box moved = Moved(box, offset);
        if (moved.maxNm.xNm > m_rightEdgeNm) {
            return TooBig(*m_inputs, chip->anchor, box,
                          std::format("the room between the connector columns ({:.2f} mm across)",
                                      Mm(m_rightEdgeNm - m_leftEdgeNm)));
        }
        if (Moved(box, offsetAt(m_leftEdgeNm, m_topNm)).maxNm.yNm > m_area.maxNm.yNm) {
            return TooBig(*m_inputs, chip->anchor, box, "the page's area from top to bottom");
        }
        if (moved.maxNm.yNm > m_area.maxNm.yNm) {
            return Full(*m_inputs, std::format("the rows of blocks pass the page's bottom at the block of {}",
                                               chip->anchor));
        }
        rowBottom = std::max(rowBottom, moved.maxNm.yNm);
        x = moved.maxNm.xNm + (k_blockGapSteps * k_gridNm);
        m_placed.push_back(Placed{std::move(block), moved, offset});
    }
    return std::nullopt;
}

// A12: the parts with no group, and those that found no place in their block (D5), in one row at the bottom
// of the page, clear of every block.
std::optional<SchErrorInfo> PageArranger::PlaceLooseRow(std::vector<std::string> loose, PageDrawing& page)
{
    loose.insert(loose.end(), m_sentLoose.begin(), m_sentLoose.end());
    if (loose.empty()) {
        return std::nullopt;
    }
    // Natural order; two references it holds equal ("R01", "R1") by their bytes.
    std::ranges::sort(loose, [](const std::string& a, const std::string& b) {
        return NaturalRefLess(a, b) || (!NaturalRefLess(b, a) && a < b);
    });
    auto built = BuildLooseRow(*m_inputs, loose);
    if (auto* refusal = std::get_if<SchErrorInfo>(&built)) {
        return std::move(*refusal);
    }
    auto& block = std::get<Block>(built);
    const Box box = BoxOf(block);
    const PointNm offset{FromLowEdge(box.minNm.xNm, m_area.minNm.xNm),
                         FromHighEdge(box.maxNm.yNm, m_area.maxNm.yNm)};
    const Box moved = Moved(box, offset);
    const std::int64_t gapNm = k_rowGapSteps * k_gridNm;
    const bool isClear =
        moved.maxNm.xNm <= m_area.maxNm.xNm && moved.minNm.yNm >= m_topNm &&
        std::ranges::none_of(m_placed,
                             [&](const Placed& other) { return MeetsWithin(moved, other.box, gapNm); }) &&
        std::ranges::none_of(page.sheetSymbols, [&](const SheetPlacement& symbol) {
            return MeetsWithin(moved, Box{symbol.minNm, symbol.maxNm}, gapNm);
        });
    if (!isClear) {
        return Full(
            *m_inputs,
            std::format("the loose row of {} parts (with no group, or with no place in their block) does not "
                        "fit under the blocks",
                        loose.size()));
    }
    page.looseParts = static_cast<std::int32_t>(loose.size());
    m_placed.push_back(Placed{std::move(block), moved, offset});
    return std::nullopt;
}

// Every placed block's parts, items and used lanes moved onto the page; the sheet symbols' items; the area
// used.
void PageArranger::Gather(PageDrawing& page)
{
    page.blockOf = PlacesOfBlocks(m_placed);
    std::optional<Box> used;
    for (const SheetPlacement& symbol : page.sheetSymbols) {
        used = used ? Joined(*used, Box{symbol.minNm, symbol.maxNm}) : Box{symbol.minNm, symbol.maxNm};
        DrawnItem item;
        item.kind = DrawnKind::k_SheetSymbol;
        item.owner = symbol.name;
        item.aNm = symbol.minNm;
        item.bNm = symbol.maxNm;
        page.items.push_back(std::move(item));
    }
    for (Placed& one : m_placed) {
        used = used ? Joined(*used, one.box) : one.box;
        page.blocks += one.block.anchor.empty() ? 0 : 1;
        page.partsOffLane += one.block.partsOffLane;
        for (PartDrawing& part : one.block.parts) {
            MovePart(part, one.offset);
            page.staggeredPairs += part.staggeredPairs;
            page.parts.push_back(std::move(part));
        }
        for (DrawnItem& item : one.block.items) {
            item.aNm = Plus(item.aNm, one.offset);
            const bool hasEnd = item.kind == DrawnKind::k_Wire || item.kind == DrawnKind::k_Title ||
                                item.kind == DrawnKind::k_Field;
            item.bNm = hasEnd ? Plus(item.bNm, one.offset) : item.bNm;
            page.items.push_back(std::move(item));
        }
        for (Lane& lane : one.block.lanes) {
            if (lane.lastSteps > 0) {
                lane.fromNm = Plus(lane.fromNm, one.offset);
                page.lanes.push_back(std::move(lane));
            }
        }
    }
    page.usedNm = used.value_or(Box{});
}

} // namespace

std::variant<PageDrawing, SchErrorInfo>
LayOutPage(const SheetInputs& inputs, const std::vector<std::string>& sheetNames, const PageArea& area)
{
    const std::vector<BlockFacts> facts = FactsOfBlocks(inputs);
    std::vector<const BlockFacts*> chips;
    std::vector<const BlockFacts*> connectors;
    for (const BlockFacts& block : facts) {
        (IsConnectorRef(block.anchor) ? connectors : chips).push_back(&block);
    }
    const std::vector<const BlockFacts*> order = OrderBlocks(chips);
    const auto [left, right] = ConnectorColumns(connectors, order);
    std::vector<std::string> loose;
    for (const SmallPart& small : inputs.roles->small) {
        if (small.home.empty()) {
            loose.push_back(small.refdes);
        }
    }
    PageDrawing page;
    PageArranger arranger(inputs, area);
    std::optional<SchErrorInfo> refusal = arranger.PlaceSheetSymbols(sheetNames, page);
    refusal = refusal ? refusal : arranger.PlaceColumn(left, true);
    refusal = refusal ? refusal : arranger.PlaceColumn(right, false);
    refusal = refusal ? refusal : arranger.PlaceRows(order);
    refusal = refusal ? refusal : arranger.PlaceLooseRow(std::move(loose), page);
    if (refusal) {
        return *std::move(refusal);
    }
    arranger.Gather(page);
    return page;
}

} // namespace perfboard::schematic::tidy_detail
