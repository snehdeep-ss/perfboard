// Session::RouteWithLoom (M7-T5, M7-T11): Loom's route, from the board at the head to its tracks, taken in as
// one ROUTE entry by ImportTracksRoute (SessionRouting.cpp).
//
// - The plan (M7-T11, LoomPlan.hpp): the routing facts, each net's shortest tree and the global router's plan
//   on the job's layers. A connection the board's layer rules or the job's layers leave no way is not tried
//   (RouterRun::netsNotTried).
// - The drawing (M7b-T8, Loom 2.0, ADR-0020 point 13; LoomPasses.hpp): on our own copper, with no KiCad's
//   router in it: the first pass (every connection once, in the plan's order: tight pads first, then the most
//   crowded, then the shortest), the passes (our own search goes through other nets' copper for a price that
//   rises pass by pass; that copper is taken out and tried again; the best drawing is kept) and the via
//   clean-up. Every path's copper passes our own exact check before it is written.
// - The fallback (LoomFallback.hpp): what that leaves gets one try by KiCad's router in shove mode, on its
//   copy loaded with our copper, only when the job turns it on (loomFallback, RouteRequest.hpp; off by
//   default, the user's Q18 a). With it off or nothing left, KiCad's router draws nothing (the trace's look
//   and the cross-check, when asked, still make one, but change no route). The journal entry says which it
//   was.
// - The board's own copper (M7b-T11, the M7b plan's T11 rule): with `keep` all of it, with `clear` the locked
//   only, goes into the store as fixed copper (LoomPlan.hpp): never taken out, a wall for other nets, joined
//   anywhere by its own. With `keep` the import keeps the board's tracks and adds only Loom's. Copper the
//   store can't hold (or ListTracks can't read) refuses the job: Loom never draws round copper it can't see.
//
// M7b-T2: with SessionOptions::loomTracePath set, the route writes a trace (LoomTrace.hpp): its stages, every
// try, the fallback's drawing tries, the vias and each connection's chain at the end (M7c), what Loom left;
// then, for each connection left, a look at it with nothing drawn (our search, and KiCad's router alone on
// its plan and with none, on a copy made after Loom's drawing is gone; LoomLook.hpp), and after the import
// KiCad's own list of what is left.
// The trace only reads: with it on, the route is the same, except that a route cut short by its time budget
// can stop at another place (the trace's work takes time, as a slower machine would). The trace never costs a
// route: a file that can't be written stops the trace, not the route, and the looks after the drawing catch
// what they throw (LoomTrace::Fail).
//
// - The thermal repair (M7b-T10b, LoomThermal.hpp): on a board where a pad joins a pour by a thermal relief,
//   the finished drawing is taken in on trial, KiCad's own count says which pads it starves, and the trial is
//   undone exactly; a starved pad gets a keep-clear ring and the copper too near it is drawn again (at most 3
//   times). A trial adds no journal entry. One that can't be taken back exactly marks the session broken.
//
// Between connections it looks at cancel and the time budget. Loom draws on its own copy (ADR-0020) and the
// thermal repair's trials are undone, so stopping leaves the board as it was; only a time stop in the search
// passes, the via clean-up or a repair keeps the best drawing so far (B334). Every route's journal entry says
// whether a call into KiCad's router ran as long as one of its clock limits (M7-T12b: false means no limit
// changed the route); check runs also count the limits fired (SessionOptions::isCountingTimeLimits).
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/LoomDraw.hpp"
#include "perfboard/kernel/LoomLook.hpp"
#include "perfboard/kernel/LoomPasses.hpp"
#include "perfboard/kernel/LoomPlan.hpp"
#include "perfboard/kernel/LoomPour.hpp"
#include "perfboard/kernel/LoomPourCheck.hpp"
#include "perfboard/kernel/LoomThermal.hpp"
#include "perfboard/kernel/LoomTrace.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/LoomCrossCheck.hpp"
#include "perfboard/kicad/SpecctraRouter.hpp"
#include "perfboard/kicad/ThermalJoins.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::kernel {

