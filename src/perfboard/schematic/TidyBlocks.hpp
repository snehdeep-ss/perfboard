// TidyBlocks: one block of the readable drawing, laid out alone (M8b2-T6a-1, T2.9 A8, A9, A14, A16): an
// anchor with its footprint, its rail rows, its small parts each at the free place nearest to where its role
// wants it (PlaceNear), its lane wires, and its title. Shared by the layout's files, used nowhere else (not
// API). Positions are the block's own, from the anchor's origin; the page moves the block as a whole.
#pragma once

#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/TidyParts.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::schematic::tidy_detail {

// What the layout of one sheet works from.
struct SheetInputs
{
    std::string sheet;
    const Design* design = nullptr;
    const NetFacts* facts = nullptr;
    const SheetRoles* roles = nullptr;
    std::map<std::string, const Part*> parts;         // the sheet's parts, by refdes
    std::map<std::string, SymbolGeometry> geometries; // by refdes
};

// A lane wire's rule (A14): from the attach pin's end along its lane to the last part placed on it.
struct Lane
{
    PinRef attach;
    std::string net;
    PointNm fromNm;
    Direction way = Direction::k_Left;
    std::int32_t roomSteps = 0; // the attach pin's room
    std::int32_t nextSteps = 0; // where the next part on the lane may want to be (its tee or pin end)
    std::int32_t lastSteps = 0; // the farthest point a part joined; 0: none yet
    bool isClosed = false;      // a series part ends the lane
    std::vector<PinRef> joined; // the pins rule-made wires join to the attach pin
    // D2: the span along the lane (low, high) of each part's body box placed in line on it.
    std::vector<std::pair<std::int64_t, std::int64_t>> inLineSpans;
};

struct Block
{
    std::string anchor;
    std::vector<PartDrawing> parts;
    std::vector<DrawnItem> items; // rail rows' wires and power symbols, the title
    std::vector<Lane> lanes;      // used lanes only
    Canvas canvas;
    std::int32_t partsOffLane = 0; // series, cluster and tap parts that found no place on their lane
    // D5 (A8, B586): the parts that found no place in the block; they stand in the page's loose row (A12).
    std::vector<std::string> loose;
    // D5 (A8, B588): by rail, the box of its rail rows and of the k_RailOther parts already beside them.
    std::map<std::string, Box> railRows;
};

// A part's footprint as one piece (its parts' footprints and the rule's own points and boxes), placed at the
// free place nearest to `wanted` on `canvas`: `wanted` itself, then every place in growing distance (x plus
// y, in steps; ties by y, then x) up to k_placeScanSteps. The offset found, or nullopt.
[[nodiscard]] std::optional<PointNm> PlaceNear(const Canvas& canvas, const Footprint& footprint,
                                               PointNm wanted);

// The block of `anchor` (turned by `anchorTurn`: a connector may be mirrored, A10) with its small parts
// `members` (their home is the anchor), in A8's order. A part that finds no place within k_placeScanSteps
// is left out and named in `loose` (D5). A refusal when a symbol can't be drawn (A4, A18).
[[nodiscard]] std::variant<Block, SchErrorInfo> BuildBlock(const SheetInputs& inputs,
                                                           const std::string& anchor, SymbolTurn anchorTurn,
                                                           const std::vector<const SmallPart*>& members);

// The loose row (A12): parts with no group, unturned, side by side in natural order, k_blockGapSteps apart.
[[nodiscard]] std::variant<Block, SchErrorInfo> BuildLooseRow(const SheetInputs& inputs,
                                                              const std::vector<std::string>& refdes);

// Shared by TidyBlocks.cpp and TidyRailRows.cpp. INTERNAL: a rule of the layout did not hold (our own bug),
// `what` said.
[[nodiscard]] SchErrorInfo InternalFault(const std::string& what);
[[nodiscard]] std::variant<PartDrawing, SchErrorInfo>
DrawOne(const SheetInputs& inputs, const std::string& refdes, SymbolTurn turn,
        const std::map<std::string, std::int32_t>& joined, std::optional<Direction> fieldRow);
// The fewest quarter turns (no mirror) that point `pin`'s outward way `toward`; nullopt when none does.
[[nodiscard]] std::optional<SymbolTurn> TurnPointing(const SymbolGeometry& geometry, const std::string& pin,
                                                     Direction toward);
// A9: the rail rows of the block's decoupling parts (`decoupling`, in natural order), each placed beside the
// anchor (`anchor`, placed at the block's origin) by PlaceNear; a row with no place sends its parts to the
// loose row (D5), a row placed is kept in `block.railRows`.
[[nodiscard]] std::optional<SchErrorInfo> AddRailRows(const SheetInputs& inputs, const PartDrawing& anchor,
                                                      const std::vector<const SmallPart*>& decoupling,
                                                      Block& block);
// A wire item of `net` on `sheet` from `a` to `b`.
[[nodiscard]] DrawnItem WireItem(const std::string& sheet, const std::string& net, PointNm a, PointNm b);
// R4's gap between two boxes: the x gap plus the y gap (0 when they overlap that way).
[[nodiscard]] std::int64_t GapNm(const Box& first, const Box& second) noexcept;

} // namespace perfboard::schematic::tidy_detail
