// LoomTrace (L1-V2, step 0): the lines of the power and ground joins' plan. LoomTrace.hpp says which.

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kernel/LoomTrace.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::kernel {

namespace {

std::string_view EndName(const solvers::PourJoinEnd end) noexcept
{
    switch (end) {
    case solvers::PourJoinEnd::k_Via:
        return "via";
    case solvers::PourJoinEnd::k_NoSite:
        return "no_site";
    }
    return "no_site";
}

std::string_view NoSiteName(const solvers::NoSiteWhy why) noexcept
{
    switch (why) {
    case solvers::NoSiteWhy::k_None:
        return "";
    case solvers::NoSiteWhy::k_WalledAtMinimum:
        return "walled_at_minimum";
    case solvers::NoSiteWhy::k_NoPourOnAnotherLayer:
        return "no_pour_on_another_layer";
    case solvers::NoSiteWhy::k_NothingInReach:
        return "nothing_in_reach";
    }
    return "";
}

std::string_view WalledName(const solvers::WalledWhy why) noexcept
{
    switch (why) {
    case solvers::WalledWhy::k_NoAccess:
        return "no_access";
    case solvers::WalledWhy::k_Closed:
        return "closed";
    case solvers::WalledWhy::k_Copper:
        return "copper";
    }
    return "closed";
}

// The names of the facts' layers in `mask` (bit i: layer i), in stack order.
std::vector<std::string> LayerNames(const model::RoutingFacts& facts, const std::uint64_t mask)
{
    std::vector<std::string> names;
    for (std::size_t i = 0; i < facts.copperLayers.size(); ++i) {
        if (((mask >> i) & 1U) != 0) {
            names.push_back(facts.copperLayers[i].name);
        }
    }
    return names;
}

std::string_view TurnName(const std::int32_t turn) noexcept
{
    if (turn == 0) {
        return "";
    }
    return turn < 0 ? "left" : "right";
}

TraceLine JoinLine(const model::Board& model, const model::RoutingFacts& facts,
                   const model::RoutingWalls& walls, const model::PourFacts& pours,
                   const solvers::WalledInPad& walled, const solvers::PourJoin& join,
                   const std::optional<std::vector<std::uint32_t>>& laidVias)
{
    const bool isCopper = walled.first.why == solvers::WalledWhy::k_Copper;
    const model::Wall* const wall = isCopper ? nullptr : &walls.walls.at(walled.first.wall);
    const bool hasSite = join.end != solvers::PourJoinEnd::k_NoSite;
    const solvers::SearchCopper* via =
        !join.pieces.empty() && join.pieces.back().kind == solvers::CopperKind::k_Via ? &join.pieces.back()
                                                                                      : nullptr;
    const std::string pourLayer = via != nullptr && join.pour
                                      ? facts.copperLayers.at(pours.pours.at(*join.pour).layer).name
                                      : std::string();
    TraceLine line("pour_join");
    line.AddText("pad", TracePadName(model, walled.pad))
        .AddText("net", model.GetDesignConst().netNames.at(walled.net.value))
        .AddTexts("walled_on", LayerNames(facts, walled.layers))
        .AddText("why", WalledName(walled.first.why))
        .AddText("wall_kind", wall != nullptr ? std::string_view(model::WallKindName(wall->kind)) : "copper")
        .AddText("wall_pad", wall != nullptr && wall->pad ? TracePadName(model, *wall->pad) : std::string())
        .AddText("end", EndName(join.end))
        .AddText("no_site_why", NoSiteName(join.why))
        .AddText("layer",
                 hasSite ? std::string_view(facts.copperLayers.at(join.layer).name) : std::string_view())
        .AddInt("neck_nm", join.neckNm.GetValue())
        .AddInt("stub_nm", join.stubNm.GetValue())
        .AddInt("via_x_nm", via != nullptr ? via->a.x.GetValue() : -1)
        .AddInt("via_y_nm", via != nullptr ? via->a.y.GetValue() : -1)
        .AddText("pour_layer", pourLayer)
        .AddInt("dir", hasSite ? std::int64_t{join.dir} : -1)
        .AddInt("first_steps", join.firstSteps)
        .AddText("turn", TurnName(join.turn))
        .AddInt("second_steps", join.secondSteps)
        .AddFlag("toward_centre", join.isTowardCentre)
        .AddFlag("placed", laidVias.has_value())
        .AddInts("new_vias", laidVias.value_or(std::vector<std::uint32_t>()));
    return line;
}

} // namespace

std::vector<TraceLine> TracePourJoins(const model::Board& model, const model::RoutingFacts& facts,
                                      const model::RoutingWalls& walls, const model::PourFacts& pours,
                                      const PourJoinsTrace& plan)
{
    const std::span<const solvers::WalledInPad> walled = plan.walled;
    const std::span<const solvers::PourJoin> joins = plan.joins;
    PB_PRECONDITION(plan.laidVias.empty() || plan.laidVias.size() == joins.size(),
                    "TracePourJoins: not one list of laid vias for each join");
    std::vector<TraceLine> lines;
    std::vector<std::string> signalPads;
    std::int64_t vias = 0;
    std::int64_t noSites = 0;
    std::size_t next = 0; // the join of the next walled-in pad with a pour
    for (const solvers::WalledInPad& pad : walled) {
        if (!pad.hasPour) {
            signalPads.push_back(TracePadName(model, pad.pad));
            continue;
        }
        PB_PRECONDITION(next < joins.size() && joins[next].pad == pad.pad,
                        "TracePourJoins: the joins are not the plan of these pads");
        const std::optional<std::vector<std::uint32_t>> laid =
            plan.laidVias.empty() ? std::nullopt : std::optional(plan.laidVias[next]);
        const solvers::PourJoin& join = joins[next++];
        vias += join.end == solvers::PourJoinEnd::k_Via ? 1 : 0;
        noSites += join.end == solvers::PourJoinEnd::k_NoSite ? 1 : 0;
        lines.push_back(JoinLine(model, facts, walls, pours, pad, join, laid));
    }
    TraceLine stage("stage");
    stage.AddText("name", "pour_joins")
        .AddMs("ms", plan.ms)
        .AddInts("left", std::span<const std::uint32_t>())
        .AddInt("walled_in", static_cast<std::int64_t>(next))
        .AddInt("via", vias)
        .AddInt("no_site", noSites)
        .AddInt("signal_walled_in", static_cast<std::int64_t>(signalPads.size()))
        .AddTexts("signal_pads", signalPads)
        .AddFlag("placed", !plan.laidVias.empty())
        .AddText("failed", plan.failure);
    lines.push_back(stage);
    return lines;
}

} // namespace perfboard::kernel
