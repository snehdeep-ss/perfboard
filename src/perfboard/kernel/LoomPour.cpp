// LoomPour (L1-V2): LoomPour.hpp says what and why.
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#include "perfboard/kernel/LoomPour.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kernel/LoomTracks.hpp"
#include "perfboard/kicad/PourReader.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::kernel {

namespace {

using Clock = std::chrono::steady_clock;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// The joins' pieces into the store, fixed and marked as joins, and their vias' rings into the walls.
void Place(PlacedJoins& placed, const model::PourFacts& pours, model::RoutingWalls& walls,
           solvers::RouteCopper& store)
{
    for (std::size_t k = 0; k < placed.joins.size(); ++k) {
        const solvers::PourJoin& join = placed.joins[k];
        for (solvers::SearchCopper piece : join.pieces) {
            piece.isLocked = true;
            piece.isPourJoin = true;
            placed.pieces[k].push_back(store.Add(piece));
            if (piece.kind == solvers::CopperKind::k_Via && join.pour) {
                walls.walls.push_back(solvers::PourRingOf(piece, pours.pours.at(*join.pour)));
            }
        }
        if (join.end == solvers::PourJoinEnd::k_Via) {
            placed.states[k] = JoinState::k_Placed;
        }
    }
    placed.isPlaced = true;
}

} // namespace

PlacedJoins PlaceJoins(const LoomPlan& plan, model::RoutingWalls& walls, solvers::RouteCopper& store,
                       const JoinSwitches& switches)
{
    PlacedJoins placed;
    if (!switches.isPlanning) {
        return placed;
    }
    const Clock::time_point start = Clock::now();
    const model::Board& model = plan.GetModelConst();
    const model::RoutingFacts& facts = plan.GetFactsConst();
    const model::PourFacts& pours = plan.GetPoursConst();
    try {
        if (switches.isFailingForTests) {
            throw std::runtime_error("the plan was asked to fail (a test)");
        }
        placed.walled =
            solvers::FindWalledInPads(model, facts, walls, pours, plan.GetJobLayerIndices(), store);
        placed.joins = solvers::PlanPourJoins(model, facts, walls, pours, placed.walled, store);
    } catch (const std::exception& error) {
        // The joins are a help, not the route: without them the route is the one before the via fix.
        PlacedJoins failed;
        failed.failure = error.what();
        failed.ms = MsSince(start);
        return failed;
    }
    placed.pieces.resize(placed.joins.size());
    placed.states.resize(placed.joins.size(), JoinState::k_NoSite);
    for (std::size_t k = 0; k < placed.joins.size(); ++k) {
        placed.states[k] =
            placed.joins[k].end == solvers::PourJoinEnd::k_Via ? JoinState::k_Planned : JoinState::k_NoSite;
    }
    if (switches.isPlacing) {
        Place(placed, pours, walls, store);
    }
    placed.ms = MsSince(start);
    return placed;
}

void TraceJoins(LoomTrace& trace, const LoomPlan& plan, const model::RoutingWalls& walls,
                const solvers::RouteCopper& store, const PlacedJoins& placed)
{
    std::vector<std::vector<std::uint32_t>> laidVias;
    for (const std::vector<solvers::PieceId>& pieces : placed.pieces) {
        std::vector<std::uint32_t>& vias = laidVias.emplace_back();
        for (const solvers::PieceId piece : pieces) {
            if (store.GetPiece(piece).kind == solvers::CopperKind::k_Via) {
                vias.push_back(piece.value);
            }
        }
    }
    const PourJoinsTrace lines{placed.walled, placed.joins, laidVias, placed.failure, placed.ms};
    for (const TraceLine& line :
         TracePourJoins(plan.GetModelConst(), plan.GetFactsConst(), walls, plan.GetPoursConst(), lines)) {
        trace.Write(line);
    }
    trace.Flush();
}

void CountJoins(const PlacedJoins& placed, const model::RoutingFacts& facts, LoomStats& stats)
{
    stats.pourPlanFailed = !placed.failure.empty();
    for (std::size_t k = 0; k < placed.joins.size(); ++k) {
        const solvers::PourJoin& join = placed.joins[k];
        ++stats.pourWalledIn;
        switch (placed.states[k]) {
        case JoinState::k_NoSite:
            ++stats.pourNoSite;
            break;
        case JoinState::k_Planned:
            break;
        case JoinState::k_Placed:
            ++stats.pourViasUnchecked;
            break;
        case JoinState::k_Joined:
            ++stats.pourJoined;
            ++stats.pourVias;
            stats.pourThinStubs += join.neckNm < facts.SizesFor(join.net, join.layer).trackWidth ? 1 : 0;
            break;
        case JoinState::k_ViaKeptUnjoined:
            ++stats.pourUnjoined;
            ++stats.pourViasKeptUnjoined;
            break;
        case JoinState::k_TakenOut:
            ++stats.pourUnjoined;
            ++stats.pourDropped;
            break;
        case JoinState::k_Trimmed:
            ++stats.pourUnjoined;
            ++stats.pourDropped;
            ++stats.pourTrimmed;
            break;
        case JoinState::k_ViaOutStubKept:
            ++stats.pourUnjoined;
            ++stats.pourDropped;
            break;
        }
    }
}

