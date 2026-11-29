#include "perfboard/solvers/PlacementJob.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Regions.hpp"

#include <algorithm>
#include <optional>

namespace perfboard::solvers {

std::int64_t MoveBudget(const PlacementJob& job, const std::size_t movableParts) noexcept
{
    if (job.moves > 0) {
        return job.moves;
    }
    const auto movable = static_cast<std::int64_t>(movableParts);
    return movable > 0 ? std::max(k_minMoves, k_movesPerPart * movable) : 0;
}

std::vector<core::Nm> PartGaps(const PlacementJob& job, const std::size_t partCount)
{
    if (job.gapNm.GetValue() == 0 && job.partGaps.empty()) {
        return {};
    }
    std::vector<core::Nm> gaps(partCount, job.gapNm);
    for (const PartGap& own : job.partGaps) {
        PB_ASSERT_ALWAYS(own.part.value < partCount, "PartGaps: a gap names no part of the board");
        gaps[own.part.value] = own.gapNm;
    }
    return gaps;
}

Placement AsPlaced(const model::Board& board)
{
    Placement placement;
    placement.poses.reserve(board.PartCount());
    placement.sides.reserve(board.PartCount());
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        placement.poses.push_back(board.GetPose({p}));
        placement.sides.push_back(board.IsBottom({p}) ? 1 : 0);
    }
    return placement;
}

model::Box SearchArea(const model::Board& board)
{
    if (const std::optional<model::Box> outline = board.GetOutlineBox()) {
        return *outline;
    }
    std::optional<model::Box> area;
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        const model::Box box = model::CourtyardBox(board, {p});
        area = !area ? box
                     : model::Box{{std::min(area->min.x, box.min.x), std::min(area->min.y, box.min.y)},
                                  {std::max(area->max.x, box.max.x), std::max(area->max.y, box.max.y)}};
    }
    return area.value_or(model::Box{});
}

} // namespace perfboard::solvers
