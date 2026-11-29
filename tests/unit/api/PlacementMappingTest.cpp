// Tests for PlacementMapping (perfboard/api/PlacementMapping.hpp, D1-T8): protobuf's JSON parser +
// ToKernel and the command line's JsonCodec turn every `optimize_placement` line of every request file, and
// a line with every field, into the same kernel::PlacementRequest; what proto3 allows but the kernel can't
// take is an ErrorInfo; the report and the job's last event carry everything.

#include "perfboard/api/PlacementMapping.hpp"

#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/kernel/JsonCodec.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <google/protobuf/util/json_util.h>
#include <gtest/gtest.h>
#include <string>
#include <variant>

namespace {

using namespace perfboard;
namespace pb = perfboard::engine::v2;
using api::ToKernel;

constexpr std::string_view k_prefix = R"({"optimize_placement":)";

// The job from an `optimize_placement` line through protobuf's parser, or an empty request if it fails.
kernel::PlacementRequest FromProto(const std::string& line)
{
    // The line is {"optimize_placement": <body>}: the body runs to the last closing brace but one.
    std::string body = line.substr(line.find(':') + 1);
    body.erase(body.find_last_of('}'));
    pb::PlacementJob message;
    EXPECT_TRUE(google::protobuf::util::JsonStringToMessage(body, &message).ok()) << body;
    auto converted = ToKernel(message);
    EXPECT_TRUE(std::holds_alternative<kernel::PlacementRequest>(converted));
    const auto* request = std::get_if<kernel::PlacementRequest>(&converted);
    return request != nullptr ? *request : kernel::PlacementRequest{};
}

kernel::PlacementRequest FromCodec(const std::string& line)
{
    const kernel::ParsedRequest parsed = kernel::ParseRequestLine(line);
    EXPECT_TRUE(parsed.request.has_value()) << parsed.error;
    const auto* request = parsed.request ? std::get_if<kernel::PlacementRequest>(&*parsed.request) : nullptr;
    return request != nullptr ? *request : kernel::PlacementRequest{};
}

TEST(PlacementMappingTest, BothJsonReadersGiveTheSameJobOnEveryRequestFile)
{
    int jobs = 0;
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(PERFBOARD_REQUESTS_DIR)) {
        files.push_back(entry.path());
    }
    std::ranges::sort(files);
    for (const std::filesystem::path& file : files) {
        std::ifstream in(file);
        std::string line;
        for (int number = 1; std::getline(in, line); ++number) {
            if (!line.starts_with(k_prefix)) {
                continue;
            }
            SCOPED_TRACE(file.filename().string() + ":" + std::to_string(number));
            EXPECT_EQ(FromProto(line), FromCodec(line));
            ++jobs;
        }
    }
    // D1-T7's job files, D1c-T5's heaps, M7b-T4's kit-dev-coldfire heap, and L1-P1's cm5-place-7xx: a file
    // that went missing would show here
    EXPECT_EQ(jobs, 8);
}

