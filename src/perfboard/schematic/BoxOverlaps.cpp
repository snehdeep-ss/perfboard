#include "perfboard/schematic/BoxOverlaps.hpp"

#include <algorithm>

namespace perfboard::schematic {

namespace {

bool IsDeep(const ScoredBoxNm& a, const ScoredBoxNm& b) noexcept
{
    const std::int64_t x = std::min(a.maxNm.xNm, b.maxNm.xNm) - std::max(a.minNm.xNm, b.minNm.xNm);
    const std::int64_t y = std::min(a.maxNm.yNm, b.maxNm.yNm) - std::max(a.minNm.yNm, b.minNm.yNm);
    return x > k_overlapSliverNm && y > k_overlapSliverNm;
}

// `item` sits on a pin end of `symbol`.
bool IsOnOwnPin(const OverlapBox& item, const OverlapBox& symbol)
{
    return item.pointNm && std::ranges::find(symbol.pinEndsNm, *item.pointNm) != symbol.pinEndsNm.end();
}

} // namespace

std::vector<OverlapPair> FindBoxOverlaps(const std::vector<OverlapBox>& boxes)
{
    std::vector<OverlapPair> pairs;
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        for (std::size_t j = i + 1; j < boxes.size(); ++j) {
            const OverlapBox& a = boxes[i];
            const OverlapBox& b = boxes[j];
            if (a.owner == b.owner || IsOnOwnPin(a, b) || IsOnOwnPin(b, a) || !IsDeep(a.boxNm, b.boxNm)) {
                continue;
            }
            pairs.push_back({a.name, b.name});
        }
    }
    return pairs;
}

} // namespace perfboard::schematic
