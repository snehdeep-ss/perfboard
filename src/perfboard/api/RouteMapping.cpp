#include "perfboard/api/RouteMapping.hpp"

#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/kicad/ExistingTracks.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <string>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

std::string Summary(const kernel::RouteResult& in)
{
    if (!in.report) {
        return "not routed: " + in.apply.transactionError.value_or(kernel::ErrorInfo{}).code;
    }
    const kernel::RouteReport& report = *in.report;
    const std::string what =
        in.apply.isCommitted
            ? "routed"
            : "not taken in (" + in.apply.transactionError.value_or(kernel::ErrorInfo{}).code + ")";
    const bool isCutShort = in.loom.has_value() && in.loom->isRipUpCutShort;
    return std::format("{}: {:.1f} % of {} connections, {} unrouted (was {}), {:.1f} mm of track, {} vias{}",
                       what, kernel::Completion(report) * 100.0, report.connections, report.unroutedAfter,
                       report.unroutedBefore, static_cast<double>(report.routedLength.GetValue()) / 1e6,
                       report.vias, isCutShort ? "; the time budget cut Loom's rip-up passes short" : "");
}

pb::RouteReport::ExistingTracks ToProto(const kicad::ExistingTracks existing)
{
    switch (existing) {
    case kicad::ExistingTracks::k_Keep:
        return pb::RouteReport::EXISTING_TRACKS_KEEP;
    case kicad::ExistingTracks::k_RipUp:
        return pb::RouteReport::EXISTING_TRACKS_RIP_UP;
    case kicad::ExistingTracks::k_Clear:
        return pb::RouteReport::EXISTING_TRACKS_CLEAR;
    }
    return pb::RouteReport::EXISTING_TRACKS_UNSPECIFIED;
}

// The proto's count fields are int32; a board has far fewer than 2^31 connections, items, tries or searches,
// but a count past int32's range is held at its end rather than wrapped.
std::int32_t Count(const std::int64_t count) noexcept
{
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(count, std::numeric_limits<std::int32_t>::min(),
                                                              std::numeric_limits<std::int32_t>::max()));
}

} // namespace

std::optional<kernel::ErrorInfo> CheckRouteLaterFields(const engine::v2::RouteJob& in)
{
    // allowed_layers goes to the Session, which takes it with Loom only (M7-T5).
    if (in.nets_size() > 0 || in.classes_size() > 0) {
        return MakeErrorInfo(error_code::k_unsupportedField,
                             "routing only some nets, or by class, comes later with our own router",
                             "our own router: M7b (B308); leave nets and classes empty to route everything "
                             "still unrouted");
    }
    if (in.candidates_to_return() > 1) {
        return MakeErrorInfo(error_code::k_unsupportedField, "more than one candidate comes with branches",
                             "branches: M6; ask for one candidate (0 or 1)");
    }
    return std::nullopt;
}

kernel::RouteRequest ToKernel(const engine::v2::RouteJob& in)
{
    kernel::RouteRequest out;
    out.branchId = in.branch().branch_id(); // session_id is checked by the service
    if (in.has_expect_revision()) {
        out.expectRevision = in.expect_revision();
    }
    out.intent = in.intent();
    out.maxPasses = in.max_passes();
    out.timeBudgetMs = in.time_budget_ms();
    out.clearExisting = in.clear_existing();
    out.allowRipUp = in.allow_rip_up();
    if (!in.router().empty()) { // empty: the default, Loom (M7b-T16)
        out.router = in.router();
    }
    out.allowedLayers.assign(in.allowed_layers().begin(), in.allowed_layers().end());
    if (in.has_loom_fallback()) { // unset: Loom's default; the Session refuses it with Freerouting
        out.loomFallback = in.loom_fallback();
    }
    return out;
}