namespace {

using Clock = std::chrono::steady_clock;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// Each allowed layer must be one of the board's copper layers (M7-T5), named once (M7-T6): so the list is
// never longer than the board's copper layers, which the journal reads back (JsonRoute.cpp), and a connection
// never tries the same layer twice.
std::optional<ErrorInfo> CheckCopperLayers(const std::vector<std::int32_t>& layers, BOARD& board)
{
    const kicad::BoardInspector inspector(board);
    const std::vector<kicad::BoardInspector::BoardLayer> boardLayers = inspector.ListLayers();
    for (auto layer = layers.begin(); layer != layers.end(); ++layer) {
        if (std::find(layers.begin(), layer, *layer) != layer) {
            return ErrorInfo{std::string(error_code::k_invalidJob),
                             "allowed_layers: " + std::to_string(*layer) + " is named twice",
                             {},
                             "name each layer once, in the order Loom should try them"};
        }
    }
    for (const std::int32_t layer : layers) {
        const bool isCopper =
            std::ranges::any_of(boardLayers, [&](const kicad::BoardInspector::BoardLayer& known) {
                return known.isCopper && known.number == layer;
            });
        if (!isCopper) {
            return ErrorInfo{std::string(error_code::k_invalidJob),
                             "allowed_layers: " + std::to_string(layer) +
                                 " isn't one of the board's copper layers",
                             {},
                             "use KiCad's layer numbers: F.Cu 0, B.Cu 2, In1.Cu 4, In2.Cu 6, ..."};
        }
    }
    return std::nullopt;
}

// M7b-T11: why the board's copper can't be kept, as the job's refusal (the rule's point 2).
ErrorInfo CantKeep(const std::string& why)
{
    return {std::string(error_code::k_invalidJob),
            "Loom can't hold the board's own copper: " + why,
            {},
            std::string("clear the tracks (clear_existing), or use router \"") + k_freeroutingName + "\""};
}

// M7b-T11: the board's copper the route keeps: with `keep` all of it, with `clear` the locked only (it stays
// on the board through the import). An item ListTracks can't read is the job's refusal.
std::optional<ErrorInfo> ReadKept(const kicad::BoardEditor& editor, const kicad::ExistingTracks existing,
                                  std::vector<kicad::TrackData>& kept)
{
    try {
        kept = editor.ListTracks();
    } catch (const core::EngineException& error) {
        if (error.GetCode() != core::ErrorCode::k_OutOfRange) {
            throw;
        }
        return CantKeep(error.what());
    }
    if (existing == kicad::ExistingTracks::k_Clear) {
        std::erase_if(kept, [](const kicad::TrackData& track) { return !track.isLocked; });
    }
    return std::nullopt;
}

// What Loom checks on the board before it plans: the job's layers, and the board's copper it keeps (`kept`).
std::optional<ErrorInfo> CheckBoardForLoom(const std::vector<std::int32_t>& layers, BOARD& board,
                                           const kicad::BoardEditor& editor,
                                           const kicad::ExistingTracks existing,
                                           std::vector<kicad::TrackData>& kept)
{
    if (auto bad = CheckCopperLayers(layers, board)) {
        return bad;
    }
    return ReadKept(editor, existing, kept);
}

ErrorInfo Cancelled(std::string message)
{
    return {std::string(error_code::k_jobCancelled),
            std::move(message),
            {},
            "nothing was changed; run the job again"};
}

ErrorInfo TimedOut(std::string message)
{
    return {std::string(error_code::k_routerTimeout),
            std::move(message),
            {},
            "nothing was changed; give the job a larger time_budget_ms"};
}

// Asked between tries: a cancel, or the job's time budget (0: none) run out since `start`.
StopCheck StopOn(const std::atomic<bool>* const cancel, const std::int32_t timeBudgetMs,
                 const Clock::time_point start)
{
    return [cancel, timeBudgetMs, start]() -> std::optional<ErrorInfo> {
        if (cancel != nullptr && cancel->load()) {
            return Cancelled("cancelled while Loom was drawing");
        }
        if (timeBudgetMs > 0 && MsSince(start) > timeBudgetMs) {
            return TimedOut("Loom passed the job's time budget");
        }
        return std::nullopt;
    };
}

// One trial of the thermal check: `tracks` are taken in as the real import will take them in at `revision`
// (the board's own tracks cleared, the pours refilled), KiCad's count of every joined pad's spokes is read,
// and the trial is undone (also when the count fails). If the undo fails or is not exact, the board has
// changed with no journal entry: `isBroken` (the session's) is set before the error goes on, as a dry run
// does (Session.cpp). Tracks the import refuses give no starved pad: nothing changed, and the real import
// reports them.
std::vector<kicad::StarvedPad> StarvedOnTrial(BOARD& board, const model::Board& model,
                                              kicad::BoardEditor& editor,
                                              const std::span<const kicad::ThermalJoin> joins,
                                              const std::vector<kicad::TrackData>& tracks,
                                              const std::uint64_t loadHash, const std::uint64_t revision,
                                              const kicad::ExistingTracks existing, bool& isBroken)
{
    return ReadOnTrial(
               editor, tracks, loadHash, revision, existing, isBroken,
               [&board, &model, joins] { return kicad::FindStarvedPads(board, model, joins); },
               "Loom's thermal check: the trial import was not undone exactly")
        .value_or(std::vector<kicad::StarvedPad>());
}

// M7b-T10b (LoomThermal.hpp, the M7b plan's T10b rule, point 2): KiCad's own answer to "which pads does this
// drawing starve?", by a trial import (StarvedOnTrial). Each starved pad comes back as the ring to keep
// clear round it: the pour's thermal gap, twice its smallest width and its clearance (the rule's point 3).
// No check at all (an empty function) on a board where no pad joins a pour by a thermal relief. `isBroken`
// is the session's flag and must outlive the check. Reading the board's thermal joins takes time too: it
// goes into `readMs`.
// NOLINTBEGIN(bugprone-easily-swappable-parameters): the load's hash then the revision, as ImportTracks
StarvedCheck MakeStarvedCheck(BOARD& board, const model::Board& model, kicad::BoardEditor& editor,
                              const std::uint64_t loadHash, const std::uint64_t revision,
                              const kicad::ExistingTracks existing, bool& isBroken, double& readMs)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    const Clock::time_point start = Clock::now();
    std::vector<kicad::ThermalJoin> joins = kicad::ReadThermalJoins(board, model);
    readMs = MsSince(start);
    if (joins.empty()) {
        return {};
    }
    return [&board, &model, &editor, loadHash, revision, existing, &isBroken,
            joins = std::move(joins)](const std::vector<kicad::TrackData>& tracks) {
        std::vector<KeepClearRing> rings;
        for (const kicad::StarvedPad& pad :
             StarvedOnTrial(board, model, editor, joins, tracks, loadHash, revision, existing, isBroken)) {
            const auto join = std::ranges::find_if(joins, [&pad](const kicad::ThermalJoin& known) {
                return known.pad == pad.pad && known.layer == pad.layer;
            });
            if (join != joins.end()) {
                rings.push_back({pad.pad, pad.layer,
                                 join->gapNm + join->minWidthNm + join->minWidthNm + join->clearanceNm});
            }
        }
        return rings;
    };
}

