// License: GPL-3.0-or-later (links KiCad).
//
// DetailRouter (M7-T4, ADR-0020): Loom's drawing step on KiCad's push-and-shove router. DetailRouter.hpp says
// what it does and why; the M7-T2 spike (in git history, f2c79ad) measured it.
//
// The drawing of one connection is PnsDrawing.cpp's (M7-T11 split it out); this file is the class: PNS's
// copy, the settings put back, the checks. Reading the copper back is PnsTrackData.cpp's, the copy and the
// putting back of a drawing PnsSnapshot.cpp's; its methods here only reach the class's state.

#include "perfboard/kicad/DetailRouter.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/ModelOrder.hpp"
#include "perfboard/kicad/PnsCacheCheck.hpp"
#include "perfboard/kicad/PnsDrawing.hpp"
#include "perfboard/kicad/PnsHeadless.hpp"
#include "perfboard/kicad/PnsJointCheck.hpp"
#include "perfboard/kicad/PnsPieces.hpp"
#include "perfboard/kicad/PnsSnapshot.hpp"
#include "perfboard/kicad/PnsTrackData.hpp"
#include "perfboard/kicad/TracksHeldOff.hpp"

#include <advanced_config.h>
#include <algorithm>
#include <board.h>
#include <board_design_settings.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ki_exception.h>
#include <lset.h>
#include <memory>
#include <optional>
#include <pad.h>
#include <pcb_track.h>
#include <pns_debug_decorator.h>
#include <pns_item.h>
#include <pns_kicad_iface.h>
#include <pns_node.h>
#include <pns_router.h>
#include <pns_routing_settings.h>
#include <pns_sizes_settings.h>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::kicad {

namespace {

using Clock = std::chrono::steady_clock;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// One DetailRouter at a time: KiCad's PNS router is a process-wide singleton (theRouter, pns_router.cpp).
// Only the board's own thread makes one, so a plain flag is enough (as BoardLoader's).
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): process-wide by nature.
bool s_isRouterLive = false;

// Counts PNS's own messages that a clock limit fired (pns_walkaround.cpp "processCluster timeout",
// pns_shove.cpp "time limit expired: 1"). PNS sends them only while its debug messages are on.
class TimeoutCounter final : public PNS::DEBUG_DECORATOR
{
public:
    // NOLINTNEXTLINE(readability-identifier-naming): KiCad's name for its virtual (CODING_STANDARD §1.2)
    void Message(const wxString& msg, const SRC_LOCATION_INFO& /* aSrcLoc */) override
    {
        if (msg.StartsWith(wxS("processCluster timeout"))) {
            ++m_clusterTimeouts;
        } else if (msg.Contains(wxS("time limit expired: 1"))) {
            ++m_shoveTimeouts;
        }
    }

    [[nodiscard]] std::int64_t GetClusterTimeouts() const noexcept { return m_clusterTimeouts; }
    [[nodiscard]] std::int64_t GetShoveTimeouts() const noexcept { return m_shoveTimeouts; }

private:
    std::int64_t m_clusterTimeouts = 0;
    std::int64_t m_shoveTimeouts = 0;
};

bool IsCopper(const LSET& copper, const std::int32_t layer)
{
    return layer >= 0 && layer < PCB_LAYER_ID_COUNT && copper.Contains(static_cast<PCB_LAYER_ID>(layer));
}

// True if `value`, give or take `margin` (not below 0), stays within BoardEditor::k_maxReachNm, so inside
// KiCad's 32-bit coordinates.
bool IsWithinReach(const core::Nm value, const core::Nm margin = core::Nm(0))
{
    const std::int64_t limit = BoardEditor::k_maxReachNm.GetValue() - margin.GetValue();
    return value.GetValue() >= -limit && value.GetValue() <= limit;
}

