// TidySmallParts: one small part of a block placed (M8b2-T6a-1, T2.9 A8): on its attach pin's lane by its
// role (in line, or a tap's tee), a k_RailOther part beside the block's rail rows (M8b2-T6a-1b D5), else at
// the free place nearest to where its role wants it, every room kept; with no free place, to the loose row.
// Shared by the layout's files, used nowhere else (not API). Positions are the block's own (TidyBlocks.hpp).
#pragma once

#include "perfboard/schematic/TidyBlocks.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace perfboard::schematic::tidy_detail {

// How a small part meets its attach pin's lane.
struct LanePlan
{
    std::string facing;                          // the part's pin the lane wire reaches
    Direction facingOutward = Direction::k_Left; // the way that pin points
    std::int32_t stubSteps = 0; // 0: the wire ends on the pin (in line); k_stubSteps: a tap's stub
};

// D2: the side of `lane` for the field row of a part lying on it, its body spanning [lowNm, highNm] along it:
// the side whose neighbouring lane (of `lanes` that run the same way, the nearest on that side) has no part
// of the block in line within that span; above (left for a lane along y) on a tie, when both or neither are
// taken.
[[nodiscard]] Direction FieldRowSide(const std::vector<Lane>& lanes, const Lane& lane, std::int64_t lowNm,
                                     std::int64_t highNm);

// A small part's place on its attach pin's lane (A8), or its nearest free place with all its rooms.
class SmallPlacer
{
public:
    SmallPlacer(const SheetInputs& inputs, Block& block) : m_inputs(&inputs), m_block(&block) {}

    [[nodiscard]] std::optional<SchErrorInfo> Place(const SmallPart& small, const PartDrawing* attachOwner);

private:
    // The outcome of a try on the lane: true when placed, false when the lane has no place for it, or a
    // refusal.
    using LaneTry = std::variant<bool, SchErrorInfo>;

    [[nodiscard]] std::optional<LanePlan> PlanOf(const SmallPart& small, const Lane& lane) const;
    [[nodiscard]] Lane* LaneOf(const PinPlace& attach);
    [[nodiscard]] LaneTry PlaceOnLane(const SmallPart& small, Lane& lane, const LanePlan& plan,
                                      SymbolTurn turn, PointNm& wanted);
    [[nodiscard]] std::optional<SchErrorInfo> PlaceAnywhere(const SmallPart& small, SymbolTurn turn,
                                                            PointNm wanted);
    [[nodiscard]] std::optional<SchErrorInfo> PlaceBesideRows(const SmallPart& small, SymbolTurn turn);
    [[nodiscard]] std::optional<Box> PutNear(PartDrawing drawing, PointNm wanted);

    const SheetInputs* m_inputs;
    Block* m_block;
};

} // namespace perfboard::schematic::tidy_detail
