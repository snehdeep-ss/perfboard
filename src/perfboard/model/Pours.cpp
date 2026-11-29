#include "perfboard/model/Pours.hpp"

#include "perfboard/core/Contracts.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace perfboard::model {

bool PourFacts::HasPour(const NetIndex net) const noexcept
{
    return std::ranges::any_of(pours, [net](const Pour& pour) { return pour.net.value == net.value; });
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): layers, then nets, as CheckRoutingWalls
void CheckPourFacts(const PourFacts& facts, const std::size_t layerCount, const std::size_t netCount)
{
    for (const Pour& pour : facts.pours) {
        PB_ASSERT_ALWAYS(pour.net.value < netCount, "CheckPourFacts: a pour of a net the model doesn't know");
        PB_ASSERT_ALWAYS(pour.layer < layerCount, "CheckPourFacts: a pour on a layer that isn't copper");
        PB_ASSERT_ALWAYS(!pour.rings.empty(), "CheckPourFacts: a pour with no outline");
        for (const std::vector<Point>& ring : pour.rings) {
            PB_ASSERT_ALWAYS(ring.size() >= 3, "CheckPourFacts: a ring with fewer than 3 points");
        }
        PB_ASSERT_ALWAYS(pour.clearanceNm.GetValue() >= 0 && pour.minWidthNm.GetValue() >= 0,
                         "CheckPourFacts: a width or clearance below 0");
    }
    PB_ASSERT_ALWAYS(facts.netMinTrackWidthNm.size() == netCount,
                     "CheckPourFacts: not one track width for each net");
    for (const core::Nm width : facts.netMinTrackWidthNm) {
        PB_ASSERT_ALWAYS(width.GetValue() >= 0, "CheckPourFacts: a net's smallest track width below 0");
    }
}

} // namespace perfboard::model