TEST(PlacementMappingTest, BothJsonReadersAgreeOnEveryField)
{
    const std::string line =
        R"({"optimize_placement":{"branch":{"session_id":"s","branch_id":"main"},"expect_revision":0,)"
        R"("dry_run":true,"intent":"finish","seed":0,"seeds":4,"threads":2,"moves_per_seed":5000,)"
        R"("time_budget_ms":300,"allow_flip":true,"move_connectors":true,"move_mounting_holes":true,)"
        R"("move_test_points":true,"movable":[{"refdes":"R1"},{"uuid":"id-2"}],"fixed":[{"refdes":"U1"}],)"
        R"("edge_rules":[{"item":{"refdes":"J1"},"edge":"EDGE_TOP","overhang_nm":500000,)"
        R"("position_along":0.5740607585834981,"rotation_ddeg":-900},{"item":{"refdes":"J2"},"edge":"EDGE_LEFT"},)"
        R"({"item":{"refdes":"J3"}}],"score":{"weights":{"wirelength":2,"edge":0.25,"decap_distance":3},)"
        R"("include_breakdown":true},"decoupling_pairs":[{"cap_power":"C7.1","ic_power":"U1.4",)"
        R"("cap_ground":"C7.2","ic_ground":"U1.5"},{"cap_power":"C8.2"}],"gap_nm":1000000,)"
        R"("part_gaps":[{"item":{"refdes":"R1"},"gap_nm":2000000},{"item":{"uuid":"id-2"}}],)"
        R"("candidates_to_return":1,"respect_regions":true,"checks":{"scoped_drc":true}}})";
    const kernel::PlacementRequest codec = FromCodec(line);
    EXPECT_EQ(FromProto(line), codec);
    EXPECT_TRUE(codec.checks.scopedDrc); // M5-T9
    EXPECT_EQ(codec.expectRevision, 0U); // set, to 0
    EXPECT_EQ(codec.seed, 0U);           // set, to 0 (unset is 1)
    ASSERT_EQ(codec.edgeRules.size(), 3U);
    EXPECT_EQ(codec.edgeRules[0].along, 0.5740607585834981); // a double, exactly
    EXPECT_FALSE(codec.edgeRules[2].edge.has_value());       // no side: ResolveJob refuses it
    ASSERT_EQ(codec.decouplingPairs.size(), 2U);
    EXPECT_EQ(codec.decouplingPairs[1],
              (kernel::DecouplingPairRequest{"C8.2", "", "", ""})); // ResolveJob: UNKNOWN_REF
    EXPECT_EQ(codec.gapNm, core::Nm(1'000'000));
    EXPECT_EQ(codec.partGaps, (std::vector<kernel::PartGapRequest>{
                                  {{kernel::ItemRef::Kind::k_Refdes, "R1"}, core::Nm(2'000'000)},
                                  {{kernel::ItemRef::Kind::k_Uuid, "id-2"}, core::Nm(0)}}));
    // A gap out of range is read alike, and refused alike by the job check (solvers::CheckJob).
    const std::string negative = R"({"optimize_placement":{"gap_nm":-5,"part_gaps":[{"item":{"refdes":"R1"},)"
                                 R"("gap_nm":-9223372036854775808}]}})";
    EXPECT_EQ(FromProto(negative), FromCodec(negative));
    // Past the kernel's limits both readers still read the same request (ResolveJob then refuses it alike):
    // a pad name over k_maxPadNameBytes, more than k_maxDecouplingPairs pairs.
    const std::string longName = R"({"optimize_placement":{"decoupling_pairs":[{"cap_power":")" +
                                 std::string(kernel::k_maxPadNameBytes + 1, 'C') + R"("}]}})";
    EXPECT_EQ(FromProto(longName), FromCodec(longName));
    std::string many = R"({"optimize_placement":{"decoupling_pairs":[{})";
    for (std::size_t i = 0; i < kernel::k_maxDecouplingPairs; ++i) {
        many += ",{}";
    }
    many += "]}}";
    EXPECT_EQ(FromCodec(many).decouplingPairs.size(), kernel::k_maxDecouplingPairs + 1);
    EXPECT_EQ(FromProto(many), FromCodec(many));
    std::string movable = R"({"optimize_placement":{"movable":[{"refdes":"R1"})"; // past k_maxOps too (B142)
    for (std::size_t i = 0; i < kernel::k_maxOps; ++i) {
        movable += R"(,{"refdes":"R1"})";
    }
    movable += "]}}";
    EXPECT_EQ(FromCodec(movable).movable.size(), kernel::k_maxOps + 1);
    EXPECT_EQ(FromProto(movable), FromCodec(movable));
    EXPECT_EQ(FromProto(R"({"optimize_placement":{}})"), kernel::PlacementRequest{}); // defaults agree
    EXPECT_EQ(FromProto(R"({"optimize_placement":{}})").seed, 1U);
}