// What is wrong with a connection Draw is given, if anything (Draw's comment says what it checks).
std::optional<std::string> ProblemOf(const DrawConnection& connection, const std::vector<const PAD*>& pads,
                                     const LSET& copper)
{
    const bool isKnown = connection.from.value < pads.size() && connection.to.value < pads.size();
    if (!isKnown || connection.from == connection.to ||
        pads[connection.from.value]->GetNetCode() != pads[connection.to.value]->GetNetCode() ||
        pads[connection.from.value]->GetNetCode() <= 0) {
        return "its two pads must be two of the board's pads on one net";
    }
    if (connection.layer < 0) {
        return connection.waypoints.empty()
                   ? std::nullopt
                   : std::optional<std::string>("waypoints with no layer to start on");
    }
    if (!IsCopper(copper, connection.layer)) {
        return "its plan starts on layer " + std::to_string(connection.layer) +
               ", which isn't one of the board's copper layers";
    }
    if (connection.snapReach.GetValue() < 0 || connection.snapReach > k_maxSnapReach) {
        return "its snap reach must be 0 to " + std::to_string(k_maxSnapReach.GetValue()) + " nm";
    }
    for (const DrawWaypoint& waypoint : connection.waypoints) {
        if (!IsCopper(copper, waypoint.layer)) {
            return "a waypoint's layer " + std::to_string(waypoint.layer) +
                   " isn't one of the board's copper layers";
        }
        // A waypoint may move by the snap reach on each axis (PnsDrawing.cpp, NearestClear).
        if (!IsWithinReach(waypoint.at.x, connection.snapReach) ||
            !IsWithinReach(waypoint.at.y, connection.snapReach)) {
            return "a waypoint is out of reach";
        }
    }
    return std::nullopt;
}

} // namespace

struct DrawSnapshot::Items
{
    std::vector<std::unique_ptr<PNS::ITEM>> drawn;
    std::vector<JoinedPads> joined;
};

DrawSnapshot::DrawSnapshot() = default;
DrawSnapshot::~DrawSnapshot() = default;
DrawSnapshot::DrawSnapshot(DrawSnapshot&&) noexcept = default;
DrawSnapshot& DrawSnapshot::operator=(DrawSnapshot&&) noexcept = default;

DrawConnection ReversedConnection(const DrawConnection& connection)
{
    PB_PRECONDITION(connection.layer >= 0, "ReversedConnection: a connection with no plan");
    // The layer the route is on before each waypoint: the start layer, then each waypoint's own.
    std::vector<std::int32_t> layerBefore{connection.layer};
    for (const DrawWaypoint& waypoint : connection.waypoints) {
        layerBefore.push_back(waypoint.layer);
    }
    DrawConnection reversed;
    reversed.from = connection.to;
    reversed.to = connection.from;
    reversed.layer = layerBefore.back(); // the layer it ended on
    reversed.snapReach = connection.snapReach;
    for (std::size_t k = connection.waypoints.size(); k > 0; --k) {
        reversed.waypoints.push_back({connection.waypoints[k - 1].at, layerBefore[k - 1]});
    }
    return reversed;
}

const char* DrawOutcomeName(const DrawOutcome outcome) noexcept
{
    switch (outcome) {
    case DrawOutcome::k_Drawn:
        return "drawn";
    case DrawOutcome::k_Failed:
        return "failed";
    case DrawOutcome::k_Joined:
        return "joined";
    case DrawOutcome::k_NotStarted:
        return "not_started";
    }
    return "failed";
}

// Everything the DetailRouter holds, KiCad's types included. The destructor puts back what the constructor
// changed (the walk-around clock limit; the size choice through NetClassSizes) after KiCad's router is gone.
struct DetailRouter::State
{
    BOARD* board = nullptr;
    std::vector<const PAD*> pads; // the model's pad order (ModelOrder.hpp)
    // The net classes' sizes while it lives; the board's own choice is put back when the State goes, after
    // the router (declared before it, so it goes after it).
    std::optional<NetClassSizes> netClassSizes;
    int savedClusterTimeoutMs = 0;
    TimeoutCounter counter;
    bool isCountingTimeouts = false;
    int clusterTimeoutMs = 0;
    int shoveTimeLimitMs = 0;
    double slowestCallMs = 0.0; // over every Draw (MayHaveHitTimeLimit)
    std::unique_ptr<ScreenFreeIface> iface;
    std::unique_ptr<PNS::ROUTING_SETTINGS> routing;
    std::unique_ptr<PNS::ROUTER> router; // made last, gone first
    std::vector<JoinedPads> joined;
    double syncMs = 0.0;
    // What the constructor got done, so the destructor puts back only that.
    bool isLiveFlagOurs = false;
    bool isClusterTimeoutSet = false;

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    State(State&&) = delete;
    State& operator=(State&&) = delete;

    ~State()
    {
        // The router first: it points at the interface and the settings (as KiCad's QA log player does).
        router.reset();
        if (iface != nullptr) {
            iface->SetDebugDecorator(nullptr); // ours, not the interface's to delete (pns_kicad_iface.cpp)
        }
        if (isClusterTimeoutSet) {
            // KiCad hands its hidden settings out read-only; the object itself isn't const.
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            auto& advanced = const_cast<ADVANCED_CFG&>(ADVANCED_CFG::GetCfg());
            advanced.m_PNSProcessClusterTimeout = savedClusterTimeoutMs;
        }
        if (isLiveFlagOurs) {
            s_isRouterLive = false;
        }
    }
};

