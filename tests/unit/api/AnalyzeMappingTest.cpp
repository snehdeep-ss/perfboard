// api AnalyzeMapping (M5-T18): the Analyze request's refusals before the board is read (each code and
// status), the kinds once each in the proto's number order, the scope and the currents as given; and the
// answer: one report per kind in that order, each with its estimate's own words as fields, the return path's
// slow findings summed in one line, names for parts and nets, no map and no time (the same answer gives the
// same bytes).

#include "perfboard/api/AnalyzeMapping.hpp"

#include "perfboard/analysis/EstimateWords.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/CopperBuilder.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <regex>
#include <stdexcept>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

namespace {

using namespace perfboard;
namespace pb = engine::v2;

std::variant<kernel::AnalysisAsk, api::AnalyzeRefusal> Ask(const pb::AnalyzeRequest& request)
{
    return api::ToAnalysisAsk(request);
}

pb::AnalyzeRequest Kinds(const std::vector<pb::AnalysisKind>& kinds)
{
    pb::AnalyzeRequest request;
    for (const pb::AnalysisKind kind : kinds) {
        request.add_kinds(kind);
    }
    return request;
}

void ExpectRefused(const pb::AnalyzeRequest& request, const grpc::StatusCode status, const std::string& code)
{
    const auto asked = Ask(request);
    ASSERT_TRUE(std::holds_alternative<api::AnalyzeRefusal>(asked)) << code;
    EXPECT_EQ(std::get<api::AnalyzeRefusal>(asked).status, status) << code;
    EXPECT_EQ(std::get<api::AnalyzeRefusal>(asked).error.code, code);
    EXPECT_FALSE(std::get<api::AnalyzeRefusal>(asked).error.hint.empty()) << code;
}

TEST(AnalyzeMappingTest, RefusedBeforeTheBoardIsRead)
{
    ExpectRefused(Kinds({}), grpc::StatusCode::INVALID_ARGUMENT, "NO_ANALYSIS");
    for (const pb::AnalysisKind kind :
         {pb::ANALYSIS_KIND_UNSPECIFIED, pb::ANALYSIS_KIND_EMC_RISK, pb::ANALYSIS_KIND_IR_DROP,
          pb::ANALYSIS_KIND_THERMAL, pb::ANALYSIS_KIND_CROSSTALK, pb::ANALYSIS_KIND_IMPEDANCE_CHECK,
          pb::ANALYSIS_KIND_DFM, pb::ANALYSIS_KIND_DFA, pb::ANALYSIS_KIND_TESTABILITY}) {
        ExpectRefused(Kinds({pb::ANALYSIS_KIND_RETURN_PATH, kind}), grpc::StatusCode::UNIMPLEMENTED,
                      "UNSUPPORTED_ANALYSIS");
    }
    pb::AnalyzeRequest unknownNumber = Kinds({});
    unknownNumber.add_kinds(static_cast<pb::AnalysisKind>(99));
    const auto refused = Ask(unknownNumber);
    ASSERT_TRUE(std::holds_alternative<api::AnalyzeRefusal>(refused));
    EXPECT_NE(std::get<api::AnalyzeRefusal>(refused).error.message.find("99"), std::string::npos);

    pb::AnalyzeRequest heatmaps = Kinds({pb::ANALYSIS_KIND_LOOP_AREA});
    heatmaps.set_include_heatmaps(true);
    ExpectRefused(heatmaps, grpc::StatusCode::INVALID_ARGUMENT, "UNSUPPORTED_FIELD");
    pb::AnalyzeRequest backwards = Kinds({pb::ANALYSIS_KIND_LOOP_AREA});
    backwards.mutable_region()->mutable_min()->set_y_nm(1);
    ExpectRefused(backwards, grpc::StatusCode::INVALID_ARGUMENT, "BAD_REGION");
    pb::AnalyzeRequest empty = Kinds({pb::ANALYSIS_KIND_LOOP_AREA});
    empty.mutable_items();
    ExpectRefused(empty, grpc::StatusCode::INVALID_ARGUMENT, "EMPTY_QUERY");
    pb::AnalyzeRequest noRef = Kinds({pb::ANALYSIS_KIND_LOOP_AREA});
    noRef.mutable_items()->add_items();
    ExpectRefused(noRef, grpc::StatusCode::INVALID_ARGUMENT, "EMPTY_REF");
}

TEST(AnalyzeMappingTest, KindsOnceInTheProtosOrderAndTheRestAsGiven)
{
    pb::AnalyzeRequest request = Kinds({pb::ANALYSIS_KIND_TOO_THIN, pb::ANALYSIS_KIND_LOOP_AREA,
                                        pb::ANALYSIS_KIND_TOO_THIN, pb::ANALYSIS_KIND_RETURN_PATH});
    request.mutable_items()->add_items()->set_refdes("U5");
    request.mutable_items()->add_items()->set_net("GND");
    pb::NetCurrent& current = *request.add_currents();
    current.set_net("SW1");
    current.mutable_current_ma()->set_value(3300);
    current.mutable_current_ma()->mutable_source()->set_kind("datasheet");
    current.mutable_current_ma()->mutable_source()->set_title("TI BQ25672");
    current.mutable_current_ma()->mutable_source()->set_locator("p. 1");
    current.mutable_temperature_rise_c()->set_value(20);
    request.set_list_slow_findings(true);
    const auto asked = Ask(request);
    ASSERT_TRUE(std::holds_alternative<kernel::AnalysisAsk>(asked));
    const auto& ask = std::get<kernel::AnalysisAsk>(asked);
    EXPECT_EQ(ask.kinds, (std::vector<kernel::AnalysisKind>{kernel::AnalysisKind::k_ReturnPath,
                                                            kernel::AnalysisKind::k_PowerLoops,
                                                            kernel::AnalysisKind::k_TooThin}));
    EXPECT_EQ(ask.scope, kernel::AnalysisAsk::Scope::k_Items);
    ASSERT_EQ(ask.items.size(), 2U);
    EXPECT_EQ(ask.items[1].kind, kernel::ItemRef::Kind::k_Net);
    ASSERT_EQ(ask.currents.size(), 1U);
    EXPECT_EQ(ask.currents[0].net, "SW1");
    EXPECT_EQ(ask.currents[0].currentMa.value, 3300.0);
    EXPECT_EQ(ask.currents[0].currentMa.source.title, "TI BQ25672");
    EXPECT_EQ(ask.currents[0].temperatureRiseC.value, 20.0);
    EXPECT_TRUE(
        ask.currents[0].temperatureRiseC.source.kind.empty()); // no source: the check says not checked
    EXPECT_TRUE(ask.shouldListSlow);

    pb::AnalyzeRequest region = Kinds({pb::ANALYSIS_KIND_LOOP_AREA});
    region.mutable_region()->mutable_max()->set_x_nm(5);
    region.mutable_region()->mutable_max()->set_y_nm(7);
    const auto boxed = Ask(region);
    ASSERT_TRUE(std::holds_alternative<kernel::AnalysisAsk>(boxed));
    EXPECT_EQ(std::get<kernel::AnalysisAsk>(boxed).scope, kernel::AnalysisAsk::Scope::k_Region);
    EXPECT_EQ(std::get<kernel::AnalysisAsk>(boxed).region.max.y, core::Nm(7));
}

model::Point Mm(const double x, const double y)
{
    return {core::Nm(std::llround(x * 1e6)), core::Nm(std::llround(y * 1e6))};
}

// A buck U1 (VIN, GND, SW) with L1 and C1; one SW track; a hand-made return-path gap on a slow net.
struct Made
{
    model::Board board;
    model::Copper copper;
};

Made Buck()
{
    model::BoardBuilder builder({"VIN", "GND", "SW", "VOUT"});
    int next = 0;
    const auto add = [&](const std::string& refdes, const model::Point at,
                         const std::vector<std::tuple<double, std::uint32_t, std::string>>& pins) {
        model::PartInput part;
        part.id = "00000000-0000-0000-0000-00000000000" + std::to_string(next++);
        part.refdes = refdes;
        part.pose = {at, 0.0, 1.0, 1.0};
        part.courtyard = model::Box{Mm(-2, -1), Mm(2, 1)};
        const model::PartIndex index = builder.AddPart(part);
        int number = 1;
        for (const auto& [dx, net, name] : pins) {
            model::PadInput pad{index, Mm(dx, 0), model::NetIndex{net}, std::nullopt};
            pad.pinName = name;
            pad.number = std::to_string(number++);
            static_cast<void>(builder.AddPad(pad));
        }
    };
    add("U1", Mm(10, 10), {{-1, 0, "VIN"}, {0, 1, "GND"}, {1, 2, "SW"}});
    add("L1", Mm(15, 10), {{-1, 2, "1"}, {1, 3, "2"}});
    add("C1", Mm(10, 13), {{-0.5, 0, "1"}, {0.5, 1, "2"}});
    builder.SetOutlineBox(model::Box{Mm(0, 0), Mm(30, 30)});
    model::CopperBuilder copper(4);
    copper.SetStackup(
        {{{0, "F.Cu", core::Nm(35'000), core::Nm(1'500'000)}, {2, "B.Cu", core::Nm(35'000), core::Nm(0)}},
         false,
         ""});
    copper.AddSegment({Mm(11, 10), Mm(14, 10), core::Nm(500'000), 0, model::NetIndex{2}});
    return {builder.Build(), copper.Build()};
}

kernel::AnalysisAnswer Answer(const Made& made, const kernel::AnalysisAsk& ask)
{
    kernel::AnalysisAnswer answer = kernel::RunAnalyses(made.board, made.board, made.copper, nullptr,
                                                        {.revision = 2, .pours = {}}, ask, {});
    // As if the scope had counted three gaps and a layer change on slow nets and not listed them.
    if (answer.returnPath) {
        answer.returnPath->slowGapsNotListed = 3;
        answer.returnPath->slowChangesNotListed = 1;
        answer.returnPath->gapsInScope = 3;
    }
    return answer;
}

TEST(AnalyzeMappingTest, TheAnswerCarriesEachEstimatesWordsAndNoMap)
{
    const Made made = Buck();
    kernel::AnalysisAsk ask;
    ask.kinds = {kernel::AnalysisKind::k_ReturnPath, kernel::AnalysisKind::k_PowerLoops,
                 kernel::AnalysisKind::k_TooThin};
    const pb::AnalyzeResult result = api::ToProto(Answer(made, ask), ask, made.board, made.copper);
    ASSERT_EQ(result.reports_size(), 3);
    EXPECT_EQ(result.reports(0).kind(), pb::ANALYSIS_KIND_RETURN_PATH);
    EXPECT_EQ(result.reports(1).kind(), pb::ANALYSIS_KIND_LOOP_AREA);
    EXPECT_EQ(result.reports(2).kind(), pb::ANALYSIS_KIND_TOO_THIN);
    const std::array<const analysis::EstimateWords*, 3> words = {
        &analysis::ReturnPathWords(), &analysis::PowerLoopsWords(), &analysis::TooThinWords()};
    for (std::size_t k = 0; k < words.size(); ++k) {
        const pb::AnalysisReport& report = result.reports(static_cast<int>(k));
        const analysis::EstimateWords& said = *words.at(k);
        EXPECT_EQ(report.estimate(), said.estimate);
        EXPECT_EQ(report.limits_brief(), said.limitsBrief);
        EXPECT_FALSE(report.limits_brief().empty());
        ASSERT_EQ(static_cast<std::size_t>(report.heuristics_size()), said.heuristics.size());
        ASSERT_EQ(static_cast<std::size_t>(report.cant_know_size()), said.cantKnow.size());
        ASSERT_EQ(static_cast<std::size_t>(report.sources_size()), said.sources.size());
        for (std::size_t line = 0; line < said.cantKnow.size(); ++line) {
            EXPECT_EQ(report.cant_know(static_cast<int>(line)), said.cantKnow[line]);
        }
        EXPECT_FALSE(report.summary().empty());
    }
    EXPECT_FALSE(analysis::ReturnPathWords().sources.empty()); // TI's pages and quotes
    EXPECT_GT(result.reports(1).sources_size(), 0);            // the power loops' datasheets (B810)
    // The slow ones summed in one line, saying how to see them with what the API has (B811).
    const pb::ReturnPathReport& path = result.reports(0).return_path();
    EXPECT_EQ(path.slow_gaps_not_listed(), 3);
    EXPECT_NE(path.slow_summary().find("3 gaps and 1 layer changes"), std::string::npos)
        << path.slow_summary();
    EXPECT_NE(path.slow_summary().find("name the nets in an items scope: then they are listed in full"),
              std::string::npos)
        << path.slow_summary();
    EXPECT_NE(path.slow_summary().find("reads net and class names only"), std::string::npos)
        << path.slow_summary();
    EXPECT_NE(result.reports(0).summary().find(path.slow_summary()), std::string::npos);
    // Names, the switch node's route, the head's revision; no map, and the same bytes twice.
    const pb::PowerLoopsReport& loops = result.reports(1).power_loops();
    ASSERT_EQ(loops.hot_loops_size(), 1);
    EXPECT_EQ(loops.hot_loops(0).ic(), "U1");
    EXPECT_EQ(loops.hot_loops(0).loop().capacitor(), "C1");
    ASSERT_EQ(result.reports(2).too_thin().switch_nodes_size(), 1);
    EXPECT_EQ(result.reports(2).too_thin().switch_nodes(0).routed_nm(), 3'000'000);
    EXPECT_EQ(result.reports(2).too_thin().nets_with_no_current(0), "SW");
    EXPECT_EQ(result.revision(), 2U);
    EXPECT_EQ(result.scope(), pb::CHECK_SCOPE_FULL);
    EXPECT_EQ(result.by_kind_size(), 0);
    // M5-T19: no word of the answer a user reads holds an internal row number (summaries and findings too).
    EXPECT_FALSE(std::regex_search(result.DebugString(), std::regex("B[0-9]{2,}"))) << result.DebugString();
    EXPECT_EQ(api::ToProto(Answer(made, ask), ask, made.board, made.copper).SerializeAsString(),
              result.SerializeAsString());
}

// A too-thin check is made only for a current given; one whose index is not among them is a bug, stopped
// before it reads past the list (B813).
TEST(AnalyzeMappingDeathTest, ATooThinCheckOfNoGivenCurrentStops)
{
    const Made made = Buck();
    kernel::AnalysisAsk ask;
    ask.kinds = {kernel::AnalysisKind::k_TooThin};
    kernel::AnalysisAnswer answer = Answer(made, ask);
    ASSERT_TRUE(answer.tooThin.has_value());
    analysis::LayerWidthCheck check;
    check.net = model::NetIndex{2};
    check.given = 0; // and no current given
    if (answer.tooThin) {
        answer.tooThin->result.checks.push_back(check);
    }
    EXPECT_DEATH(static_cast<void>(api::ToProto(answer, ask, made.board, made.copper)),
                 "not among those given");
}

} // namespace