TEST(PlacementMappingTest, WhatTheKernelCantTakeIsAnError)
{
    pb::PlacementJob badEdge;
    pb::PlaceOnEdge* rule = badEdge.add_edge_rules();
    rule->mutable_item()->set_refdes("J1");
    rule->set_edge(static_cast<pb::Edge>(9));
    const auto edge = ToKernel(badEdge);
    ASSERT_TRUE(std::holds_alternative<kernel::ErrorInfo>(edge));
    EXPECT_EQ(std::get<kernel::ErrorInfo>(edge).code, api::error_code::k_badEnum);
    EXPECT_NE(std::get<kernel::ErrorInfo>(edge).message.find("edge_rules[0].edge"), std::string::npos);
    pb::PlacementJob emptyRef;
    emptyRef.add_fixed();
    const auto empty = ToKernel(emptyRef);
    ASSERT_TRUE(std::holds_alternative<kernel::ErrorInfo>(empty));
    EXPECT_EQ(std::get<kernel::ErrorInfo>(empty).code, api::error_code::k_emptyRef);
    EXPECT_NE(std::get<kernel::ErrorInfo>(empty).message.find("fixed[0]"), std::string::npos);
    pb::PlacementJob emptyGap;
    emptyGap.add_part_gaps()->mutable_item()->set_refdes("R1");
    emptyGap.add_part_gaps()->set_gap_nm(1);
    const auto gap = ToKernel(emptyGap);
    ASSERT_TRUE(std::holds_alternative<kernel::ErrorInfo>(gap));
    EXPECT_EQ(std::get<kernel::ErrorInfo>(gap).code, api::error_code::k_emptyRef);
    EXPECT_NE(std::get<kernel::ErrorInfo>(gap).message.find("part_gaps[1].item"), std::string::npos);
}

TEST(PlacementMappingTest, TheLastEventCarriesTheResultTheReportAndASummary)
{
    kernel::OptimizeResult result;
    result.apply.isCommitted = true;
    result.apply.newRevision = 2;
    kernel::PlacementReport report;
    report.isLegal = true;
    report.movable = 7;
    report.before.hpwlNm = 467'700'000;
    report.after.hpwlNm = 238'500'000;
    report.after.edgeViolations = 1;
    report.after.pairDistanceNm = 50'500'000;
    report.decouplingPairCount = 11;
    report.areDecouplingPairsGiven = true;
    report.fixed = {{"P4", "connector"}};
    report.illegalFixedParts = {"P4"};
    report.gapOnlyParts = {"P4"};
    report.after.gapPairs = 2;
    report.seeds = {{11, 4.5, true, {}, 30, 0.1, 1e6, false}, {12, 3.5, false, {}, 40, 0.1, 1e6, true}};
    report.winner = 0;
    report.searchSeconds = 0.25;
    result.report = report;
    const pb::JobDone done = api::ToJobDone(result);
    EXPECT_TRUE(done.apply_result().committed());
    EXPECT_EQ(done.apply_result().new_revision(), 2U);
    const pb::PlacementReport& out = done.placement_report();
    EXPECT_TRUE(out.legal());
    EXPECT_EQ(out.after().edge_violations(), 1);
    EXPECT_EQ(out.after().pair_distance_nm(), 50'500'000);
    EXPECT_EQ(out.after().gap_pairs(), 2);
    ASSERT_EQ(out.gap_only_parts_size(), 1);
    EXPECT_EQ(out.gap_only_parts(0), "P4");
    EXPECT_EQ(out.decoupling_pair_count(), 11);
    EXPECT_TRUE(out.decoupling_pairs_given());
    ASSERT_EQ(out.fixed_size(), 1);
    EXPECT_EQ(out.fixed(0).reason(), "connector");
    ASSERT_EQ(out.seeds_size(), 2);
    EXPECT_EQ(out.seeds(1).cost(), 3.5);
    EXPECT_FALSE(out.seeds(1).legal());
    EXPECT_TRUE(out.seeds(1).skipped());
    EXPECT_EQ(out.search_ms(), 250.0);
    EXPECT_EQ(done.summary(), "placed 7 parts: wire 467.7 -> 238.5 mm, 1 of 2 seeds legal");
    kernel::OptimizeResult refused;
    refused.apply.transactionError = kernel::ErrorInfo{"STALE_REVISION", "", {}, ""};
    EXPECT_EQ(api::ToJobDone(refused).summary(), "refused: STALE_REVISION");
    EXPECT_FALSE(api::ToJobDone(refused).has_placement_report());
}

