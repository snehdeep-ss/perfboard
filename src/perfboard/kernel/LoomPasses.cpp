// LoomPasses (M7b-T8): LoomPasses.hpp says what and why. This file is longer than the standard's 400 lines:
// OwnRoute's one private State holds the drawing, the repair and (L1-V2) the joins' check, and its members
// share it; the lines that only write the trace or count are in LoomPour.cpp and LoomThermal.cpp. Splitting
// the State waits for a task that reads it all (BACKLOG B712).

#include "perfboard/kernel/LoomPasses.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kernel/LoomFallback.hpp"
#include "perfboard/kernel/LoomLook.hpp"
#include "perfboard/kernel/LoomThermal.hpp"
#include "perfboard/kernel/LoomTracks.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/RoutingWallsReader.hpp"
#include "perfboard/solvers/PourJoins.hpp"
#include "perfboard/solvers/RouteCopper.hpp"
#include "perfboard/solvers/RoutePasses.hpp"
#include "perfboard/solvers/WallShapes.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

namespace perfboard::kernel {

namespace {

using Clock = std::chrono::steady_clock;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// The plan's work list as the passes take it. It owns the lists the job points at.
struct Work
{
    std::vector<solvers::Connection> connections;
    std::vector<std::uint8_t> isTried;
    std::vector<std::uint32_t> order;
    std::vector<std::vector<model::Point>> ways;

    explicit Work(const LoomPlan& plan) : order(plan.Order())
    {
        const auto count = static_cast<std::uint32_t>(plan.GetConnectionCount());
        for (std::uint32_t c = 0; c < count; ++c) {
            connections.push_back(plan.GetConnectionConst(c));
            isTried.push_back(plan.IsTried(c) ? 1 : 0);
            ways.push_back(plan.Way(c));
        }
    }
};

// The trace's name for a try's move (solvers::TryMove).
std::string_view MoveName(const solvers::TryMove move)
{
    static constexpr std::array<std::string_view, 4> k_moves = {"first_pass", "pass", "lay_again",
                                                                "clean_up"};
    return k_moves.at(static_cast<std::size_t>(move));
}

// Writes a `try` line for every try and a `refusal` line for every piece refused (the header). It reads the
// store only to tell a try's new vias from its tracks.
class TryTracer : public solvers::PassObserver
{
public:
    TryTracer(LoomTrace& trace, const LoomPlan& plan, const model::RoutingWalls& walls,
              const solvers::RouteCopper& store)
        : m_trace(&trace), m_plan(&plan), m_walls(&walls), m_store(&store)
    {
    }

    void OnTry(const solvers::PassTry& ended) override
    {
        static constexpr std::array<std::string_view, 9> k_names = {
            "joined_before", "no_path",     "refused",    "not_kept",      "kept",
            "no_access",     "pad_crowded", "laid_again", "not_laid_again"};
        const std::vector<std::string>& netNames = m_plan->GetModelConst().GetDesignConst().netNames;
        std::vector<std::string> takenOut;
        for (const std::uint32_t net : ended.takenOutNets) {
            takenOut.push_back(netNames[net]);
        }
        TraceLine line = TraceConnection("try", *m_plan, ended.connection);
        line.AddInt("pass", ended.pass)
            .AddText("move", MoveName(ended.move))
            .AddText("end", k_names.at(static_cast<std::size_t>(ended.outcome)))
            .AddInt("cost_nm", ended.costNm)
            .AddInt("vias", ended.vias)
            .AddInt("refusals", ended.refusals)
            .AddTexts("taken_out_nets", takenOut)
            .AddInts("new_vias", TraceViaIds(*m_store, ended.written)); // M7c, BACKLOG B438
        m_trace->Write(line);
    }

