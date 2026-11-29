// Tests for RouteMapping (perfboard/api/RouteMapping.hpp, D1-T14): a RouteJob from protobuf's JSON parser and
// the command line's `route` line give the same kernel::RouteRequest (Loom's fields too, M7-T6, M7b-T8); the
// fields for later answer UNSUPPORTED_FIELD with their milestone; the job's last event carries the report and
// a one-line summary.

#include "perfboard/api/RouteMapping.hpp"

#include "perfboard/kernel/JsonCodec.hpp"

#include <cstdint>
#include <google/protobuf/util/json_util.h>
#include <gtest/gtest.h>
#include <limits>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace {

using namespace perfboard;
namespace pb = perfboard::engine::v2;

pb::RouteJob JobOf(const std::string& body)
{
    pb::RouteJob job;
    EXPECT_TRUE(google::protobuf::util::JsonStringToMessage(body, &job).ok()) << body;
    return job;
}

TEST(RouteMappingTest, BothReadersGiveTheSameRequest)
{
    const std::string body =
        R"({"branch": {"branch_id": "main"}, "expect_revision": "4", "intent": "route all",
        "max_passes": 20, "time_budget_ms": 60000, "clear_existing": true, "allow_rip_up": true})";
    const kernel::RouteRequest fromProto = api::ToKernel(JobOf(body));
    // protobuf's JSON writes a uint64 as text (and reads both); the command line reads only a number.
    const kernel::ParsedRequest number = kernel::ParseRequestLine(
        R"({"route": {"branch": {"branch_id": "main"}, "expect_revision": 4, "intent": "route all",
        "max_passes": 20, "time_budget_ms": 60000, "clear_existing": true, "allow_rip_up": true}})");
    ASSERT_TRUE(number.request.has_value()) << number.error;
    EXPECT_EQ(fromProto, std::get<kernel::RouteRequest>(number.request.value_or(kernel::Request{})));
    EXPECT_EQ(fromProto.expectRevision, std::optional<std::uint64_t>(4));
    EXPECT_EQ(api::ToKernel(pb::RouteJob()), kernel::RouteRequest{});
    EXPECT_EQ(api::ToKernel(pb::RouteJob()).router, kernel::k_loomName); // empty: the default (M7b-T16)

    // M7-T6: Loom's job reads the same from both; the layers keep their order.
    const std::string loom = R"("router": "loom", "clear_existing": true, "allowed_layers": [2, 0])";
    const kernel::RouteRequest loomFromProto = api::ToKernel(JobOf("{" + loom + "}"));
    const kernel::ParsedRequest loomLine = kernel::ParseRequestLine(R"({"route": {)" + loom + "}}");
    ASSERT_TRUE(loomLine.request.has_value()) << loomLine.error;
    EXPECT_EQ(loomFromProto, std::get<kernel::RouteRequest>(loomLine.request.value_or(kernel::Request{})));
    EXPECT_EQ(loomFromProto.router, kernel::k_loomName);
    EXPECT_EQ(loomFromProto.allowedLayers, (std::vector<std::int32_t>{2, 0}));
    EXPECT_FALSE(loomFromProto.loomFallback.has_value()) << "left out: the engine's default";

    // M7b-T8: the fallback's switch, off and on, reads the same from both.
    for (const std::string value : {"false", "true"}) {
        const std::string job = R"("router": "loom", "clear_existing": true, "loom_fallback": )" + value;
        const kernel::RouteRequest fromJob = api::ToKernel(JobOf("{" + job + "}"));
        const kernel::ParsedRequest line = kernel::ParseRequestLine(R"({"route": {)" + job + "}}");
        ASSERT_TRUE(line.request.has_value()) << line.error;
        EXPECT_EQ(fromJob, std::get<kernel::RouteRequest>(line.request.value_or(kernel::Request{})));
        EXPECT_EQ(fromJob.loomFallback, std::optional<bool>(value == "true"));
    }
}