// L1-P1: the copper check and a refusal's reason reach the proto; a seed's copper count too.
TEST(PlacementMappingTest, TheCopperCheckAndTheReasonAreMapped)
{
    kernel::PlacementReport report;
    report.seeds.resize(3);
    report.seeds[1].isCopperChecked = true;
    report.seeds[1].copperFindings = 2;
    report.copper.outcome = kernel::CopperCheckReport::Outcome::k_CleanLater;
    report.copper.legalSeeds = 3;
    report.copper.seedsChecked = 2;
    report.copper.committed = 2;
    kicad::BoardInspector::DrcViolation finding;
    finding.type = "shorting_items";
    finding.isError = true;
    finding.items.push_back({.id = "id-1", .refdes = "R1", .net = "SIG", .partId = "id-1"});
    report.copper.findings.push_back(finding);
    report.copper.findingsTotal = 2;
    report.copper.oldTrackFindings.push_back(finding);
    report.copper.oldTrackTotal = 1;
    report.copper.hasPours = true;
    report.notLegalReason = kernel::NotLegalReason::k_Copper;
    const pb::PlacementReport out = api::ToProto(report);
    EXPECT_EQ(out.copper_check().outcome(), pb::CopperCheck::OUTCOME_CLEAN_LATER);
    EXPECT_EQ(out.copper_check().committed(), 2);
    EXPECT_EQ(out.copper_check().seeds_checked(), 2);
    ASSERT_EQ(out.copper_check().findings_size(), 1);
    EXPECT_EQ(out.copper_check().findings(0).id(), "copper-1");
    EXPECT_EQ(out.copper_check().findings(0).items(0).refdes(), "R1");
    EXPECT_EQ(out.copper_check().findings_total(), 2);
    EXPECT_EQ(out.copper_check().old_track_findings(0).id(), "old-track-1");
    EXPECT_EQ(out.copper_check().old_track_total(), 1);
    EXPECT_TRUE(out.copper_check().has_pours());
    EXPECT_EQ(out.not_legal_reason(), pb::PlacementReport::NOT_LEGAL_REASON_COPPER);
    EXPECT_TRUE(out.seeds(1).copper_checked());
    EXPECT_EQ(out.seeds(1).copper_findings(), 2);
    EXPECT_FALSE(out.seeds(0).copper_checked());
}

// L1-P2: each part's rule, with the other parts and "as given", and the board as given reach the proto.
TEST(PlacementMappingTest, TheRuleBreaksAndTheBoardAsGivenAreMapped)
{
    kernel::PlacementReport report;
    report.ruleBreaks = {{"C1", solvers::PlacementRule::k_Overlap, {"J1"}, 1, true, false},
                         {"J1", solvers::PlacementRule::k_Keepout, {"area-1"}, 3, false, true},
                         {"R1", solvers::PlacementRule::k_Edge, {}, 0, false, false}};
    report.asGiven.movableBreaking = 5;
    report.asGiven.tooClose = 4;
    report.asGiven.byRule = {4, 1, 2, 3, 0, 1};
    const pb::PlacementReport out = api::ToProto(report);
    ASSERT_EQ(out.rule_breaks_size(), 3);
    EXPECT_EQ(out.rule_breaks(0).part(), "C1");
    EXPECT_EQ(out.rule_breaks(0).rule(), pb::PartRuleBreak::RULE_OVERLAP);
    ASSERT_EQ(out.rule_breaks(0).others_size(), 1);
    EXPECT_EQ(out.rule_breaks(0).others(0), "J1");
    EXPECT_EQ(out.rule_breaks(0).others_total(), 1);
    EXPECT_TRUE(out.rule_breaks(0).as_given());
    EXPECT_FALSE(out.rule_breaks(0).fixed());
    EXPECT_EQ(out.rule_breaks(1).rule(), pb::PartRuleBreak::RULE_KEEPOUT);
    EXPECT_EQ(out.rule_breaks(1).others_total(), 3);
    EXPECT_TRUE(out.rule_breaks(1).fixed());
    EXPECT_EQ(out.rule_breaks(2).rule(), pb::PartRuleBreak::RULE_EDGE);
    EXPECT_EQ(out.as_given().movable_breaking(), 5);
    EXPECT_EQ(out.as_given().too_close(), 4);
    EXPECT_EQ(out.as_given().overlap(), 4);
    EXPECT_EQ(out.as_given().gap(), 1);
    EXPECT_EQ(out.as_given().off_board(), 2);
    EXPECT_EQ(out.as_given().area(), 3);
    EXPECT_EQ(out.as_given().keepout(), 0);
    EXPECT_EQ(out.as_given().edge(), 1);
}

} // namespace