namespace {

// PNS's copy of `board` (SyncWorld), with the board's unlocked copper held off for k_Clear (M7b-T11: with
// k_Keep the copy holds all of it); its time in ms.
double CopyBoard(PNS::ROUTER& router, BOARD& board, const ExistingTracks existing)
{
    try {
        const Clock::time_point start = Clock::now();
        std::optional<TracksHeldOff> held;
        if (existing == ExistingTracks::k_Clear) {
            held.emplace(board);
        }
        router.ClearWorld();
        router.SyncWorld();
        return MsSince(start);
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "KiCad's router failed to copy the board: " + KicadErrorText(error));
    }
}

} // namespace

DetailRouter::DetailRouter(BOARD& board, const ExistingTracks existing, const DrawLimits& limits)
{
    if (existing == ExistingTracks::k_RipUp) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "Loom never rips up the board's own tracks (BACKLOG B369)");
    }
    if (s_isRouterLive) {
        throw core::EngineException(core::ErrorCode::k_Conflict, "another DetailRouter is still drawing");
    }
    m_state = std::make_unique<State>();
    State& state = *m_state;
    s_isRouterLive = true;
    state.isLiveFlagOurs = true;
    state.board = &board;
    state.pads = PadsInModelOrder(board);

    // The walk-around's clock limit per cluster is read from KiCad's hidden settings on every call
    // (pns_walkaround.cpp); 10,000 ms is the most its file allows (advanced_config.cpp). Put back in ~State.
    // KiCad hands its hidden settings out read-only; the object itself isn't const.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto& advanced = const_cast<ADVANCED_CFG&>(ADVANCED_CFG::GetCfg());
    state.savedClusterTimeoutMs = advanced.m_PNSProcessClusterTimeout;
    state.isClusterTimeoutSet = true;
    advanced.m_PNSProcessClusterTimeout = limits.clusterTimeoutMs;

    // Widths from the rules, not from the board's last choice in KiCad's editor (pns_kicad_iface.cpp,
    // ImportSizes).
    state.netClassSizes.emplace(board.GetDesignSettings());

    state.isCountingTimeouts = limits.isCountingTimeouts;
    state.clusterTimeoutMs = limits.clusterTimeoutMs;
    state.shoveTimeLimitMs = limits.shoveTimeLimitMs;
    state.counter.SetDebugEnabled(limits.isCountingTimeouts);
    state.iface = std::make_unique<ScreenFreeIface>();
    state.iface->SetDebugDecorator(&state.counter);
    state.iface->SetBoard(&board);
    state.routing = std::make_unique<PNS::ROUTING_SETTINGS>(nullptr, "");
    state.routing->Set<int>("shove_time_limit", limits.shoveTimeLimitMs);
    state.routing->Load();
    state.router = std::make_unique<PNS::ROUTER>();
    state.router->SetInterface(state.iface.get());
    state.syncMs = CopyBoard(*state.router, board, existing);
    // KiCad patch 0010 (B333): without it the same board gives another route now and then.
    CheckCacheForgetsFreedItems(*state.router->GetWorld(), board);
    // KiCad patch 0011 (B344): without it a via taken out leaves its layers joined.
    CheckViaRemovalSplitsJoint();
    state.router->LoadSettings(state.routing.get());
    state.router->SetMode(PNS::PNS_MODE_ROUTE_SINGLE);
}

DetailRouter::~DetailRouter() = default;

