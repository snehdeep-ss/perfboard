#include "perfboard/model/GridPads.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace perfboard::model {

namespace {

// Whether each pad has another in its line further down and further up the line: lines are runs of pads whose
// `across` coordinate stays within k_inLineNm of the run's first, and "further" means more than k_inLineNm
// along it. `across` and `along` give a pad's two coordinates.
template <typename TAcross, typename TAlong>
void MarkInsideLines(std::span<const GridPad> pads, std::vector<std::size_t> order, const TAcross across,
                     const TAlong along, std::vector<bool>& isInside)
{
    std::ranges::sort(order, [&](const std::size_t a, const std::size_t b) {
        return across(pads[a]) != across(pads[b]) ? across(pads[a]) < across(pads[b])
                                                  : along(pads[a]) < along(pads[b]);
    });
    std::size_t first = 0;
    while (first < order.size()) {
        std::size_t end = first + 1;
        while (end < order.size() && across(pads[order[end]]) - across(pads[order[first]]) <= k_inLineNm) {
            ++end;
        }
        std::int64_t lowest = along(pads[order[first]]);
        std::int64_t highest = lowest;
        for (std::size_t i = first; i < end; ++i) {
            lowest = std::min(lowest, along(pads[order[i]]));
            highest = std::max(highest, along(pads[order[i]]));
        }
        for (std::size_t i = first; i < end; ++i) {
            const std::int64_t at = along(pads[order[i]]);
            isInside[order[i]] = isInside[order[i]] && lowest < at - k_inLineNm && highest > at + k_inLineNm;
        }
        first = end;
    }
}

} // namespace

PadsUnder CountPadsUnder(const std::span<const GridPad> pads)
{
    std::vector<std::size_t> surface;
    for (std::size_t i = 0; i < pads.size(); ++i) {
        if (pads[i].isSurface) {
            surface.push_back(i);
        }
    }
    std::vector<bool> isUnder(pads.size(), true);
    const auto x = [](const GridPad& pad) { return pad.lib.x.GetValue(); };
    const auto y = [](const GridPad& pad) { return pad.lib.y.GetValue(); };
    MarkInsideLines(pads, surface, y, x, isUnder); // rows: the same y, a pad on each side along x
    MarkInsideLines(pads, surface, x, y, isUnder); // columns: the same x, a pad on each side along y

    PadsUnder under;
    std::vector<std::int32_t> nets;
    for (const std::size_t i : surface) {
        if (!isUnder[i]) {
            continue;
        }
        ++under.pads;
        if (pads[i].net >= 0) {
            nets.push_back(pads[i].net);
        }
    }
    std::ranges::sort(nets);
    under.nets =
        static_cast<std::uint32_t>(std::ranges::distance(nets.begin(), std::ranges::unique(nets).begin()));
    return under;
}

} // namespace perfboard::model