    // A `refusal` line for a piece the exact check refused: the piece, why, and what it came too near: each
    // wall with its kind, its pad if it is one, the clearance asked and by how many nm the piece is short; or
    // each piece of another net.
    void OnRefusal(const solvers::PassRefusal& refused) override
    {
        static constexpr std::array<std::string_view, 3> k_reasons = {"walls", "copper", "own_via"};
        const model::Board& model = m_plan->GetModelConst();
        std::vector<TraceLine> hits;
        if (refused.reason == solvers::RefusalReason::k_Walls) {
            for (const solvers::WallHit& hit :
                 solvers::WallHitsOf(refused.piece, *m_walls, m_plan->GetFactsConst())) {
                const model::Wall& wall = m_walls->walls[hit.wall];
                TraceLine& one = hits.emplace_back();
                one.AddText("kind", model::WallKindName(wall.kind))
                    .AddText("pad", wall.pad ? TracePadName(model, *wall.pad) : std::string())
                    .AddInt("clearance_nm", hit.clearanceNm)
                    .AddInt("short_nm", hit.shortNm)
                    .AddFlag("hole_to_hole", hit.isHoleToHole);
            }
        }
        for (const solvers::SearchCopper& other : refused.tooNear) {
            hits.push_back(PieceLine(other).AddText(
                "net", model.GetDesignConst().netNames[other.net.value_or(model::NetIndex{}).value]));
        }
        TraceLine line = TraceConnection("refusal", *m_plan, refused.connection);
        line.AddInt("pass", refused.pass)
            .AddText("move", MoveName(refused.move))
            .AddText("why", k_reasons.at(static_cast<std::size_t>(refused.reason)))
            .AddObject("piece", PieceLine(refused.piece))
            .AddObjects("hits", hits);
        m_trace->Write(line);
    }

private:
    // A piece's kind, layer (an index into the facts' copper layers; a via: -1), ends and width.
    [[nodiscard]] static TraceLine PieceLine(const solvers::SearchCopper& piece)
    {
        const bool isVia = piece.kind == solvers::CopperKind::k_Via;
        TraceLine line;
        line.AddText("kind", isVia ? "via" : "track")
            .AddInt("layer", isVia ? -1 : static_cast<std::int64_t>(piece.layer))
            .AddInt("ax_nm", piece.a.x.GetValue())
            .AddInt("ay_nm", piece.a.y.GetValue())
            .AddInt("bx_nm", piece.b.x.GetValue())
            .AddInt("by_nm", piece.b.y.GetValue())
            .AddInt("width_nm", piece.widthNm.GetValue());
        return line;
    }

