// LoomPlan (M7-T11; its own file since M7-T12c): the global plan of one Loom route. LoomPlan.hpp says what it
// holds.
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#include "perfboard/kernel/LoomPlan.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/LoomTracks.hpp"
#include "perfboard/kicad/PourReader.hpp"
#include "perfboard/kicad/RoutingReader.hpp"
#include "perfboard/solvers/PathSearch.hpp"
#include "perfboard/solvers/RouteCopper.hpp"
#include "perfboard/solvers/RoutePasses.hpp"
#include "perfboard/solvers/Waypoints.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::kernel {

namespace {

// The job's layers as a mask of KiCad's numbers (none named: every layer). The layers are checked first
// (SessionLoom.cpp, CheckCopperLayers): copper layers, so below 64.
std::uint64_t JobLayerMask(const std::vector<std::int32_t>& layers) noexcept
{
    if (layers.empty()) {
        return solvers::k_anyLayer;
    }
    std::uint64_t mask = 0;
    for (const std::int32_t layer : layers) {
        mask |= std::uint64_t{1} << static_cast<unsigned>(layer);
    }
    return mask;
}

} // namespace

// The defaults in SessionTypes.hpp are the solvers' own.
static_assert(LoomPrices{}.planVia == solvers::PathCosts{}.via, "LoomPrices: the plan's via price");
static_assert(LoomPrices{}.searchViaNm == solvers::k_viaCostNm, "LoomPrices: the search's via price");
static_assert(LoomPrices{}.passNm == solvers::k_passPriceNm, "LoomPrices: the passes' price");
static_assert(LoomPrices{}.takeOutNm == solvers::k_passTakeOutPriceNm, "LoomPrices: the take-out price");
static_assert(LoomPrices{}.memoryNm == solvers::k_memoryPriceNm, "LoomPrices: the memory's price");

namespace {

// The global router's prices with Loom's price of a via.
solvers::PathCosts CostsWith(const LoomPrices& prices)
{
    PB_PRECONDITION(prices.planVia >= 0 && prices.searchViaNm >= 0, "LoomPlan: a via price below nothing");
    PB_PRECONDITION(prices.passNm >= 0 && prices.takeOutNm >= 0 && prices.memoryNm >= 0,
                    "LoomPlan: a pass price below nothing");
    solvers::PathCosts costs;
    costs.via = prices.planVia;
    return costs;
}

} // namespace

LoomPlan::LoomPlan(BOARD& board, const model::Board& model, const std::vector<std::int32_t>& allowedLayers,
                   const LoomPrices& prices, const std::vector<kicad::TrackData>& kept,
                   const kicad::ExistingTracks existing)
    : m_model(&model), m_facts(kicad::ReadRouting(board, model)),
      m_pours(kicad::ReadPours(board, model, m_facts)), m_connections(solvers::NetTrees(model)),
      m_allowed(allowedLayers), m_prices(prices), m_jobLayers(JobLayerMask(allowedLayers)),
      m_existing(existing), m_fixed(ToFixedCopper(kept, model, m_facts)),
      m_grid(model, m_facts, m_fixed.pieces), m_global(model, m_facts, m_grid, CostsWith(prices)),
      m_plan(FirstPlan()), m_isTried(Tried()), m_hasTightPad(TightEnds()), m_firstRounds(m_plan.rounds),
      m_firstOverflow(m_plan.overflow)
{
}

std::vector<std::uint32_t> LoomPlan::Order() const
{
    return solvers::DrawOrder(m_plan, m_hasTightPad); // M7-T12f: a tight pad's connections first
}

std::vector<std::uint8_t> LoomPlan::TightEnds() const
{
    const std::vector<std::uint8_t>& isTight = m_global.GetTightPadsConst();
    std::vector<std::uint8_t> hasTight(m_connections.size(), 0);
    for (std::size_t i = 0; i < m_connections.size(); ++i) {
        const solvers::Connection& connection = m_connections[i];
        hasTight[i] = (isTight[connection.from.value] != 0 || isTight[connection.to.value] != 0) ? 1 : 0;
    }
    return hasTight;
}

const std::string& LoomPlan::GetNetName(const std::uint32_t i) const
{
    return m_model->GetDesignConst().netNames[m_connections[i].net.value];
}

kicad::DrawConnection LoomPlan::ToDraw(const std::uint32_t i) const
{
    const solvers::Connection& connection = m_connections[i];
    kicad::DrawConnection draw;
    draw.from = connection.from;
    draw.to = connection.to;
    const solvers::GlobalPath& path = m_plan.paths[i];
    if (path.steps.empty()) {
        return draw;
    }
    const solvers::DrawPath route =
        solvers::ToDrawPath(m_grid, path, connection.net, m_model->GetBoardPosition(connection.from),
                            m_model->GetBoardPosition(connection.to));
    draw.layer = LayerNumber(route.startLayer);
    for (const solvers::Waypoint& waypoint : route.waypoints) {
        draw.waypoints.push_back({{waypoint.at.x, waypoint.at.y}, LayerNumber(waypoint.layer)});
    }
    draw.snapReach = core::Nm(m_grid.GetCellNm().GetValue() / 2); // within its own cell
    return draw;
}

