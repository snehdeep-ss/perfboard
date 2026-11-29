// TidyPage: one page of the readable drawing (M8b2-T6a-1, T2.9 A10 to A12, A17): its blocks in A11's order,
// connectors in columns at the page's edges, rows of blocks between them, the loose row at the bottom, the
// sheet symbols on the root page. Shared by the layout's files, used nowhere else (not API). Positions are on
// the page.
#pragma once

#include "perfboard/schematic/SchematicPage.hpp"
#include "perfboard/schematic/TidyBlocks.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace perfboard::schematic::tidy_detail {

struct PageDrawing
{
    std::vector<PartDrawing> parts;
    std::vector<DrawnItem> items; // the blocks' own items (rail rows, titles) and the sheet symbols
    std::vector<Lane> lanes;      // the lanes rule-made wires run on
    std::vector<SheetPlacement> sheetSymbols;
    std::int32_t staggeredPairs = 0;
    std::int32_t partsOffLane = 0;
    std::int32_t looseParts = 0;
    std::int32_t blocks = 0;
    Box usedNm;
    // Each part's block by its place (M8b2-T6a-2, W3's order): the chips' blocks in A11's order (0 and up),
    // then the connectors' blocks as their columns stand (the left one from the top, then the right one),
    // then the loose row (A12), one place for all its parts.
    std::map<std::string, std::int32_t> blockOf;
};

// The page of `inputs.sheet` laid out anew inside `area` (one page's drawing area, SchematicPage.hpp; the
// caller tries A3, then A2, then A1: Q103 a). `sheetNames`: on the root page, the sheets whose symbols stand
// in a row at its top left (empty on any other page). A refusal: SHEET_FULL (the rows of blocks, a connector
// column or the loose row do not fit the area, or a block is bigger than it), or a symbol's own (A4, A18).
[[nodiscard]] std::variant<PageDrawing, SchErrorInfo>
LayOutPage(const SheetInputs& inputs, const std::vector<std::string>& sheetNames, const PageArea& area);

// One piece of a net as the layout draws it (A14, A15): the pins a rule-made wire joins (a lane's attach pin
// and the pins the lane reaches; stacked pins with their leader), or one lone pin.
struct DrawnPiece
{
    // The pins that can carry a label or that a rule-made wire joins (k_Room, k_Joined), in the page's order
    // (by part as placed, then by the part's own order of pins).
    std::vector<const PinPlace*> pins;
    const Lane* lane = nullptr; // the lane whose attach pin is in the piece; nullptr: none
};

// Every net's pieces on the page, by net (power nets have none: they are drawn with symbols, never labels or
// wires). A refusal (INTERNAL) only when a lane has no pin at its start: our own bug.
using PagePieces = std::map<std::string, std::vector<DrawnPiece>>;
[[nodiscard]] std::variant<PagePieces, SchErrorInfo> PiecesOfPage(const SheetInputs& inputs,
                                                                  const PageDrawing& page);

// A15's label of a pin: local or global as the pin's net needs, its point `at`, its text running outward.
[[nodiscard]] DrawnItem LabelItem(const SheetInputs& inputs, const PinPlace& pin, PointNm at);

// A15: where the labelled form puts a piece's label: on the lane at its attach pin, else on the stub's end of
// its first pin that can carry one (nullopt: none can). The pin it names, and the stub that pin needs (none
// for a lane's attach pin, whose lane wire is there).
struct LabelPlace
{
    const PinPlace* pin = nullptr;
    PointNm atNm;
    bool needsStub = false;
};
[[nodiscard]] std::optional<LabelPlace> LabelledFormOf(const DrawnPiece& piece);

// A14 and A15: every item of the page laid out: the parts' own items, the lane wires, each pin's label (or
// none) and the stub it sits on, every net's wires in KiCad's form (CanonicalWires) with their junctions.
// Power symbols and PWR_FLAGs have no reference yet (LayoutSheets numbers them). This is the labelled form:
// one label on every piece of a net (`pieces`, PiecesOfPage's), which the wiring starts from
// (TidyWiring.hpp).
[[nodiscard]] std::vector<DrawnItem> FinishItems(const SheetInputs& inputs, const PageDrawing& page,
                                                 const PagePieces& pieces);

} // namespace perfboard::schematic::tidy_detail