TEST(RouteMappingTest, LaterFieldsAnswerUnsupportedWithTheirMilestone)
{
    EXPECT_FALSE(api::CheckRouteLaterFields(pb::RouteJob()).has_value());
    EXPECT_FALSE(api::CheckRouteLaterFields(JobOf(R"({"candidates_to_return": 1})")).has_value());
    for (const char* body : {R"({"nets": ["GND"]})", R"({"classes": ["ROUTE_CLASS_POWER"]})"}) {
        const auto problem = api::CheckRouteLaterFields(JobOf(body));
        ASSERT_TRUE(problem.has_value()) << body;
        EXPECT_EQ(problem.value_or(kernel::ErrorInfo{}).code, "UNSUPPORTED_FIELD");
        EXPECT_NE(problem.value_or(kernel::ErrorInfo{}).hint.find("M7b"), std::string::npos) << body;
    }
    // allowed_layers goes on to the Session (M7-T6), which takes it with Loom only.
    EXPECT_FALSE(api::CheckRouteLaterFields(JobOf(R"({"allowed_layers": [0]})")).has_value());
    const auto candidates = api::CheckRouteLaterFields(JobOf(R"({"candidates_to_return": 3})"));
    ASSERT_TRUE(candidates.has_value());
    EXPECT_NE(candidates.value_or(kernel::ErrorInfo{}).hint.find("M6"), std::string::npos);
}

