#include "perfboard/solvers/PadAccess.hpp"

#include "perfboard/model/Pose.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <optional>
#include <vector>

namespace perfboard::solvers {

namespace {

// One pad as the check sees it: its copper box on the board, its copper layers, and the room one of its net's
// tracks needs between it and a neighbour (0 for a pad with no net: it is never tight itself).
struct PadCopper
{
    model::Box box;
    std::uint64_t layers = 0;
    std::optional<model::NetIndex> net;
    std::int64_t needNm = 0;
};

// The gaps between two boxes along x and along y (0 where they overlap).
struct Gaps
{
    std::int64_t xNm = 0;
    std::int64_t yNm = 0;
};

Gaps GapsBetween(const model::Box& a, const model::Box& b) noexcept
{
    return {std::max({std::int64_t{0}, (b.min.x - a.max.x).GetValue(), (a.min.x - b.max.x).GetValue()}),
            std::max({std::int64_t{0}, (b.min.y - a.max.y).GetValue(), (a.min.y - b.max.y).GetValue()})};
}

// Whether two boxes `gaps` apart are closer than `needNm`. Each gap is checked first, so the squares are only
// taken below the need (a few millimetres) and can't overflow.
bool IsCloserThan(const Gaps& gaps, const std::int64_t needNm) noexcept
{
    if (gaps.xNm >= needNm || gaps.yNm >= needNm) {
        return false;
    }
    return (gaps.xNm * gaps.xNm) + (gaps.yNm * gaps.yNm) < needNm * needNm;
}

std::vector<PadCopper> PadsOf(const model::Board& board, const model::RoutingFacts& facts)
{
    std::vector<PadCopper> pads;
    pads.reserve(board.PadCount());
    for (std::uint32_t pad = 0; pad < board.PadCount(); ++pad) {
        PadCopper copper;
        copper.box = model::BoxAt(facts.padLibCopper[pad], board.GetPose(board.GetPart({pad})));
        copper.layers = facts.padCopperLayers[pad];
        copper.net = board.GetNet({pad});
        if (copper.net) {
            const model::NetSizes& sizes = facts.SizesFor(*copper.net, 0);
            copper.needNm = (sizes.trackWidth + sizes.clearance + sizes.clearance).GetValue();
        }
        pads.push_back(copper);
    }
    return pads;
}

} // namespace

std::vector<std::uint8_t> FindTightPads(const model::Board& board, const model::RoutingFacts& facts)
{
    const std::vector<PadCopper> pads = PadsOf(board, facts);
    std::vector<std::uint8_t> isTight(pads.size(), 0);
    std::int64_t widestNeedNm = 0;
    for (const PadCopper& pad : pads) {
        widestNeedNm = std::max(widestNeedNm, pad.needNm);
    }
    // Sweep along x: each pad meets only the pads whose copper starts before its own ends, plus the widest
    // need.
    std::vector<std::uint32_t> byLeft(pads.size());
    std::iota(byLeft.begin(), byLeft.end(), 0U);
    std::ranges::sort(byLeft, [&pads](const std::uint32_t a, const std::uint32_t b) {
        return pads[a].box.min.x != pads[b].box.min.x ? pads[a].box.min.x < pads[b].box.min.x : a < b;
    });
    const auto isTightBeside = [](const PadCopper& pad, const PadCopper& other, const Gaps& gaps) {
        if (!pad.net) {
            return false; // a pad with no net is never routed, so never tight itself
        }
        const bool isOtherNet = !other.net || *other.net != *pad.net;
        return isOtherNet && IsCloserThan(gaps, pad.needNm);
    };
    for (std::size_t i = 0; i < byLeft.size(); ++i) {
        const PadCopper& a = pads[byLeft[i]];
        for (std::size_t j = i + 1; j < byLeft.size(); ++j) {
            const PadCopper& b = pads[byLeft[j]];
            if ((b.box.min.x - a.box.max.x).GetValue() >= widestNeedNm) {
                break; // every later pad starts further right still
            }
            if ((a.layers & b.layers) == 0) {
                continue;
            }
            const Gaps gaps = GapsBetween(a.box, b.box);
            if (isTightBeside(a, b, gaps)) {
                isTight[byLeft[i]] = 1;
            }
            if (isTightBeside(b, a, gaps)) {
                isTight[byLeft[j]] = 1;
            }
        }
    }
    return isTight;
}

} // namespace perfboard::solvers