std::vector<DrawTry> DetailRouter::Draw(const std::span<const DrawConnection> connections,
                                        const DrawMode mode, const std::span<const std::int32_t> layers)
{
    State& state = *m_state;
    const LSET copper = state.board->GetEnabledLayers() & LSET::AllCuMask();
    std::vector<PCB_LAYER_ID> startLayers = {F_Cu, B_Cu};
    if (!layers.empty()) {
        startLayers.clear();
        for (const std::int32_t layer : layers) {
            if (!IsCopper(copper, layer)) {
                throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                            "layer " + std::to_string(layer) +
                                                " isn't one of the board's copper layers");
            }
            startLayers.push_back(static_cast<PCB_LAYER_ID>(layer));
        }
    }
    // Every connection checked first: a bad one draws nothing.
    for (std::size_t i = 0; i < connections.size(); ++i) {
        if (const std::optional<std::string> problem = ProblemOf(connections[i], state.pads, copper)) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        "connection " + std::to_string(i) + ": " + *problem);
        }
    }
    state.routing->SetMode(mode == DrawMode::k_Shove ? PNS::RM_Shove : PNS::RM_Walkaround);
    std::vector<DrawTry> tries;
    tries.reserve(connections.size());
    try {
        for (const DrawConnection& connection : connections) {
            const PadPair pads{state.pads[connection.from.value], state.pads[connection.to.value]};
            tries.push_back(connection.layer < 0
                                ? DrawFree(*state.router, *state.iface, pads, startLayers, state.joined)
                                : DrawPlanned(*state.router, *state.iface, pads, connection, state.joined));
        }
    } catch (const IO_ERROR& error) {
        state.router->StopRouting(); // drops a route left half-drawn; the copper drawn before stays
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "KiCad's router failed while drawing: " + KicadErrorText(error));
    }
    for (const DrawTry& attempt : tries) {
        state.slowestCallMs = std::max(state.slowestCallMs, attempt.slowestCallMs);
    }
    return tries;
}

std::optional<model::NetSizes> DetailRouter::GetSizesAt(const model::PadIndex pad, const std::int32_t layer)
{
    State& state = *m_state;
    const LSET copper = state.board->GetEnabledLayers() & LSET::AllCuMask();
    if (pad.value >= state.pads.size() || layer < 0 || layer >= PCB_LAYER_ID_COUNT ||
        !copper.Contains(static_cast<PCB_LAYER_ID>(layer))) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "sizes: no such pad, or layer " + std::to_string(layer) +
                                        " isn't one of the board's copper layers");
    }
    PNS::ITEM* start = state.router->GetWorld()->FindItemByParent(state.pads[pad.value]);
    if (start == nullptr) {
        return std::nullopt; // PNS has no item for it (a pad on no copper layer): no route starts there
    }
    return ImportedSizes(*state.iface, start, static_cast<PCB_LAYER_ID>(layer));
}

std::vector<TrackData> DetailRouter::CollectTracks() const
{
    const State& state = *m_state;
    return DrawnTracksIn(*state.router->GetWorld(), *state.board, *state.iface);
}

void DetailRouter::LoadCopper(const std::span<const TrackData> tracks)
{
    State& state = *m_state;
    PNS::NODE& world = *state.router->GetWorld();
    for (const TrackData& track : tracks) {
        std::unique_ptr<PNS::ITEM> item = PieceItemOf(*state.board, *state.iface, track, "load copper");
        if (track.isLocked) {
            item->Mark(PNS::MK_LOCKED); // L1-V2: Loom's fixed joins: KiCad's router never shoves them
        }
        static_cast<void>(AddPiece(world, std::move(item)));
    }
}

DrawSnapshot DetailRouter::Save()
{
    State& state = *m_state;
    DrawSnapshot saved;
    saved.m_items = std::make_unique<DrawSnapshot::Items>();
    saved.m_items->drawn = CopyDrawn(*state.router->GetWorld(), *state.board);
    saved.m_items->joined = state.joined;
    return saved;
}

void DetailRouter::Restore(DrawSnapshot saved)
{
    // Always checked (a fallback try, not a hot path): a moved-from snapshot would put back nothing.
    PB_ASSERT_ALWAYS(saved.m_items != nullptr, "DetailRouter::Restore: a snapshot Save made, used once");
    State& state = *m_state;
    PutBackDrawn(*state.router->GetWorld(), *state.board, std::move(saved.m_items->drawn));
    state.joined = std::move(saved.m_items->joined);
}

bool DetailRouter::MayHaveHitTimeLimit() const noexcept
{
    const State& state = *m_state;
    return state.slowestCallMs >=
           static_cast<double>(std::min(state.clusterTimeoutMs, state.shoveTimeLimitMs));
}

double DetailRouter::GetSyncMs() const noexcept
{
    return m_state->syncMs;
}

std::int64_t DetailRouter::GetClusterTimeouts() const noexcept
{
    return m_state->isCountingTimeouts ? m_state->counter.GetClusterTimeouts() : -1;
}

std::int64_t DetailRouter::GetShoveTimeouts() const noexcept
{
    return m_state->isCountingTimeouts ? m_state->counter.GetShoveTimeouts() : -1;
}

} // namespace perfboard::kicad