TEST(RouteMappingTest, TheLastEventCarriesTheReportAndASummary)
{
    kernel::RouteResult result;
    result.apply.isCommitted = true;
    result.apply.newRevision = 2;
    kernel::RouteReport report;
    report.run.router = "freerouting";
    report.run.version = "2.5.0";
    report.run.dsnEdits = {"2 widths raised"};
    report.run.dsnSha256 = "dsn";
    report.run.outputSha256 = "ses";
    report.run.existing = kicad::ExistingTracks::k_Clear;
    report.createdItems = 883;
    report.removedItems = 159;
    report.connections = 200;
    report.unroutedBefore = 148;
    report.unroutedAfter = 0;
    report.routedLength = core::Nm(3'724'808'575);
    report.vias = 66;
    result.report = report;
    result.timing = {80.0, 19'500.0, 450.0, 120.0};
    const pb::JobDone done = api::ToJobDone(result);
    EXPECT_EQ(done.apply_result().new_revision(), 2U);
    EXPECT_EQ(done.route_report().router(), "freerouting 2.5.0");
    EXPECT_EQ(done.route_report().existing_tracks(), pb::RouteReport::EXISTING_TRACKS_CLEAR);
    EXPECT_EQ(done.route_report().completion(), 1.0);
    EXPECT_EQ(done.route_report().removed_items(), 159);
    EXPECT_EQ(done.route_report().dsn_edits_size(), 1);
    EXPECT_EQ(done.route_report().router_ms(), 19'500.0);
    EXPECT_EQ(done.route_report().refill_ms(), 120.0);
    EXPECT_EQ(done.route_report().session_sha256(), "ses");
    EXPECT_TRUE(done.route_report().tracks_sha256().empty());
    EXPECT_EQ(done.summary(),
              "routed: 100.0 % of 200 connections, 0 unrouted (was 148), 3724.8 mm of track, 66 vias");

    // M7-T6: Loom's run keeps its track list's hash, which the report names as such.
    kernel::RouteResult loom = result;
    loom.report->run = {};
    loom.report->run.router = kernel::k_loomName;
    loom.report->run.version = kernel::k_loomVersion;
    loom.report->run.outputSha256 = "tracks";
    // M7-T11: the rules left to the DRC, the nets not tried, and the plan's and the retry's times.
    loom.report->run.rulesLeftToDrc = {"no_vias_inside_u1"};
    loom.report->run.netsNotTried = {"GND", "VCC"};
    loom.timing.planMs = 25.0;
    loom.timing.retryMs = 3'000.0;
    loom.timing.ripUpMs = 400.0;                 // M7-T12c
    loom.report->run.mayHaveHitTimeLimit = true; // M7-T12b
    const pb::JobDone drawn = api::ToJobDone(loom);
    EXPECT_EQ(drawn.route_report().router(), "loom 2.0");
    EXPECT_EQ(drawn.route_report().tracks_sha256(), "tracks");
    EXPECT_TRUE(drawn.route_report().session_sha256().empty());
    ASSERT_EQ(drawn.route_report().rules_left_to_drc_size(), 1);
    EXPECT_EQ(drawn.route_report().rules_left_to_drc(0), "no_vias_inside_u1");
    ASSERT_EQ(drawn.route_report().nets_not_tried_size(), 2);
    EXPECT_EQ(drawn.route_report().nets_not_tried(1), "VCC");
    EXPECT_EQ(drawn.route_report().plan_ms(), 25.0);
    EXPECT_EQ(drawn.route_report().retry_ms(), 3'000.0);
    EXPECT_EQ(drawn.route_report().rip_up_ms(), 400.0);
    EXPECT_TRUE(drawn.route_report().may_have_hit_time_limit());
    EXPECT_FALSE(drawn.route_report().rip_up_cut_short());
    EXPECT_EQ(drawn.summary().find("cut"), std::string::npos);
    // M7-T12g: a time budget that stopped the rip-up passes is said in the report and the summary.
    loom.loom = kernel::LoomStats{};
    loom.loom->isRipUpCutShort = true;
    const pb::JobDone cut = api::ToJobDone(loom);
    EXPECT_TRUE(cut.route_report().rip_up_cut_short());
    EXPECT_TRUE(cut.summary().ends_with("; the time budget cut Loom's rip-up passes short")) << cut.summary();
    EXPECT_TRUE(cut.route_report().has_loom());
    EXPECT_FALSE(cut.route_report().loom().has_cross_check()); // not checked
    EXPECT_FALSE(drawn.route_report().has_loom());             // no counts given: none in the report
    EXPECT_FALSE(done.route_report().has_loom());              // Freerouting's

    // M7b-T9: Loom 2.0's counts and times, field for field (16 different numbers, so no two fields can be
    // swapped unseen); the cross-check counted, its list left out.
    kernel::LoomStats stats;
    stats.planned = 200;
    stats.drawnPlanned = 180;
    stats.drawnRipUp = 15;
    stats.drawnFallback = 11;
    stats.fallbackTries = 13;
    stats.failed = 12;
    stats.notTried = 14;
    stats.ownCheckRefused = 66;
    stats.refusedByWalls = 21;
    stats.refusedByCopper = 22;
    stats.refusedByOwnVia = 23;
    stats.viasCleaned = 7;
    stats.noAccess = 3;
    stats.vias = 49;
    stats.ripUpPasses = 5;
    stats.ripUpTries = 260;
    stats.searches = 300;
    stats.crossCheck =
        kicad::CrossCheck{812, "", {kicad::CrossCheckDifference{}, kicad::CrossCheckDifference{}}};
    loom.loom = stats;
    loom.timing.firstPassMs = 90.0;
    loom.timing.searchMs = 350.0;
    const pb::JobDone counted = api::ToJobDone(loom);
    const pb::LoomCounts& counts = counted.route_report().loom();
    EXPECT_EQ(counts.planned(), 200);
    EXPECT_EQ(counts.drawn_first_pass(), 180);
    EXPECT_EQ(counts.drawn_in_passes(), 15);
    EXPECT_EQ(counts.drawn_fallback(), 11);
    EXPECT_EQ(counts.fallback_tries(), 13);
    EXPECT_EQ(counts.failed(), 12);
    EXPECT_EQ(counts.not_tried(), 14);
    EXPECT_EQ(counts.own_check_refused(), 66);
    EXPECT_EQ(counts.refused_by_walls(), 21);
    EXPECT_EQ(counts.refused_by_copper(), 22);
    EXPECT_EQ(counts.refused_by_own_via(), 23);
    EXPECT_EQ(counts.vias_cleaned(), 7);
    EXPECT_EQ(counts.no_access(), 3);
    EXPECT_EQ(counts.vias(), 49);
    EXPECT_EQ(counts.passes(), 5);
    EXPECT_EQ(counts.tries(), 260);
    EXPECT_EQ(counts.searches(), 300);
    ASSERT_TRUE(counts.has_cross_check());
    EXPECT_EQ(counts.cross_check().pieces(), 812);
    EXPECT_EQ(counts.cross_check().differences(), 2);
    EXPECT_TRUE(counts.cross_check().error().empty());
    EXPECT_EQ(counted.route_report().first_pass_ms(), 90.0);
    EXPECT_EQ(counted.route_report().search_ms(), 350.0);
    loom.loom->crossCheck =
        kicad::CrossCheck{0, "KiCad failed", {}}; // the check failed: said, the route stands
    EXPECT_EQ(api::ToJobDone(loom).route_report().loom().cross_check().error(), "KiCad failed");
    loom.loom->searches = std::int64_t{1} << 40; // past int32: held at its end, not wrapped
    EXPECT_EQ(api::ToJobDone(loom).route_report().loom().searches(),
              std::numeric_limits<std::int32_t>::max());

    kernel::RouteResult refused;
    refused.apply.transactionError =
        kernel::ErrorInfo{"ROUTER_UNAVAILABLE", "no Freerouting", {}, "fetch it"};
    const pb::JobDone none = api::ToJobDone(refused);
    EXPECT_FALSE(none.has_route_report());
    EXPECT_EQ(none.summary(), "not routed: ROUTER_UNAVAILABLE");
}

} // namespace