// The checks the drawing asks KiCad (each empty: none), and the joins' switches (L1-V2).
struct Checks
{
    StarvedCheck starved;
    PourCheck pour;
    JoinSwitches joins;
};

// What the drawing gives the journal entry: the tracks, and whether a clock limit of KiCad's router may have
// fired (kicad::RouterRun).
struct LoomDrawn
{
    std::vector<kicad::TrackData> tracks;
    bool mayHaveHitTimeLimit = false;
    std::vector<std::uint32_t> left; // M7b-T2: the connections left, only while the trace is on
};

// The drawing (the file's header): the first pass, the passes, the via clean-up and the fallback; the tracks
// and whether a limit of KiCad's router may have fired into `drawn`, the counts into `stats` (the limits
// fired too, if `switches.isCountingTimeLimits`), the times into `timing`. The reason to stop, if one came
// (then nothing was drawn for good: the board is unchanged).
std::optional<ErrorInfo> DrawAll(BOARD& board, const LoomPlan& plan, const DrawSwitches& switches,
                                 const Checks& checks, const StopCheck& stop, LoomStats& stats,
                                 RouteTiming& timing, LoomDrawn& drawn, LoomTrace* trace)
{
    const StarvedCheck& starved = checks.starved;
    // M7b-T8, Loom 2.0 (ADR-0020 point 13): every pass on our own copper (LoomPasses.hpp). KiCad's router
    // draws only in the fallback, for what the passes leave (LoomFallback.hpp). L1-V2: the power and ground
    // joins are placed first (LoomPour.hpp).
    OwnRoute route(board, plan, trace, checks.joins);
    if (auto reason = route.Draw(stop, switches)) {
        return reason;
    }
    // M7b-T10b: pads whose thermal relief the drawing starves are repaired (LoomThermal.hpp), on a board
    // that has such pads (`starved` is empty on any other) and if the drawing was not cut short for time.
    ThermalCounts thermal;
    const bool isChecking = starved && !route.IsCutShort();
    if (isChecking) {
        if (auto reason = RepairStarvedPads(route, starved, stop, thermal, trace)) {
            return reason;
        }
    }
    // L1-V2 (LoomPourCheck.hpp, the M7c design's point 6): one trial asks KiCad which join vias its fill
    // joins; what it did not join is taken out or cut back. A cancel before or during it refuses the route.
    if (auto reason = CheckPours(route, checks.pour, stop, timing)) {
        return reason;
    }
    route.Count(stats, timing);
    stats.thermalStarved = isChecking ? thermal.starvedFirst : -1; // -1: no check was made
    stats.thermalLeft = isChecking ? thermal.starvedLeft : -1;
    stats.thermalRounds = thermal.rounds;
    stats.thermalRedrawn = thermal.redrawn;
    timing.thermalCheckMs += thermal.checkMs; // on top of reading the thermal joins (MakeStarvedCheck)
    if (trace != nullptr) {
        route.TraceEnd(*trace);    // M7c, BACKLOG B438: the vias and chains that stand
        drawn.left = route.Left(); // the look at them comes once this drawing is gone (LoomLook.hpp)
    }
    drawn.tracks = route.Tracks();
    drawn.mayHaveHitTimeLimit = route.MayHaveHitTimeLimit(); // only the fallback has such limits in play
    return std::nullopt;
}

