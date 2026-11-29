#include "perfboard/kernel/LoomThermal.hpp"

#include "perfboard/solvers/RoutePieces.hpp"
#include "perfboard/solvers/WallShapes.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::kernel {

namespace {

using Clock = std::chrono::steady_clock;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

} // namespace

namespace {

// The rings of `rings` that a track's end at either pad of connection c runs into (TraceRepairRound).
std::vector<TraceLine> RingsAtEnds(const LoomPlan& plan, const model::RoutingWalls& rings,
                                   const std::uint32_t c)
{
    const model::Board& model = plan.GetModelConst();
    const model::RoutingFacts& facts = plan.GetFactsConst();
    const std::vector<std::string>& netNames = model.GetDesignConst().netNames;
    const solvers::Connection& pads = plan.GetConnectionConst(c);
    std::vector<TraceLine> blocking;
    for (const model::PadIndex pad : {pads.from, pads.to}) {
        const std::uint64_t layers = solvers::PadLayerMask(pad, facts) & plan.GetJobLayerIndices();
        for (std::size_t layer = 0; layer < facts.copperLayers.size(); ++layer) {
            if (((layers >> layer) & 1U) == 0) {
                continue;
            }
            const solvers::SearchCopper end =
                solvers::LegProbe(pads, layer, model.GetBoardPosition(pad), facts);
            for (const solvers::WallHit& hit : solvers::WallHitsOf(end, rings, facts)) {
                const model::Wall& ring = rings.walls[hit.wall];
                blocking.emplace_back()
                    .AddText("pad", TracePadName(model, pad))
                    .AddText("ring_pad", ring.pad ? TracePadName(model, *ring.pad) : std::string())
                    .AddText("ring_net", ring.net ? std::string_view(netNames[ring.net->value]) : "")
                    .AddText("layer", facts.copperLayers[layer].name)
                    .AddInt("short_nm", hit.shortNm);
            }
        }
    }
    return blocking;
}

} // namespace

void TraceRepairRound(LoomTrace& trace, const LoomPlan& plan, const model::RoutingWalls& walls,
                      const model::RoutingWalls& added, const solvers::RoutePasses::RepairCounts& counts)
{
    std::vector<std::string> newRings;
    newRings.reserve(added.walls.size());
    for (const model::Wall& ring : added.walls) {
        newRings.push_back(ring.pad ? TracePadName(plan.GetModelConst(), *ring.pad) : std::string());
    }
    model::RoutingWalls rings; // every ring up now
    std::ranges::copy_if(walls.walls, std::back_inserter(rings.walls),
                         [](const model::Wall& wall) { return wall.kind == model::WallKind::k_ThermalRing; });
    trace.Write(TraceLine("repair_round")
                    .AddTexts("rings", newRings)
                    .AddInts("taken_out", counts.takenOut)
                    .AddInt("opened", counts.connectionsOpened)
                    .AddInt("redrawn", counts.connectionsOpened - counts.connectionsLeftOpen)
                    .AddInts("lost", counts.lost));
    for (const std::uint32_t c : counts.lost) {
        trace.Write(
            TraceConnection("repair_lost", plan, c).AddObjects("rings_at_ends", RingsAtEnds(plan, rings, c)));
    }
}

std::optional<ErrorInfo> RepairStarvedPads(OwnRoute& route, const StarvedCheck& check, const StopCheck& stop,
                                           ThermalCounts& counts, LoomTrace* const trace)
{
    for (std::int32_t round = 0;; ++round) {
        const Clock::time_point checkStart = Clock::now();
        const std::vector<KeepClearRing> rings = check(route.Tracks());
        counts.checkMs += MsSince(checkStart);
        if (round == 0) {
            counts.starvedFirst = static_cast<std::int64_t>(rings.size());
        }
        counts.starvedLeft = static_cast<std::int64_t>(rings.size());
        if (trace != nullptr) {
            trace->Write(
                TraceLine("thermal_check").AddInt("round", round).AddInt("starved", counts.starvedLeft));
        }
        if (rings.empty() || round == k_thermalRounds) {
            return std::nullopt;
        }
        solvers::RoutePasses::RepairCounts repair;
        if (auto reason = route.Repair(rings, stop, repair)) {
            return reason;
        }
        if (repair.piecesTakenOut == 0) {
            return std::nullopt; // no copper of ours is too near a new ring: drawing again can't help
        }
        ++counts.rounds;
        counts.redrawn += repair.connectionsOpened;
        counts.piecesTakenOut += repair.piecesTakenOut;
        if (route.IsCutShort()) {
            // The time ran out in the repair: no more checks. The pads count as still starved, since the
            // drawing has changed since the last check.
            return std::nullopt;
        }
    }
}

} // namespace perfboard::kernel
