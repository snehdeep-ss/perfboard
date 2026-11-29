#include "perfboard/analysis/EstimatedOverlaps.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Overlap.hpp"
#include "perfboard/model/Regions.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <vector>

namespace perfboard::analysis {

bool IsLeftOutOfEstimatedOverlaps(const model::Board& board, const model::PartIndex part) noexcept
{
    if (!board.IsCourtyardEstimated(part)) {
        return false;
    }
    const std::uint32_t pads = board.GetPadCount(part);
    return pads == 0 ||
           (pads == 1 && board.GetHoleCount(part) == 1 && board.IsHolePlated(board.GetFirstHole(part)));
}

std::vector<EstimatedOverlap> FindEstimatedOverlaps(const model::Board& board,
                                                    const std::span<const model::PartIndex> scope)
{
    const std::size_t count = board.PartCount();
    std::vector<bool> isInScope(count, scope.empty());
    for (const model::PartIndex part : scope) {
        PB_PRECONDITION(part.value < count, "FindEstimatedOverlaps: a scope part the board doesn't have");
        isInScope[part.value] = true;
    }
    std::vector<model::Box> boxes;
    boxes.reserve(count);
    for (std::uint32_t part = 0; part < count; ++part) {
        boxes.push_back(model::CourtyardBox(board, model::PartIndex{part}));
    }
    std::vector<EstimatedOverlap> overlaps;
    // Each pair once: from its estimated part, or from the lower one when both are estimated. Few parts have
    // no courtyard, so this looks at (estimated parts) x (all parts) pairs, not every pair.
    for (std::uint32_t estimated = 0; estimated < count; ++estimated) {
        if (!board.IsCourtyardEstimated(model::PartIndex{estimated}) ||
            IsLeftOutOfEstimatedOverlaps(board, model::PartIndex{estimated})) {
            continue;
        }
        for (std::uint32_t other = 0; other < count; ++other) {
            const bool isOtherEstimated = board.IsCourtyardEstimated(model::PartIndex{other});
            if (other == estimated || (isOtherEstimated && other < estimated) ||
                IsLeftOutOfEstimatedOverlaps(board, model::PartIndex{other}) ||
                (!isInScope[estimated] && !isInScope[other]) ||
                board.IsBottom(model::PartIndex{estimated}) != board.IsBottom(model::PartIndex{other})) {
                continue;
            }
            const model::Box& a = boxes[estimated];
            const model::Box& b = boxes[other];
            const std::int64_t areaNm2 = model::OverlapAreaNm2(a, b);
            if (areaNm2 == 0) {
                continue;
            }
            overlaps.push_back({.first = model::PartIndex{std::min(estimated, other)},
                                .second = model::PartIndex{std::max(estimated, other)},
                                .shared = {{std::max(a.min.x, b.min.x), std::max(a.min.y, b.min.y)},
                                           {std::min(a.max.x, b.max.x), std::min(a.max.y, b.max.y)}},
                                .areaNm2 = areaNm2});
        }
    }
    std::ranges::sort(overlaps, [](const EstimatedOverlap& x, const EstimatedOverlap& y) {
        return std::tie(x.first.value, x.second.value) < std::tie(y.first.value, y.second.value);
    });
    return overlaps;
}

} // namespace perfboard::analysis
