// LoomPlan (internal, M7-T11; its own file since M7-T12c): the global plan of one Loom route and what the
// drawing takes from it. The routing facts read from the board as it is now (kicad::ReadRouting, with its
// layer limits), each net's shortest tree (solvers::NetTrees), and the global router's grid and plan on the
// job's layers. Loom's passes (LoomPasses.hpp) and the fallback (LoomFallback.hpp) draw by it.
//
// M7b-T11 (the M7b plan's T11 rule, points 2, 4 and 5): the board's own copper the route keeps is held here
// as fixed pieces (with `keep`, all of it; with `clear`, the locked only). The grid counts it as room used;
// a connection it already joins (asked of a store holding it, with the pads' boxes: the walls aren't read
// yet) gets no planned way.
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#pragma once

#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kicad/DetailRouter.hpp"
#include "perfboard/kicad/ExistingTracks.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Pours.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/solvers/GlobalRouter.hpp"
#include "perfboard/solvers/NetTrees.hpp"
#include "perfboard/solvers/PathSearch.hpp"
#include "perfboard/solvers/RouteGrid.hpp"

#include <cstdint>
#include <string>
#include <vector>

class BOARD;

namespace perfboard::kernel {

// M7b-T11: the board's own copper a route keeps, as fixed pieces of our copper (made by ToFixedCopper,
// LoomTracks.hpp; defined here because LoomTracks.hpp includes this file), or why the store can't hold it.
struct FixedCopper
{
    std::vector<solvers::SearchCopper> pieces;
    // Empty: every item is in `pieces`. Else the first item the store can't hold, and why (`pieces` empty).
    std::string problem;
};

// The global router keeps pointers to the facts and the grid, so a LoomPlan never moves.
class LoomPlan
{
public:
    // `allowedLayers`: the job's, checked first (copper layers, each once); empty: every layer. `prices`:
    // Loom's via prices (M7-T12i), neither below 0. `kept` (M7b-T11): the board's copper the route keeps
    // (kicad::BoardEditor::ListTracks: all of it with `existing` k_Keep, the locked only with k_Clear);
    // `existing` is never k_RipUp. If the store can't hold an item of it (GetFixedProblem), nothing is kept
    // and the caller must refuse the job.
    LoomPlan(BOARD& board, const model::Board& model, const std::vector<std::int32_t>& allowedLayers,
             const LoomPrices& prices = {}, const std::vector<kicad::TrackData>& kept = {},
             kicad::ExistingTracks existing = kicad::ExistingTracks::k_Clear);

    LoomPlan(const LoomPlan&) = delete;
    LoomPlan& operator=(const LoomPlan&) = delete;
    LoomPlan(LoomPlan&&) = delete;
    LoomPlan& operator=(LoomPlan&&) = delete;
    ~LoomPlan() = default;

    // Every connection, in the order to draw them (solvers::DrawOrder).
    [[nodiscard]] std::vector<std::uint32_t> Order() const;
    [[nodiscard]] std::size_t GetConnectionCount() const noexcept { return m_connections.size(); }
    // The board's layer rules or the job's layers leave connection i a way.
    [[nodiscard]] bool IsTried(const std::uint32_t i) const { return m_isTried[i] != 0; }
    // The name of connection i's net.
    [[nodiscard]] const std::string& GetNetName(std::uint32_t i) const;
    // Connection i's net and its two pads (M7-T12g: whether copper still joins them).
    [[nodiscard]] const solvers::Connection& GetConnectionConst(const std::uint32_t i) const
    {
        return m_connections[i];
    }

    // Connection i as the drawing takes it: along its plan's path, or with no plan if it has none.
    [[nodiscard]] kicad::DrawConnection ToDraw(std::uint32_t i) const;

    // The layers connection i tries with no plan, in turn (KiCad's numbers): the job's in its order (none
    // named: the board's copper layers in stack order) that its net may use.
    [[nodiscard]] std::vector<std::int32_t> FreeLayers(std::uint32_t i) const;

    // The first plan's counts.
    void CountPlan(LoomStats& stats) const;