std::vector<kicad::TrackData> PourViasOf(const PlacedJoins& placed, const solvers::RouteCopper& store,
                                         const LoomPlan& plan)
{
    std::vector<kicad::TrackData> vias;
    for (std::size_t k = 0; k < placed.pieces.size(); ++k) {
        for (const solvers::PieceId piece : placed.pieces[k]) {
            if (placed.states[k] == JoinState::k_Placed &&
                store.GetPiece(piece).kind == solvers::CopperKind::k_Via) {
                vias.push_back(ToTrack(store.GetPiece(piece), plan));
            }
        }
    }
    return vias;
}

void SkipPourCheck(const char* const why, LoomTrace* const trace)
{
    if (trace != nullptr) {
        trace->Write(TraceLine("pour_check").AddFlag("asked", false).AddText("why", why));
    }
}

void ApplyPourCheck(PlacedJoins& placed, solvers::RouteCopper& store,
                    const std::vector<std::uint8_t>& isJoined, const LoomPlan& plan, const double ms,
                    const std::string_view note, LoomTrace* const trace)
{
    std::size_t next = 0;                // the answer for the next via of PourViasOf's order
    std::vector<std::size_t> unjoinedOf; // by unjoined join: its join
    std::vector<UnjoinedJoin> unjoined;
    std::vector<std::uint32_t> viaNumbers;
    for (std::size_t k = 0; k < placed.pieces.size(); ++k) {
        const std::vector<solvers::PieceId>& own = placed.pieces[k];
        const auto via = std::ranges::find_if(own, [&store](const solvers::PieceId piece) {
            return store.GetPiece(piece).kind == solvers::CopperKind::k_Via;
        });
        if (placed.states[k] != JoinState::k_Placed || via == own.end()) {
            continue;
        }
        PB_PRECONDITION(next < isJoined.size(), "ApplyPourCheck: not one answer for each join via");
        if (isJoined[next++] != 0) {
            placed.states[k] = JoinState::k_Joined;
            continue;
        }
        unjoinedOf.push_back(k);
        viaNumbers.push_back(via->value);
        unjoined.push_back({own, placed.joins[k].layer, JoinState::k_Placed});
    }
    PB_PRECONDITION(next == isJoined.size(), "ApplyPourCheck: more answers than join vias");
    TakeOutUnjoined(store, unjoined);
    for (std::size_t u = 0; u < unjoined.size(); ++u) {
        const std::size_t k = unjoinedOf[u];
        placed.pieces[k] = std::move(unjoined[u].pieces);
        placed.states[k] = unjoined[u].state;
        if (trace != nullptr) {
            trace->Write(TraceLine("pour_unjoined")
                             .AddText("pad", TracePadName(plan.GetModelConst(), placed.joins[k].pad))
                             .AddInt("via", viaNumbers[u])
                             .AddText("then", JoinStateName(placed.states[k]))
                             .AddText("kept_by", ViaKeptByName(unjoined[u].keptBy)));
        }
    }
    if (trace != nullptr) {
        trace->Write(TraceLine("pour_check").AddFlag("asked", true).AddText("why", note).AddMs("ms", ms));
    }
}

PourCheck MakePourCheck(BOARD& board, kicad::BoardEditor& editor, const std::uint64_t loadHash,
                        const std::uint64_t revision, const kicad::ExistingTracks existing, bool& isBroken)
{
    return [&board, &editor, loadHash, revision, existing, &isBroken](
               const std::vector<kicad::TrackData>& tracks, const std::vector<kicad::TrackData>& vias) {
        // Nothing when the import refused the tracks: nothing is known (the real import reports them).
        return ReadOnTrial(
            editor, tracks, loadHash, revision, existing, isBroken,
            [&board, &vias] { return kicad::FindPourJoinedVias(board, vias); },
            "the via fix's pour check: the trial import was not undone exactly");
    };
}

} // namespace perfboard::kernel
