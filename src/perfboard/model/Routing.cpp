#include "perfboard/model/Routing.hpp"

#include "perfboard/core/Contracts.hpp"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace perfboard::model {

namespace {

bool IsCopperNumber(const std::int32_t number) noexcept
{
    constexpr std::int32_t k_lastCopperNumber = 62; // In30.Cu
    return number >= 0 && number <= k_lastCopperNumber && number % 2 == 0;
}

// F.Cu (0) first, B.Cu (2) last, the inner layers (4, 6, ...) in between in order; one layer: F.Cu.
bool IsInStackOrder(const std::vector<CopperLayer>& layers) noexcept
{
    const auto rank = [](const std::int32_t number) { return number == 2 ? 100 : number; }; // B.Cu last
    return layers.front().number == 0 && (layers.size() == 1 || layers.back().number == 2) &&
           std::ranges::is_sorted(layers, std::ranges::less{},
                                  [&rank](const CopperLayer& layer) { return rank(layer.number); });
}

bool HasNoNegative(const NetSizes& sizes) noexcept
{
    return sizes.trackWidth.GetValue() >= 0 && sizes.clearance.GetValue() >= 0 &&
           sizes.viaDiameter.GetValue() >= 0 && sizes.viaDrill.GetValue() >= 0;
}

bool HasNoNegative(const BoardMinimums& minimums) noexcept
{
    return std::ranges::all_of(std::initializer_list<core::Nm>{minimums.clearance, minimums.trackWidth,
                                                               minimums.viaDiameter, minimums.throughDrill,
                                                               minimums.holeClearance, minimums.holeToHole,
                                                               minimums.copperEdgeClearance},
                               [](const core::Nm size) { return size.GetValue() >= 0; });
}

// The layers' mask: bit n set for layer n.
std::uint64_t LayerMask(const std::vector<CopperLayer>& layers) noexcept
{
    std::uint64_t mask = 0;
    for (const CopperLayer& layer : layers) {
        mask |= IsCopperNumber(layer.number) ? std::uint64_t{1} << static_cast<unsigned>(layer.number) : 0;
    }
    return mask;
}

// The copper layers: at least one, each a copper layer with a name, none twice, in stack order.
void CheckLayers(const std::vector<CopperLayer>& layers)
{
    PB_ASSERT_ALWAYS(!layers.empty(), "RoutingFacts: no copper layer");
    for (auto layer = layers.begin(); layer != layers.end(); ++layer) {
        PB_ASSERT_ALWAYS(IsCopperNumber(layer->number) && !layer->name.empty(),
                         "RoutingFacts: a layer isn't a copper layer, or has no name");
        PB_ASSERT_ALWAYS(
            std::none_of(layers.begin(), layer,
                         [&](const CopperLayer& earlier) { return earlier.number == layer->number; }),
            "RoutingFacts: a copper layer is named twice");
    }
    PB_ASSERT_ALWAYS(IsInStackOrder(layers), "RoutingFacts: the copper layers aren't in stack order");
}

void CheckPads(const RoutingFacts& facts, const std::size_t padCount)
{
    const std::uint64_t boardLayers = LayerMask(facts.copperLayers);
    PB_ASSERT_ALWAYS(facts.padLibCopper.size() == padCount && facts.padCopperLayers.size() == padCount,
                     "RoutingFacts: a copper box and layers for every pad");
    PB_ASSERT_ALWAYS(
        std::ranges::all_of(facts.padLibCopper,
                            [](const Box& box) { return box.min.x <= box.max.x && box.min.y <= box.max.y; }),
        "RoutingFacts: a pad's copper box is upside down");
    PB_ASSERT_ALWAYS(
        std::ranges::all_of(facts.padCopperLayers,
                            [boardLayers](const std::uint64_t pad) { return (pad & ~boardLayers) == 0; }),
        "RoutingFacts: a pad is on a layer the board doesn't have");
}

void CheckSizes(const RoutingFacts& facts, const std::size_t netCount)
{
    PB_ASSERT_ALWAYS(facts.netSizes.size() == netCount * facts.copperLayers.size(),
                     "RoutingFacts: the net sizes must cover every net on every copper layer");
    PB_ASSERT_ALWAYS(
        std::ranges::all_of(facts.netSizes, [](const NetSizes& sizes) { return HasNoNegative(sizes); }),
        "RoutingFacts: a net size is below 0");
    const BoardMinimums& least = facts.minimums;
    PB_ASSERT_ALWAYS(std::ranges::all_of(facts.netSizes,
                                         [&least](const NetSizes& sizes) {
                                             return sizes.trackWidth.GetValue() >=
                                                        least.trackWidth.GetValue() &&
                                                    sizes.clearance.GetValue() >= least.clearance.GetValue();
                                         }),
                     "RoutingFacts: a net's width or clearance is below the board's minimum");
    PB_ASSERT_ALWAYS(HasNoNegative(facts.minimums), "RoutingFacts: a board minimum is below 0");
}

// M7-T8: every net's track layers among the open ones, a via answer for every net, place rules named.
void CheckLimits(const RoutingFacts& facts, const std::size_t netCount)
{
    const std::uint64_t openLayers = OpenLayerMask(facts.copperLayers);
    PB_ASSERT_ALWAYS(facts.netTrackLayers.size() == netCount && facts.netCanHaveVias.size() == netCount,
                     "RoutingFacts: layer limits for every net");
    PB_ASSERT_ALWAYS(
        std::ranges::all_of(facts.netCanHaveVias, [](const std::uint8_t can) { return can <= 1; }),
        "RoutingFacts: a net's via answer isn't 0 or 1");
    PB_ASSERT_ALWAYS(facts.placeRules.empty() || facts.rulesFile == RulesFile::k_Read,
                     "RoutingFacts: place rules named from a rules file that didn't read");
    PB_ASSERT_ALWAYS(
        std::ranges::all_of(facts.netTrackLayers,
                            [openLayers](const std::uint64_t net) { return (net & ~openLayers) == 0; }),
        "RoutingFacts: a net's tracks may use a layer the board closes");
    PB_ASSERT_ALWAYS(
        std::ranges::none_of(facts.placeRules, [](const std::string& name) { return name.empty(); }),
        "RoutingFacts: a place rule has no name");
}

} // namespace

std::uint64_t OpenLayerMask(const std::vector<CopperLayer>& layers) noexcept
{
    std::uint64_t mask = 0;
    for (const CopperLayer& layer : layers) {
        mask |= layer.isClosedToTracks ? 0 : std::uint64_t{1} << static_cast<unsigned>(layer.number);
    }
    return mask;
}

void CheckRoutingFacts(const RoutingFacts& facts, const Board& board)
{
    CheckLayers(facts.copperLayers);
    CheckPads(facts, board.PadCount());
    CheckSizes(facts, board.NetCount());
    CheckLimits(facts, board.NetCount());
}

} // namespace perfboard::model