    [[nodiscard]] const std::vector<std::string>& GetRulesLeftToDrc() const { return m_facts.placeRules; }

    // The nets of the connections not tried, each once, sorted.
    [[nodiscard]] std::vector<std::string> NetsNotTried() const;

    // M7-T12h, what our own search needs (solvers::PathSearch, solvers::RoutePasses): the model and the
    // routing facts the plan was made from; the job's layers as layer indices (bit i: the facts' copper layer
    // i); connection i's planned way (its path's cell centres, in order; empty with no plan); and KiCad's
    // number of the facts' copper layer `index`.
    [[nodiscard]] const model::Board& GetModelConst() const noexcept { return *m_model; }
    [[nodiscard]] const model::RoutingFacts& GetFactsConst() const noexcept { return m_facts; }
    // L1-V2 (the M7c plan's T6a design, point 1; B293): the board's pours, read right after the facts
    // (kicad::ReadPours). The net trees and the global plan don't use them.
    [[nodiscard]] const model::PourFacts& GetPoursConst() const noexcept { return m_pours; }
    [[nodiscard]] std::uint64_t GetJobLayerIndices() const noexcept;
    [[nodiscard]] std::vector<model::Point> Way(std::uint32_t i) const;
    // M7c (BACKLOG B433, for the trace only): the vias of connection i's planned path (its layer changes; 0
    // with no plan), and all connections' together.
    [[nodiscard]] std::int64_t PlannedVias(std::uint32_t i) const;
    [[nodiscard]] std::int64_t TotalPlannedVias() const;
    [[nodiscard]] std::int32_t LayerNumber(std::uint32_t index) const;
    // M7-T12i: our own search's price of a via, in nm of track (LoomPrices::searchViaNm).
    [[nodiscard]] std::int64_t GetSearchViaNm() const noexcept { return m_prices.searchViaNm; }
    // M7b-T12: the passes' three prices, in nm of track (LoomPrices::passNm, takeOutNm, memoryNm).
    [[nodiscard]] std::int64_t GetPassNm() const noexcept { return m_prices.passNm; }
    [[nodiscard]] std::int64_t GetTakeOutNm() const noexcept { return m_prices.takeOutNm; }
    [[nodiscard]] std::int64_t GetMemoryNm() const noexcept { return m_prices.memoryNm; }

    // M7b-T11: what the route does with the board's own tracks (k_Keep or k_Clear), the fixed pieces it
    // keeps (each SearchCopper::isLocked), and why they couldn't be held (empty: they could).
    [[nodiscard]] kicad::ExistingTracks GetExisting() const noexcept { return m_existing; }
    [[nodiscard]] const std::vector<solvers::SearchCopper>& GetFixedConst() const noexcept
    {
        return m_fixed.pieces;
    }
    [[nodiscard]] const std::string& GetFixedProblem() const noexcept { return m_fixed.problem; }

private:
    [[nodiscard]] solvers::GlobalPlan FirstPlan();
    [[nodiscard]] std::vector<std::uint8_t> Tried() const;
    [[nodiscard]] std::vector<std::uint8_t> TightEnds() const;
    [[nodiscard]] std::vector<std::uint8_t> JoinedByFixed() const;

    const model::Board* m_model;
    model::RoutingFacts m_facts;
    model::PourFacts m_pours; // after the facts: read with their layers
    std::vector<solvers::Connection> m_connections;
    std::vector<std::int32_t> m_allowed;
    LoomPrices m_prices;
    std::uint64_t m_jobLayers;
    kicad::ExistingTracks m_existing;
    FixedCopper m_fixed; // before the grid, which counts it as room
    solvers::RouteGrid m_grid;
    solvers::GlobalRouter m_global;
    solvers::GlobalPlan m_plan;
    std::vector<std::uint8_t> m_isTried; // by connection: the layers leave it a way
    // By connection: a tight pad at either end (M7-T12f: drawn first).
    std::vector<std::uint8_t> m_hasTightPad;
    std::int32_t m_firstRounds;
    std::int64_t m_firstOverflow;
};

} // namespace perfboard::kernel