engine::v2::RouteReport ToProto(const kernel::RouteReport& in, const kernel::RouteTiming& timing)
{
    pb::RouteReport out;
    out.set_router(in.run.router + " " + in.run.version);
    out.set_existing_tracks(ToProto(in.run.existing));
    out.set_connections(Count(in.connections));
    out.set_unrouted_before(Count(in.unroutedBefore));
    out.set_unrouted_after(Count(in.unroutedAfter));
    out.set_completion(kernel::Completion(in));
    out.set_routed_length_nm(in.routedLength.GetValue());
    out.set_via_count(Count(in.vias));
    out.set_stacked_vias(Count(in.stackedVias));
    out.set_created_items(Count(in.createdItems));
    out.set_removed_items(Count(in.removedItems));
    out.set_session_items_skipped(Count(in.sessionItemsSkipped));
    for (const std::string& edit : in.run.dsnEdits) {
        out.add_dsn_edits(edit);
    }
    out.set_dsn_sha256(in.run.dsnSha256);
    if (in.run.router == kernel::k_loomName) { // Loom's run keeps its track list's hash where Freerouting's
        out.set_tracks_sha256(in.run.outputSha256); // keeps the session's (kicad::RouterRun)
    } else {
        out.set_session_sha256(in.run.outputSha256);
    }
    out.set_export_ms(timing.exportMs);
    out.set_router_ms(timing.routerMs);
    out.set_import_ms(timing.importMs);
    out.set_refill_ms(timing.refillMs);
    for (const std::string& rule : in.run.rulesLeftToDrc) {
        out.add_rules_left_to_drc(rule);
    }
    for (const std::string& net : in.run.netsNotTried) {
        out.add_nets_not_tried(net);
    }
    out.set_plan_ms(timing.planMs);
    out.set_retry_ms(timing.retryMs);
    out.set_rip_up_ms(timing.ripUpMs);
    out.set_may_have_hit_time_limit(in.run.mayHaveHitTimeLimit);
    out.set_first_pass_ms(timing.firstPassMs);
    out.set_search_ms(timing.searchMs);
    return out;
}

engine::v2::LoomCounts ToProto(const kernel::LoomStats& in)
{
    pb::LoomCounts out;
    out.set_planned(Count(in.planned));
    out.set_drawn_first_pass(Count(in.drawnPlanned)); // Loom 2.0's names (kernel::LoomStats)
    out.set_drawn_in_passes(Count(in.drawnRipUp));
    out.set_drawn_fallback(Count(in.drawnFallback));
    out.set_fallback_tries(Count(in.fallbackTries));
    out.set_failed(Count(in.failed));
    out.set_not_tried(Count(in.notTried));
    out.set_own_check_refused(Count(in.ownCheckRefused));
    out.set_refused_by_walls(Count(in.refusedByWalls));
    out.set_refused_by_copper(Count(in.refusedByCopper));
    out.set_refused_by_own_via(Count(in.refusedByOwnVia));
    out.set_vias_cleaned(Count(in.viasCleaned));
    out.set_no_access(Count(in.noAccess));
    out.set_vias(Count(in.vias));
    out.set_passes(in.ripUpPasses);
    out.set_tries(Count(in.ripUpTries));
    out.set_searches(Count(in.searches));
    if (in.crossCheck) { // checked only when the engine was told to (SessionOptions::isCrossCheckingLoom)
        pb::LoomCrossCheck& check = *out.mutable_cross_check();
        check.set_pieces(Count(in.crossCheck->pieces));
        check.set_differences(Count(static_cast<std::int64_t>(in.crossCheck->differences.size())));
        check.set_error(in.crossCheck->error);
    }
    return out;
}

engine::v2::JobDone ToJobDone(const kernel::RouteResult& in)
{
    pb::JobDone out;
    *out.mutable_apply_result() = ToProto(in.apply);
    if (in.report) {
        *out.mutable_route_report() = ToProto(*in.report, in.timing);
        // M7-T12g: this count changes what the route means. M7b-T9: Loom's counts (not in the journal).
        out.mutable_route_report()->set_rip_up_cut_short(in.loom.has_value() && in.loom->isRipUpCutShort);
        if (in.loom) {
            *out.mutable_route_report()->mutable_loom() = ToProto(*in.loom);
        }
    }
    out.set_summary(Summary(in));
    return out;
}

} // namespace perfboard::api
