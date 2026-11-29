// Session::Route and Session::ImportRoute (D1-T13): Freerouting on the board, and the session it gives as one
// ROUTE entry; with the router "loom" (M7-T5), ImportTracksRoute: Loom's tracks as one ROUTE entry (Loom's
// drawing itself is SessionLoom.cpp's). In its own file, like SessionPlacement.cpp.
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/KicadThreads.hpp"
#include "perfboard/kicad/SpecctraRouter.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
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

// What every ROUTE entry needs, from Route and from ImportRoute: the branch, the expected revision, the
// intent.
std::optional<ErrorInfo> CheckEntry(const std::string& branchId,
                                    const std::optional<std::uint64_t> expectRevision,
                                    const std::string& intent, const std::uint64_t head)
{
    if (auto problem = CheckBranchAndRevision(branchId, expectRevision, head)) {
        return problem;
    }
    if (intent.size() > k_maxTextBytes) {
        return ErrorInfo{std::string(error_code::k_textTooLong),
                         "intent is longer than " + std::to_string(k_maxTextBytes) + " bytes",
                         {},
                         "shorten the intent"};
    }
    return std::nullopt;
}

// The router a request names, and the fields only one router takes (M7-T5).
std::optional<ErrorInfo> CheckRouter(const RouteRequest& request)
{
    const bool isLoom = request.router == k_loomName;
    if (!isLoom && request.router != k_freeroutingName) {
        return ErrorInfo{std::string(error_code::k_invalidJob),
                         "unknown router '" + request.router + "'",
                         {},
                         std::string("router is \"") + k_loomName + "\" (the default) or \"" +
                             k_freeroutingName + "\""};
    }
    if (!isLoom && !request.allowedLayers.empty()) {
        return ErrorInfo{std::string(error_code::k_unsupportedField),
                         "allowed_layers: Freerouting can't be told the layers",
                         {},
                         std::string("router: \"") + k_loomName + "\" keeps to the allowed layers"};
    }
    if (!isLoom && request.loomFallback.has_value()) {
        return ErrorInfo{std::string(error_code::k_unsupportedField),
                         "loom_fallback: Freerouting has no fallback",
                         {},
                         std::string("leave loom_fallback out, or use router \"") + k_loomName + "\""};
    }
    if (isLoom && request.maxPasses != 0) {
        return ErrorInfo{std::string(error_code::k_unsupportedField),
                         "max_passes is Freerouting's pass budget",
                         {},
                         std::string("leave max_passes out (Loom's safety stop is time_budget_ms), or use "
                                     "router \"") +
                             k_freeroutingName + "\""};
    }
    if (isLoom && ExistingTracksOf(request) == kicad::ExistingTracks::k_RipUp) { // M7b-T11; B369
        return ErrorInfo{std::string(error_code::k_invalidJob),
                         "Loom keeps or clears the board's own tracks, but never rips them up",
                         {},
                         std::string("use router \"") + k_freeroutingName +
                             "\" to rip them up, or leave allow_rip_up out (keep) or set clear_existing"};
    }
    return std::nullopt;
}

// The request's own checks, made before Freerouting starts.
std::optional<ErrorInfo> CheckRequest(const RouteRequest& request, const std::uint64_t head)
{
    if (auto problem = CheckEntry(request.branchId, request.expectRevision, request.intent, head)) {
        return problem;
    }
    if (request.maxPasses < 0 || request.maxPasses > k_maxRoutePasses) {
        return ErrorInfo{std::string(error_code::k_invalidJob),
                         "max_passes must be 0 to " + std::to_string(k_maxRoutePasses),
                         {},
                         "0 leaves Freerouting its own budget (100 passes)"};
    }
    if (request.timeBudgetMs < 0 || request.timeBudgetMs > k_maxRouteBudgetMs) {
        return ErrorInfo{std::string(error_code::k_invalidJob),
                         "time_budget_ms must be 0 to " + std::to_string(k_maxRouteBudgetMs),
                         {},
                         "0 means no time budget"};
    }
    return CheckRouter(request);
}

// The connections a board needs: each net's pads less one, added up (what its ratsnest shows with no copper).
std::int64_t ConnectionCount(const model::Board& board)
{
    std::int64_t connections = 0;
    for (std::uint32_t net = 0; net < board.NetCount(); ++net) {
        const std::size_t pads = board.GetNetPads({net}).size();
        connections += pads > 1 ? static_cast<std::int64_t>(pads) - 1 : 0;
    }
    return connections;
}

