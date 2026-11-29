#include "perfboard/solvers/Starts.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Regions.hpp"
#include "perfboard/solvers/Annealer.hpp"
#include "perfboard/solvers/Random.hpp"

#include <algorithm>
#include <vector>

namespace perfboard::solvers {

namespace {

std::int64_t WidthOf(const model::Box& box) noexcept
{
    return (box.max.x - box.min.x).GetValue();
}

std::int64_t HeightOf(const model::Box& box) noexcept
{
    return (box.max.y - box.min.y).GetValue();
}

} // namespace

Placement Heap(const model::Board& board, const std::span<const std::uint32_t> parts)
{
    Placement placement = AsPlaced(board);
    std::vector<model::Box> boxes(board.PartCount());
    std::int64_t widestNm = 0;
    for (const std::uint32_t p : parts) {
        PB_PRECONDITION(p < board.PartCount(), "Heap: a part the board doesn't have");
        boxes[p] = model::CourtyardBox(board, {p});
        widestNm = std::max(widestNm, WidthOf(boxes[p]));
    }
    std::vector<std::uint32_t> order(parts.begin(), parts.end());
    std::ranges::sort(order, [&boxes](const std::uint32_t a, const std::uint32_t b) {
        return HeightOf(boxes[a]) != HeightOf(boxes[b]) ? HeightOf(boxes[a]) > HeightOf(boxes[b]) : a < b;
    });
    const model::Box area = SearchArea(board);
    const std::int64_t gapNm = k_heapGapNm.GetValue();
    const std::int64_t rightNm = area.min.x.GetValue() - 5 * gapNm;
    const std::int64_t leftNm = rightNm - std::max(WidthOf(area), widestNm);
    std::int64_t xNm = leftNm;
    std::int64_t rowTopNm = area.min.y.GetValue();
    std::int64_t rowHeightNm = 0;
    for (const std::uint32_t p : order) {
        const model::Box& box = boxes[p];
        if (xNm != leftNm && xNm + WidthOf(box) > rightNm) { // the row is full: start the next one below
            rowTopNm += rowHeightNm + gapNm;
            xNm = leftNm;
            rowHeightNm = 0;
        }
        model::Point& anchor = placement.poses[p].anchor;
        anchor = {anchor.x + core::Nm(xNm) - box.min.x, anchor.y + core::Nm(rowTopNm) - box.min.y};
        xNm += WidthOf(box) + gapNm;
        rowHeightNm = std::max(rowHeightNm, HeightOf(box));
    }
    return placement;
}

Placement Scramble(const model::Board& board, const std::span<const std::uint32_t> parts,
                   const std::uint64_t seed)
{
    Placement placement = AsPlaced(board);
    const model::Box area = SearchArea(board);
    Random random(seed ^ 0x5C4A3B1E00000000ULL); // not the search's own numbers for the same seed
    for (const std::uint32_t p : parts) {
        PB_PRECONDITION(p < board.PartCount(), "Scramble: a part the board doesn't have");
        const std::int64_t x = random.Between(area.min.x.GetValue(), area.max.x.GetValue());
        const std::int64_t y = random.Between(area.min.y.GetValue(), area.max.y.GetValue());
        placement.poses[p].anchor = {core::Nm(SnapToGrid(x)), core::Nm(SnapToGrid(y))};
    }
    return placement;
}

} // namespace perfboard::solvers
