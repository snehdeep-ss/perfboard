// The decoupling view (D1-T9; docs/design/ai-views.md): the power, ground and unknown nets with the reason
// for each role, the decoupling pairs (which capacitor serves which IC power pin) and the capacitors left
// unpaired, each with its reason; from analysis::FindNetRoles and analysis::FindDecoupling on our board
// model.

#include "perfboard/analysis/Decoupling.hpp"
#include "perfboard/analysis/NetRoles.hpp"
#include "perfboard/api/AiViews.hpp"
#include "perfboard/api/ViewJson.hpp"
#include "perfboard/core/NaturalOrder.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace perfboard::api {

namespace {

std::string PadName(const model::Board& board, const model::PadIndex pad)
{
    const model::Design& design = board.GetDesignConst();
    return design.partNames[board.GetPart(pad).value] + "." + design.padNumbers[pad.value];
}

// The straight distance between two pads where they stand now, to the nearest nm.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a distance: the two pads in either order
core::Nm Distance(const model::Board& board, const model::PadIndex a, const model::PadIndex b)
{
    const model::Point p = board.GetBoardPosition(a);
    const model::Point q = board.GetBoardPosition(b);
    return core::Nm(std::llround(std::hypot(static_cast<double>((p.x - q.x).GetValue()),
                                            static_cast<double>((p.y - q.y).GetValue()))));
}

Json PairJson(const model::Board& board, const analysis::DecouplingPair& pair)
{
    const model::Design& design = board.GetDesignConst();
    Json item;
    item["cap"] = design.partNames[pair.cap.value];
    item["val"] = design.partValues[pair.cap.value];
    item["ic"] = design.partNames[pair.ic.value];
    item["net"] = design.netNames[pair.power.value];
    item["gnd"] = design.netNames[pair.ground.value];
    item["power"] = Json::array({PadName(board, pair.capPower), PadName(board, pair.icPower)});
    item["ground"] = Json::array({PadName(board, pair.capGround), PadName(board, pair.icGround)});
    if (!design.padPinNames[pair.icPower.value].empty()) {
        item["pin_name"] = design.padPinNames[pair.icPower.value];
    }
    item["loop_mm"] =
        ToMm(Distance(board, pair.capPower, pair.icPower) + Distance(board, pair.capGround, pair.icGround));
    if (pair.isGuess) {
        item["guess"] = true;
    }
    item["why"] = pair.reason;
    return item;
}

} // namespace

ViewAnswer ViewDecoupling(const model::Board& board, const model::Board& asOpened,
                          const std::int32_t maxItems)
{
    const model::Design& design = board.GetDesignConst();
    const std::size_t cap = CapOf(maxItems);
    const std::vector<analysis::NetRoleInfo> roles = analysis::FindNetRoles(board);
    const analysis::DecouplingResult found = analysis::FindDecoupling(board, roles, &asOpened);
    std::vector<std::uint32_t> rails;
    std::size_t powerNets = 0;
    std::size_t groundNets = 0;
    for (std::uint32_t n = 0; n < roles.size(); ++n) {
        if (roles[n].role != analysis::NetRole::k_Signal) {
            rails.push_back(n);
            powerNets += roles[n].role == analysis::NetRole::k_Power ? 1U : 0U;
            groundNets += roles[n].role == analysis::NetRole::k_Ground ? 1U : 0U;
        }
    }
    std::ranges::sort(rails, [&design](const std::uint32_t a, const std::uint32_t b) {
        return core::NaturalLess(design.netNames[a], design.netNames[b]);
    });
    Json view;
    AddCapped(view, "rails", rails, cap, [&](const std::uint32_t net) {
        return Json{{"net", design.netNames[net]},
                    {"role", analysis::RoleName(roles[net].role)},
                    {"why", roles[net].reason}};
    });
    AddCapped(view, "pairs", found.pairs, cap,
              [&board](const analysis::DecouplingPair& pair) { return PairJson(board, pair); });
    AddCapped(view, "unpaired", found.unpaired, cap, [&design](const analysis::UnpairedCap& unpaired) {
        Json item{{"cap", design.partNames[unpaired.cap.value]},
                  {"val", design.partValues[unpaired.cap.value]}};
        if (unpaired.isBulk) {
            item["bulk"] = true;
        }
        item["why"] = unpaired.reason;
        return item;
    });
    const auto bulk = std::ranges::count_if(found.unpaired, &analysis::UnpairedCap::isBulk);
    const auto unknownNets =
        static_cast<std::size_t>(std::ranges::count_if(rails, [&roles](const std::uint32_t net) {
            return roles[net].role == analysis::NetRole::k_Unknown;
        }));
    std::string summary =
        std::format("{}, {} unpaired ({} bulk); {}, {} and {}", Plural(found.pairs.size(), "decoupling pair"),
                    Plural(found.unpaired.size(), "capacitor"), bulk, Plural(powerNets, "power net"),
                    Plural(groundNets, "ground net"), Plural(unknownNets, "unknown net"));
    if (rails.size() > cap || found.pairs.size() > cap || found.unpaired.size() > cap) {
        summary += std::format("; lists capped at {}", cap);
    }
    return {Dump(view), summary};
}

} // namespace perfboard::api