    LoomTrace* m_trace; // never null
    const LoomPlan* m_plan;
    const model::RoutingWalls* m_walls;
    const solvers::RouteCopper* m_store;
};

// M7b-T11: the store a route draws on, holding the plan's fixed copper (the board's own, kept) from the
// start, under the first numbers.
solvers::RouteCopper StoreWithFixed(const LoomPlan& plan, const model::RoutingWalls& walls)
{
    solvers::RouteCopper store(plan.GetModelConst(), plan.GetFactsConst(), &walls);
    for (const solvers::SearchCopper& piece : plan.GetFixedConst()) {
        static_cast<void>(store.Add(piece));
    }
    return store;
}

// The tried connections `store` doesn't join, ascending.
std::vector<std::uint32_t> LeftOf(const Work& work, const solvers::RouteCopper& store)
{
    std::vector<std::uint32_t> left;
    for (std::uint32_t c = 0; c < work.connections.size(); ++c) {
        if (work.isTried[c] != 0 && !store.AreJoined(work.connections[c].from, work.connections[c].to)) {
            left.push_back(c);
        }
    }
    return left;
}

// How the three steps on our own copper ended: whether all of them ran to their end, the time from `start`
// to the first pass's end, and the reason if the whole route must stop.
struct StepsEnd
{
    bool isAllDone = false;
    double firstMs = 0.0;
    std::optional<ErrorInfo> reason;
};

// The first pass, the passes and the via clean-up, each with a `stage` line for the trace (its time and what
// it left). A step that is stopped ends the work. A cancel, or the time running out before every connection
// had its try, stops the whole route (the reason); a stop for time after that only cuts the work short.
StepsEnd RunSteps(solvers::RoutePasses& passes, const StopCheck& stop, const Clock::time_point start,
                  LoomTrace* const trace)
{
    StepsEnd end;
    std::optional<ErrorInfo> reason;
    const std::function<bool()> shouldStop = [&stop, &reason] {
        reason = stop();
        return reason.has_value();
    };
    const auto step = [&](const std::string_view name, const auto& run) {
        const Clock::time_point stepStart = Clock::now();
        const bool isDone = run();
        TraceStage(trace, name, MsSince(stepStart), passes.GetLeft());
        return isDone;
    };
    const bool isFirstDone = step("first_pass", [&] { return passes.RunFirstPass(shouldStop); });
    end.firstMs = MsSince(start);
    end.isAllDone = isFirstDone && step("passes", [&] { return passes.RunPasses(shouldStop); }) &&
                    step("clean_up", [&] { return passes.RunCleanUp(shouldStop); });
    if (reason.has_value() &&
        (reason.value_or(ErrorInfo{}).code != error_code::k_routerTimeout || !isFirstDone)) {
        end.reason = std::move(reason);
    }
    return end;
}

// M7b-T12: one `moves` line for the trace when the drawing on our own copper ends: what "drawn again at
// once" did, and how often the memory of crowded places rose. (The route report has no field for these yet.)
void TraceMoves(LoomTrace* const trace, const solvers::RoutePasses& passes)
{
    if (trace == nullptr) {
        return;
    }
    const solvers::PassCounts& counts = passes.GetCounts();
    TraceLine line("moves");
    line.AddInt("lay_again_tries", counts.layAgainTries)
        .AddInt("laid_again", counts.laidAgain)
        .AddInt("memory_raised", passes.GetMemoryConst().GetTotal());
    trace->Write(line);
}

// The passes' and the fallback's counts into the route's. KiCad's router's clock limits can fire in the
// fallback only: counted (0 if it never ran) when asked, else -1.
void AddCounts(LoomStats& stats, const solvers::PassCounts& counts, const FallbackCounts& fallback,
               const bool isCountingTimeLimits)
{
    stats.drawnPlanned += counts.drawnFirst;
    stats.drawnRipUp += counts.drawnInPasses;
    stats.ripUpPasses += counts.passes;
    stats.ripUpTries += counts.tries;
    stats.searchKept += counts.kept;
    stats.searchRefused += counts.tries - counts.kept;
    stats.searches += counts.searches;
    stats.ownCheckRefused += counts.ownCheckRefused;
    stats.refusedByWalls += counts.refusedByWalls;
    stats.refusedByCopper += counts.refusedByCopper;
    stats.refusedByOwnVia += counts.refusedByOwnVia;
    stats.viasCleaned += counts.viasCleaned;
    stats.fallbackTries += fallback.tries;
    stats.walkaroundLimitsFired =
        isCountingTimeLimits ? std::max<std::int64_t>(0, fallback.walkaroundLimitsFired) : -1;
    stats.shoveLimitsFired = isCountingTimeLimits ? std::max<std::int64_t>(0, fallback.shoveLimitsFired) : -1;
}

} // namespace

// Everything one route holds. The order matters: the job points at the work list and the walls, the exact
// check and the store at the walls, the passes at all of them.
struct OwnRoute::State
{
    BOARD* board;
    const LoomPlan* plan;
    LoomTrace* trace;
    Clock::time_point start = Clock::now();
    Work work;
    model::RoutingWalls walls;
    solvers::ShapeWalls exactCheck;
    solvers::PassJob job;
    solvers::RouteCopper store;
    PlacedJoins joins; // L1-V2: in the store and the walls before the passes are made
    solvers::RoutePasses passes;
    std::optional<TryTracer> tracer;
    DrawSwitches switches;
    FallbackCounts fallback;
    std::int64_t drawnFallback = 0;
    double firstMs = 0.0;
    double fallbackMs = 0.0;
    double drawMs = 0.0;   // Draw, from the making of the route (reading the walls) to its end
    double repairMs = 0.0; // every Repair
    bool isCutShort = false;
    std::vector<KeepClearRing> rings; // the rings put up so far