std::vector<std::int32_t> LoomPlan::FreeLayers(const std::uint32_t i) const
{
    const std::uint64_t open = m_facts.netTrackLayers[m_connections[i].net.value];
    std::vector<std::int32_t> layers;
    const auto take = [&](const std::int32_t layer) {
        if (((open >> static_cast<unsigned>(layer)) & 1U) != 0) {
            layers.push_back(layer);
        }
    };
    if (m_allowed.empty()) {
        for (const model::CopperLayer& layer : m_facts.copperLayers) {
            take(layer.number);
        }
    } else {
        for (const std::int32_t layer : m_allowed) {
            take(layer);
        }
    }
    return layers;
}

void LoomPlan::CountPlan(LoomStats& stats) const
{
    stats.planned = std::ranges::count_if(
        m_plan.paths, [](const solvers::GlobalPath& path) { return !path.steps.empty(); });
    stats.planRounds = m_firstRounds;
    stats.planOverflow = m_firstOverflow;
}

std::vector<std::string> LoomPlan::NetsNotTried() const
{
    std::vector<std::string> names;
    for (std::uint32_t i = 0; i < m_connections.size(); ++i) {
        if (m_isTried[i] == 0) {
            names.push_back(GetNetName(i));
        }
    }
    std::ranges::sort(names);
    const auto [last, end] = std::ranges::unique(names);
    names.erase(last, end);
    return names;
}

// The global plan of the connections the fixed copper doesn't join (M7b-T11; all of them with none), by
// connection: a joined one has no path and no history.
solvers::GlobalPlan LoomPlan::FirstPlan()
{
    PB_PRECONDITION(m_existing != kicad::ExistingTracks::k_RipUp, "LoomPlan: Loom never rips up tracks");
    solvers::PlanOptions options;
    options.jobLayers = m_jobLayers;
    const std::vector<std::uint8_t> joined = JoinedByFixed();
    std::vector<solvers::Connection> open;
    std::vector<std::uint32_t> index; // open connection -> its number
    for (std::uint32_t i = 0; i < m_connections.size(); ++i) {
        if (joined[i] == 0) {
            open.push_back(m_connections[i]);
            index.push_back(i);
        }
    }
    if (open.size() == m_connections.size()) {
        return m_global.Plan(m_connections, options);
    }
    solvers::GlobalPlan plan = m_global.Plan(open, options);
    std::vector<solvers::GlobalPath> paths = std::move(plan.paths);
    const std::vector<std::int64_t> history = std::move(plan.history);
    plan.paths.assign(m_connections.size(), solvers::GlobalPath{});
    plan.history.assign(m_connections.size(), 0);
    for (std::size_t k = 0; k < index.size(); ++k) {
        plan.paths[index[k]] = std::move(paths[k]);
        plan.history[index[k]] = history[k];
    }
    return plan;
}

// By connection (M7b-T11): whether the fixed copper alone joins its two pads already (the pads' boxes:
// RouteCopper with no walls).
std::vector<std::uint8_t> LoomPlan::JoinedByFixed() const
{
    std::vector<std::uint8_t> joined(m_connections.size(), 0);
    if (m_fixed.pieces.empty()) {
        return joined;
    }
    solvers::RouteCopper store(*m_model, m_facts);
    for (const solvers::SearchCopper& piece : m_fixed.pieces) {
        static_cast<void>(store.Add(piece));
    }
    for (std::size_t i = 0; i < m_connections.size(); ++i) {
        joined[i] = store.AreJoined(m_connections[i].from, m_connections[i].to) ? 1 : 0;
    }
    return joined;
}

std::vector<std::uint8_t> LoomPlan::Tried() const
{
    std::vector<std::uint8_t> tried;
    tried.reserve(m_connections.size());
    for (const solvers::Connection& connection : m_connections) {
        tried.push_back(m_global.IsLayerRoutable(connection, m_jobLayers) ? 1 : 0);
    }
    return tried;
}

std::int32_t LoomPlan::LayerNumber(const std::uint32_t index) const
{
    return m_facts.copperLayers[index].number;
}

std::uint64_t LoomPlan::GetJobLayerIndices() const noexcept
{
    std::uint64_t mask = 0;
    for (std::size_t i = 0; i < m_facts.copperLayers.size(); ++i) {
        const auto number = static_cast<unsigned>(m_facts.copperLayers[i].number);
        mask |= ((m_jobLayers >> number) & 1U) << i;
    }
    return mask;
}

std::int64_t LoomPlan::PlannedVias(const std::uint32_t i) const
{
    const std::vector<solvers::GridStep>& steps = m_plan.paths[i].steps;
    std::int64_t vias = 0;
    for (std::size_t k = 1; k < steps.size(); ++k) {
        vias += steps[k].layer != steps[k - 1].layer ? 1 : 0;
    }
    return vias;
}

std::int64_t LoomPlan::TotalPlannedVias() const
{
    std::int64_t vias = 0;
    for (std::uint32_t i = 0; i < m_connections.size(); ++i) {
        vias += PlannedVias(i);
    }
    return vias;
}

std::vector<model::Point> LoomPlan::Way(const std::uint32_t i) const
{
    std::vector<model::Point> way;
    for (const solvers::GridStep& step : m_plan.paths[i].steps) {
        way.push_back(m_grid.GetCellCentre(step.cell));
    }
    return way;
}

} // namespace perfboard::kernel