// M7b-T7: the cross-check of a finished route; if it fails, the failure is reported in its place and the
// route stands (as the trace's look does).
kicad::CrossCheck CrossCheckSafely(BOARD& board, const std::vector<kicad::TrackData>& tracks,
                                   const kicad::ExistingTracks existing)
{
    try {
        return kicad::CrossCheckRoute(board, tracks, existing);
    } catch (const std::exception& error) {
        kicad::CrossCheck failed;
        failed.error = error.what();
        return failed;
    }
}

// The import's result with Loom's times (the refill's from the import) and counts, and the whole time since
// `start`.
RouteResult WithLoomCounts(RouteResult imported, RouteTiming timing, const LoomStats& stats,
                           const Clock::time_point start)
{
    timing.refillMs = imported.timing.refillMs; // ImportTracksRoute's
    imported.timing = timing;
    imported.loom = stats;
    imported.apply.durationMs = MsSince(start);
    return imported;
}

// A `route_stopped` line for the trace, if it is on.
void TraceStopped(std::optional<LoomTrace>& trace, const ErrorInfo& stop)
{
    if (trace) {
        trace->Write(TraceLine("route_stopped").AddText("code", stop.code));
    }
}

// Loom's run as its journal entry keeps it.
kicad::RouterRun LoomRun(const RouteRequest& request, const LoomPlan& plan, const LoomDrawn& drawn)
{
    kicad::RouterRun run;
    run.router = k_loomName;
    run.version = k_loomVersion;
    run.existing = plan.GetExisting(); // M7b-T11: keep or clear
    run.allowedLayers = request.allowedLayers;
    run.rulesLeftToDrc = plan.GetRulesLeftToDrc();
    run.netsNotTried = plan.NetsNotTried();
    run.mayHaveHitTimeLimit = drawn.mayHaveHitTimeLimit;
    run.loomFallback = IsLoomFallbackOn(request);
    run.outputSha256 = kicad::Sha256Hex(TracksText(drawn.tracks));
    return run;
}

// What the checks need of the session: the board, its model and editor, the import's load hash and revision,
// keep or clear, and the session's broken flag (all must outlive the checks).
struct CheckInputs
{
    BOARD* board = nullptr;
    const model::Board* model = nullptr;
    kicad::BoardEditor* editor = nullptr;
    std::uint64_t loadHash = 0;
    std::uint64_t revision = 0;
    kicad::ExistingTracks existing = kicad::ExistingTracks::k_Clear;
    bool* isBroken = nullptr;
};