// A route's report, the board `before` and `after` the session: after = before while KiCad hasn't taken it in
// (a refused session leaves the board as it was).
RouteReport ReportOf(const kicad::RouterRun& run, const std::int64_t connections,
                     const kicad::BoardMetrics& before, const kicad::BoardMetrics& after)
{
    RouteReport report;
    report.run = run;
    report.connections = connections;
    report.unroutedBefore = before.unconnected;
    report.unroutedAfter = after.unconnected;
    report.routedLength = after.routedLength;
    report.vias = after.vias;
    return report;
}

ErrorInfo RouterFailed(std::string message)
{
    return {std::string(error_code::k_routerFailed), std::move(message), {}, "nothing was changed"};
}

// What a run that gave no session answers; the board was not changed.
ErrorInfo RouterError(const kicad::RouterResult& routed)
{
    switch (routed.outcome) {
    case kicad::RouterOutcome::k_Unavailable:
        return {std::string(error_code::k_routerUnavailable), routed.message, {}, routed.hint};
    case kicad::RouterOutcome::k_TimedOut:
        return {std::string(error_code::k_routerTimeout),
                routed.message,
                {},
                "nothing was changed; give the job a larger time_budget_ms or fewer max_passes"};
    case kicad::RouterOutcome::k_Cancelled:
        return {std::string(error_code::k_jobCancelled),
                routed.message,
                {},
                "nothing was changed; run the job again"};
    case kicad::RouterOutcome::k_Routed:
    case kicad::RouterOutcome::k_Failed:
        break;
    }
    return RouterFailed(routed.message);
}

} // namespace

RouteResult Session::Route(const RouteRequest& request, const std::atomic<bool>* cancel)
{
    CheckUsable();
    kicad::SizeKicadThreadPool(kicad::ThreadUse::k_All); // M5-T7a: a scoped DRC may have left the pool small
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
    if (auto problem = CheckRequest(request, GetHeadRevision())) {
        return refuse(*std::move(problem));
    }
    if (auto refused = CheckItemIdsAndRoom()) {
        return refuse(*std::move(refused));
    }
    if (request.router == k_loomName) {
        return RouteWithLoom(request, cancel);
    }
    const kicad::RouterResult routed = kicad::RunFreerouting(
        m_loader->GetBoard(),
        {m_options.routerLauncher, request.maxPasses, request.timeBudgetMs, ExistingTracksOf(request)},
        cancel);
    out.timing.exportMs = routed.exportMs;
    out.timing.routerMs = routed.routerMs;
    if (routed.outcome != kicad::RouterOutcome::k_Routed) {
        return refuse(RouterError(routed));
    }
    if (cancel != nullptr && cancel->load()) { // cancelled just as Freerouting ended: its session is dropped
        return refuse({std::string(error_code::k_jobCancelled),
                       "cancelled after Freerouting finished",
                       {},
                       "nothing was changed; run the job again"});
    }
    const Clock::time_point importStart = Clock::now();
    RouteResult imported =
        ImportRoute(routed.run, routed.sessionText, request.intent, request.expectRevision);
    imported.timing.exportMs = routed.exportMs; // ImportRoute set the refill's time
    imported.timing.routerMs = routed.routerMs;
    imported.timing.importMs = MsSince(importStart);
    imported.apply.durationMs = MsSince(start);
    return imported;
}

RouteResult Session::ImportRoute(const kicad::RouterRun& run, const std::string& session,
                                 const std::string& intent, const std::optional<std::uint64_t> expectRevision)
{
    CheckUsable();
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
    if (auto problem = CheckEntry({}, expectRevision, intent, GetHeadRevision())) {
        return refuse(*std::move(problem));
    }
    if (auto refused = CheckItemIdsAndRoom()) {
        return refuse(*std::move(refused));
    }
    if (kicad::Sha256Hex(session) != run.outputSha256) { // a journal file changed by hand, or a wrong run
        return refuse(RouterFailed("the session text doesn't match the sha256 its router run recorded"));
    }
    const std::int64_t connections = ConnectionCount(m_model);
    out.report = ReportOf(run, connections, m_metrics, m_metrics); // what KiCad made of it follows
    out.report->stackedVias = m_editor->CountStackedVias();        // the board as it is, if KiCad refuses
    // The new entry's revision names its created items (kicad::EngineItemId).
    const std::uint64_t revision = GetHeadRevision() + 1;
    kicad::RoutingResult imported;
    try {
        imported = m_editor->ImportRouting(session, m_header.loadFingerprint.hash, revision, run.existing);
    } catch (const core::EngineException& error) {
        if (error.GetCode() != core::ErrorCode::k_InvalidArgument) {
            m_isBroken = true; // M5-T10's review: the board matches no revision any more
            throw;             // KiCad failed inside the edit: a bug, not the caller's (Zone B)
        }
        return refuse(RouterFailed(std::string("KiCad can't take the routing session in: ") + error.what()));
    } catch (...) {
        m_isBroken = true; // anything else thrown from inside KiCad's edit
        throw;
    }
    out.report = ReportOf(run, connections, m_metrics, imported.metrics);
    out.report->createdItems = imported.createdItems;
    out.report->removedItems = imported.removedItems;
    out.report->sessionItemsSkipped = imported.sessionItemsSkipped;
    out.report->stackedVias = m_editor->CountStackedVias();
    out.timing.refillMs = imported.zoneFillMs;
    JournalEntry entry;
    entry.intent = intent;
    entry.expectRevision = expectRevision;
    entry.router = run;
    entry.session = session;
    out.apply = CommitRoute(std::move(entry), imported, revision);
    out.apply.durationMs = MsSince(start);
    return out;
}