    State(BOARD& theBoard, const LoomPlan& thePlan, LoomTrace* const theTrace,
          const JoinSwitches& joinSwitches)
        : board(&theBoard), plan(&thePlan), trace(theTrace), work(thePlan),
          walls(kicad::ReadRoutingWalls(theBoard, thePlan.GetModelConst(), thePlan.GetFactsConst())),
          exactCheck(walls, thePlan.GetFactsConst()), job{work.connections,
                                                          work.isTried,
                                                          work.order,
                                                          work.ways,
                                                          thePlan.GetJobLayerIndices(),
                                                          thePlan.GetSearchViaNm(),
                                                          &walls,
                                                          thePlan.GetPassNm(),
                                                          thePlan.GetTakeOutNm(),
                                                          thePlan.GetMemoryNm()},
          store(StoreWithFixed(thePlan, walls)), joins(PlaceJoins(thePlan, walls, store, joinSwitches)),
          passes(thePlan.GetModelConst(), thePlan.GetFactsConst(), store, job, &exactCheck)
    {
        if (trace != nullptr) {
            tracer.emplace(*trace, *plan, walls, store);
            passes.SetObserver(&*tracer);
        }
    }
};

OwnRoute::OwnRoute(BOARD& board, const LoomPlan& plan, LoomTrace* const trace, const JoinSwitches& joins)
    : m_state(std::make_unique<State>(board, plan, trace, joins))
{
}

OwnRoute::~OwnRoute() = default;

std::optional<ErrorInfo> OwnRoute::Draw(const StopCheck& stop, const DrawSwitches& switches)
{
    State& state = *m_state;
    state.switches = switches;
    if (state.trace != nullptr) {
        TraceJoins(*state.trace, *state.plan, state.walls, state.store, state.joins);
    }
    const StepsEnd steps = RunSteps(state.passes, stop, state.start, state.trace);
    TraceMoves(state.trace, state.passes);
    if (steps.reason) {
        return steps.reason;
    }
    state.firstMs = steps.firstMs;
    state.isCutShort = !steps.isAllDone;
    // The fallback (LoomFallback.hpp): KiCad's router for what is left, only after all three steps, and only
    // if the job leaves it on.
    if (steps.isAllDone && switches.isFallbackOn) {
        const auto leftBefore = static_cast<std::int64_t>(LeftOf(state.work, state.store).size());
        const Clock::time_point fallbackStart = Clock::now();
        if (auto cancelled = DrawLeftWithKicad(*state.board, *state.plan, state.store, stop,
                                               switches.isCountingTimeLimits, state.fallback, state.trace)) {
            return cancelled;
        }
        state.fallbackMs = MsSince(fallbackStart);
        state.drawnFallback = leftBefore - static_cast<std::int64_t>(LeftOf(state.work, state.store).size());
        if (state.fallback.tries > 0) {
            TraceStage(state.trace, "fallback", state.fallbackMs, LeftOf(state.work, state.store));
        }
    }
    state.drawMs = MsSince(state.start);
    return std::nullopt;
}

std::optional<ErrorInfo> OwnRoute::Repair(const std::span<const KeepClearRing> rings, const StopCheck& stop,
                                          solvers::RoutePasses::RepairCounts& counts)
{
    State& state = *m_state;
    const std::vector<model::CopperLayer>& layers = state.plan->GetFactsConst().copperLayers;
    const std::size_t wallCount = state.walls.walls.size(); // the walls before this round's rings
    model::RoutingWalls added;                              // this round's rings alone
    for (const KeepClearRing& ring : rings) {
        const auto layer = std::ranges::find(layers, ring.layer, &model::CopperLayer::number);
        const bool isUp = std::ranges::any_of(state.rings, [&ring](const KeepClearRing& known) {
            return known.pad == ring.pad && known.layer == ring.layer;
        });
        if (isUp || layer == layers.end()) {
            continue;
        }
        state.rings.push_back(ring);
        // The ring is the pad's own copper on that layer again, with the ring's reach as its clearance.
        const std::uint64_t bit = std::uint64_t{1} << static_cast<std::size_t>(layer - layers.begin());
        for (std::size_t i = 0; i < wallCount; ++i) {
            const model::Wall copper = state.walls.walls[i]; // a copy: the list grows below
            if (copper.kind == model::WallKind::k_PadCopper && copper.pad == ring.pad &&
                (copper.layers & bit) != 0) {
                model::Wall wall = copper;
                wall.kind = model::WallKind::k_ThermalRing;
                wall.layers = bit;
                wall.clearanceNm = ring.reachNm;
                added.walls.push_back(wall);
                state.walls.walls.push_back(std::move(wall));
            }
        }
    }
    std::optional<ErrorInfo> reason;
    const std::function<bool()> shouldStop = [&stop, &reason] {
        reason = stop();
        return reason.has_value();
    };
    // Only copper too near a ring that is new in this round is taken out: what stands was checked against
    // every older wall when it was written (or, the fallback's, judged by KiCad's router).
    const solvers::ShapeWalls newRings(added, state.plan->GetFactsConst());
    const Clock::time_point repairStart = Clock::now();
    const bool isDone = state.passes.RunRepair(shouldStop, newRings, counts);
    const double repairMs = MsSince(repairStart);
    state.repairMs += repairMs;
    if (state.trace != nullptr) {
        TraceRepairRound(*state.trace, *state.plan, state.walls, added, counts);
    }
    TraceStage(state.trace, "repair", repairMs, LeftOf(state.work, state.store));
    if (reason && reason->code != error_code::k_routerTimeout) {
        return reason; // a cancel: the whole route stops
    }
    state.isCutShort = state.isCutShort || !isDone;
    return std::nullopt;
}

std::vector<kicad::TrackData> OwnRoute::Tracks() const
{
    std::vector<kicad::TrackData> tracks;
    for (const solvers::SearchCopper& piece : m_state->store.GetLive()) {
        // M7b-T11: the board's own copper stays on the board; only Loom's goes in (L1-V2: its joins too).
        if (!piece.isLocked || piece.isPourJoin) {
            tracks.push_back(ToTrack(piece, *m_state->plan));
        }
    }
    return tracks;
}

std::vector<kicad::TrackData> OwnRoute::PourVias() const
{
    return PourViasOf(m_state->joins, m_state->store, *m_state->plan);
}

void OwnRoute::ApplyPourCheck(const std::vector<std::uint8_t>& isJoined, const double ms,
                              const std::string_view note)
{
    State& state = *m_state;
    kernel::ApplyPourCheck(state.joins, state.store, isJoined, *state.plan, ms, note, state.trace);
}

void OwnRoute::SkipPourCheck(const char* const why) const
{
    kernel::SkipPourCheck(why, m_state->trace);
}

std::vector<std::uint32_t> OwnRoute::Left() const
{
    return LeftOf(m_state->work, m_state->store);
}

void OwnRoute::TraceEnd(LoomTrace& trace) const
{
    const State& state = *m_state;
    const LoomPlan& plan = *state.plan;
    for (const TraceLine& line :
         TraceFinalVias(state.store, plan.GetModelConst().GetDesignConst().netNames)) {
        trace.Write(line);
    }
    for (std::uint32_t c = 0; c < state.work.connections.size(); ++c) {
        TraceLine line = TraceConnection("final", plan, c);
        trace.Write(AddFinal(line, state.store, plan.GetFactsConst(), state.work.connections[c],
                             state.work.isTried[c] != 0, plan.PlannedVias(c)));
    }
    trace.Flush();
}

bool OwnRoute::IsCutShort() const noexcept
{
    return m_state->isCutShort || m_state->fallback.isCutShort;
}

bool OwnRoute::MayHaveHitTimeLimit() const noexcept
{
    return m_state->fallback.mayHaveHitTimeLimit;
}

void OwnRoute::Count(LoomStats& stats, RouteTiming& timing) const
{
    const State& state = *m_state;
    stats.notTried += std::ranges::count(state.work.isTried, std::uint8_t{0});
    AddCounts(stats, state.passes.GetCounts(), state.fallback, state.switches.isCountingTimeLimits);
    stats.noAccess +=
        state.passes.GetNoAccess(); // as the passes and any repair found them: a fallback try may join one
    stats.failed += static_cast<std::int64_t>(LeftOf(state.work, state.store).size());
    stats.drawnFallback += state.drawnFallback;
    stats.thermalRedrawnLeft = state.passes.GetRepairLeft();
    const auto fixedVias = std::ranges::count(state.plan->GetFixedConst(), solvers::CopperKind::k_Via,
                                              &solvers::SearchCopper::kind);
    stats.vias = state.store.GetViaCount() - fixedVias; // Loom's own vias only (M7b-T11)
    stats.isRipUpCutShort = state.isCutShort || state.fallback.isCutShort;
    CountJoins(state.joins, state.plan->GetFactsConst(), stats);
    timing.routerMs = state.drawMs;
    timing.firstPassMs = state.firstMs; // reading the walls included
    timing.retryMs = state.fallbackMs;
    timing.slowestShoveCallMs = state.fallback.slowestCallMs;
    timing.ripUpMs = state.drawMs - state.firstMs - state.fallbackMs; // the passes and the clean-up
    timing.thermalRepairMs = state.repairMs;
    timing.searchMs = state.passes.GetSearchMs();
}

} // namespace perfboard::kernel