// The checks the drawing asks KiCad, and the joins' switches, by the session's options (DrawAll's Checks).
// Reading the board's thermal joins takes time: it goes into `thermalReadMs`.
Checks MakeChecks(const CheckInputs& in, const SessionOptions& options, const bool isTracing,
                  double& thermalReadMs)
{
    Checks checks;
    if (options.isRepairingThermals) {
        checks.starved = MakeStarvedCheck(*in.board, *in.model, *in.editor, in.loadHash, in.revision,
                                          in.existing, *in.isBroken, thermalReadMs);
    }
    checks.joins = {.isPlacing = options.isJoiningPours,
                    .isPlanning = options.isJoiningPours || isTracing,
                    .isFailingForTests = options.isFailingPourJoinsForTests};
    if (options.isJoiningPours) {
        checks.pour =
            MakePourCheck(*in.board, *in.editor, in.loadHash, in.revision, in.existing, *in.isBroken);
    }
    return checks;
}

} // namespace

RouteResult Session::RouteWithLoom(const RouteRequest& request, const std::atomic<bool>* cancel)
{
    const Clock::time_point start = Clock::now();
    RouteResult out;
    out.apply.newRevision = GetHeadRevision();
    out.apply.metrics = m_metrics;
    out.apply.pours = GetPourAgeConst();
    const auto refuse = [&out, start](ErrorInfo error) {
        out.apply.transactionError = std::move(error);
        out.apply.durationMs = MsSince(start);
        return out;
    };
    BOARD& board = m_loader->GetBoard();
    const kicad::ExistingTracks existing = ExistingTracksOf(request); // keep or clear: CheckRouter
    std::vector<kicad::TrackData> kept;
    if (auto bad = CheckBoardForLoom(request.allowedLayers, board, *m_editor, existing, kept)) {
        return refuse(*std::move(bad));
    }
    const StopCheck stopReason = StopOn(cancel, request.timeBudgetMs, start);
    RouteTiming timing;
    LoomStats stats;
    Clock::time_point stageStart = Clock::now();
    const LoomPlan plan(board, m_model, request.allowedLayers, m_options.loomPrices, kept, existing);
    timing.planMs = MsSince(stageStart);
    if (!plan.GetFixedProblem().empty()) { // seen after the plan is made: rare, and the cost only then
        return refuse(CantKeep(plan.GetFixedProblem()));
    }
    plan.CountPlan(stats);
    const DrawSwitches switches{.isFallbackOn = IsLoomFallbackOn(request),
                                .isCountingTimeLimits = m_options.isCountingTimeLimits};
    std::optional<LoomTrace> trace =
        OpenTrace(m_options, plan, timing.planMs, switches.isFallbackOn); // M7b-T2: off by default
    LoomDrawn drawn;
    const Checks checks = MakeChecks({&board, &m_model, m_editor.get(), m_header.loadFingerprint.hash,
                                      GetHeadRevision() + 1, existing, &m_isBroken},
                                     m_options, trace.has_value(), timing.thermalCheckMs);
    if (auto stop = DrawAll(board, plan, switches, checks, stopReason, stats, timing, drawn,
                            trace ? &*trace : nullptr)) {
        TraceStopped(trace, *stop);
        return refuse(*std::move(stop));
    }
    if (m_options.isCrossCheckingLoom) { // M7b-T7: DrawAll's DetailRouter (the fallback's) is gone by now
        stats.crossCheck = CrossCheckSafely(board, drawn.tracks, existing);
    }
    if (trace && !drawn.left.empty()) {
        LookOnEmptyBoardSafely(board, plan, drawn.left, *trace);
    }
    stageStart = Clock::now();
    RouteResult imported = ImportTracksRoute(LoomRun(request, plan, drawn), drawn.tracks, request.intent,
                                             request.expectRevision);
    timing.importMs = MsSince(stageStart);
    if (trace) {
        TraceKicadLeftSafely(
            *trace, [this] { return ViewUnrouted(); }, stats.failed,
            imported.report ? imported.report->run.outputSha256 : std::string());
    }
    return WithLoomCounts(std::move(imported), timing, stats, start);
}

} // namespace perfboard::kernel