ApplyResult Session::CommitRoute(JournalEntry entry, const kicad::RoutingResult& imported,
                                 const std::uint64_t revision)
{
    entry.kind = JournalEntry::Kind::k_Route;
    entry.undo.emplace_back(RoutingStep{kicad::Summarize(imported.record), imported.record});
    entry.fingerprint = EntryFingerprint();
    ApplyResult apply;
    apply.newRevision = m_journal.Append(std::move(entry));
    PB_ASSERT_ALWAYS(apply.newRevision == revision, "Session::CommitRoute: the entry got another revision");
    apply.isCommitted = true;
    apply.metrics = imported.metrics;
    apply.metricsDelta = MetricsChange(imported.metrics, m_metrics);
    m_metrics = imported.metrics;
    // M5-T9: a route refills every pour; the copper changed, which a scoped check can't follow (B262).
    m_pourAges.push_back({.hasPours = GetPourAgeConst().hasPours,
                          .filledAtRevision = apply.newRevision,
                          .staleSince = std::nullopt});
    apply.pours = GetPourAgeConst();
    m_findings.Forget();
    return apply;
}

RouteResult Session::ImportTracksRoute(const kicad::RouterRun& run,
                                       const std::vector<kicad::TrackData>& tracks, const std::string& intent,
                                       const std::optional<std::uint64_t> expectRevision)
{
    CheckUsable();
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
    if (auto problem = CheckEntry({}, expectRevision, intent, GetHeadRevision())) {
        return refuse(*std::move(problem));
    }
    if (auto refused = CheckItemIdsAndRoom()) {
        return refuse(*std::move(refused));
    }
    if (kicad::Sha256Hex(TracksText(tracks)) != run.outputSha256) { // a journal file changed by hand
        return refuse(RouterFailed("the track list doesn't match the sha256 its router run recorded"));
    }
    if (run.existing == kicad::ExistingTracks::k_RipUp) { // Loom keeps or clears (M7b-T11, ADR-0020 point 6)
        return refuse(RouterFailed("a Loom run must keep or clear the board's tracks ('existing': 'keep' or "
                                   "'clear')"));
    }
    const std::int64_t connections = ConnectionCount(m_model);
    const std::uint64_t revision = GetHeadRevision() + 1; // names the created items (kicad::EngineItemId)
    kicad::RoutingResult imported;
    try {
        imported = m_editor->ImportTracks(tracks, m_header.loadFingerprint.hash, revision, run.existing);
    } catch (const core::EngineException& error) {
        if (!kicad::IsImportRefusal(error.GetCode())) {
            m_isBroken = true; // M5-T10's review: the board matches no revision any more
            throw;             // KiCad failed inside the edit: a bug, not the caller's (Zone B)
        }
        return refuse(RouterFailed(std::string("KiCad can't take Loom's tracks in: ") + error.what()));
    } catch (...) {
        m_isBroken = true; // anything else thrown from inside KiCad's edit
        throw;
    }
    out.report = ReportOf(run, connections, m_metrics, imported.metrics);
    out.report->createdItems = imported.createdItems;
    out.report->removedItems = imported.removedItems;
    out.report->stackedVias = m_editor->CountStackedVias();
    out.timing.refillMs = imported.zoneFillMs;
    JournalEntry entry;
    entry.intent = intent;
    entry.expectRevision = expectRevision;
    entry.router = run;
    entry.tracks = tracks;
    out.apply = CommitRoute(std::move(entry), imported, revision);
    out.apply.durationMs = MsSince(start);
    return out;
}

} // namespace perfboard::kernel
