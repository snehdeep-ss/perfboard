// Tests for CalcMapping (perfboard/api/CalcMapping.hpp, SK-T7), in process: every worked example's request
// (tests/integration/requests/calc) gives its source's numbers; every cited number of a request comes back in
// the reply's inputs with its value and source (so no field is dropped on the way in); the old form and a
// wrong form are refused; the library's refusals keep their code and input; calc_id names the calculation.

#include "perfboard/api/CalcMapping.hpp"

#include "CalcExamples.hpp"

#include <algorithm>
#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>
#include <google/protobuf/util/json_util.h>
#include <gtest/gtest.h>
#include <regex>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::api::CalcId;
using perfboard::api::CalcRefusal;
using perfboard::api::RunCalculation;
using perfboard::test_support::CalcExample;
using perfboard::test_support::CalcExampleStarting;
using perfboard::test_support::LoadCalcExamples;
using perfboard::test_support::Mismatches;

// A method's source says where in its document: "p. 12" or "§3.3" (SK exit check 3).
bool NamesAPageOrSection(const std::string& locator)
{
    static const std::regex pageOrSection(R"((p\. |§)[0-9])");
    return std::regex_search(locator, pageOrSection);
}

pb::CalculateRequest RequestOf(const std::string& body)
{
    pb::CalculateRequest request;
    EXPECT_TRUE(google::protobuf::util::JsonStringToMessage(body, &request).ok()) << body;
    return request;
}

// The answer to `request`; a test failure (and an empty reply) if it is refused.
pb::CalculateResponse AnswerTo(const pb::CalculateRequest& request)
{
    std::variant<pb::CalculateResponse, CalcRefusal> outcome = RunCalculation(request);
    if (auto* answer = std::get_if<pb::CalculateResponse>(&outcome)) {
        return std::move(*answer);
    }
    ADD_FAILURE() << "refused: " << std::get<CalcRefusal>(outcome).error.message();
    return {};
}

// The refusal of `request`; a test failure (and an empty refusal) if it is answered.
CalcRefusal RefusalOf(const pb::CalculateRequest& request)
{
    std::variant<pb::CalculateResponse, CalcRefusal> outcome = RunCalculation(request);
    if (auto* refusal = std::get_if<CalcRefusal>(&outcome)) {
        return std::move(*refusal);
    }
    ADD_FAILURE() << "answered, not refused";
    return {};
}

// Every CitedNumber and CitedLength set in `message`, as (value, source), in field order.
void CollectCited(const google::protobuf::Message& message,
                  std::vector<std::pair<double, std::string>>& cited)
{
    const google::protobuf::Descriptor& type = *message.GetDescriptor();
    const google::protobuf::Reflection& reflection = *message.GetReflection();
    if (type.name() == "CitedNumber" || type.name() == "CitedLength") {
        const double value =
            type.name() == "CitedNumber"
                ? reflection.GetDouble(message, type.FindFieldByName("value"))
                : static_cast<double>(reflection.GetInt64(message, type.FindFieldByName("value_nm")));
        const google::protobuf::Message& source =
            reflection.GetMessage(message, type.FindFieldByName("source"));
        cited.emplace_back(value, source.SerializeAsString());
        return;
    }
    std::vector<const google::protobuf::FieldDescriptor*> fields;
    reflection.ListFields(message, &fields);
    for (const google::protobuf::FieldDescriptor* field : fields) {
        if (field->cpp_type() != google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE) {
            continue;
        }
        if (field->is_repeated()) {
            for (int i = 0; i < reflection.FieldSize(message, field); ++i) {
                CollectCited(reflection.GetRepeatedMessage(message, field, i), cited);
            }
        } else {
            CollectCited(reflection.GetMessage(message, field), cited);
        }
    }
}

TEST(CalcMappingTest, EveryWorkedExampleGivesItsSourcesNumbers)
{
    const std::vector<CalcExample> examples = LoadCalcExamples();
    EXPECT_EQ(examples.size(), 23U);
    for (const CalcExample& example : examples) {
        const pb::CalculateResponse answer = AnswerTo(example.request);
        for (const std::string& mismatch : Mismatches(example, answer)) {
            ADD_FAILURE() << example.example << ": " << mismatch;
        }
        EXPECT_FALSE(answer.method_version().empty()) << example.example;
        EXPECT_FALSE(answer.steps().empty()) << example.example;
        EXPECT_FALSE(answer.warnings().empty()) << example.example;
        ASSERT_GT(answer.method_sources_size(), 0) << example.example;
        EXPECT_EQ(answer.method().SerializeAsString(), answer.method_sources(0).SerializeAsString());
        for (const pb::Source& source : answer.method_sources()) {
            EXPECT_TRUE(NamesAPageOrSection(source.locator()))
                << example.example << ": " << source.title() << ", " << source.locator();
        }
        EXPECT_TRUE(answer.outputs().empty()) << example.example;
    }
}

// Each cited number in, once in the reply's inputs with the same value and source: no field is lost.
TEST(CalcMappingTest, EveryCitedInputComesBackWithItsSource)
{
    for (const CalcExample& example : LoadCalcExamples()) {
        std::vector<std::pair<double, std::string>> given;
        CollectCited(example.request, given);
        std::vector<std::pair<double, std::string>> echoed;
        const pb::CalculateResponse answer = AnswerTo(example.request);
        for (const pb::CalcInput& input : answer.inputs()) {
            echoed.emplace_back(input.value(), input.source().SerializeAsString());
            EXPECT_FALSE(input.unit().empty()) << example.example << ": " << input.name();
        }
        std::ranges::sort(given);
        std::ranges::sort(echoed);
        EXPECT_EQ(given, echoed) << example.example;
    }
}

TEST(CalcMappingTest, ResultsKeepWhatIsSetAndWhatIsNot)
{
    const pb::RegulatorHeatResult linear =
        AnswerTo(CalcExampleStarting("TI SBVA027 p. 3: the TSOT23-5").request).regulator_heat();
    EXPECT_TRUE(linear.has_max_drop_v());
    EXPECT_TRUE(linear.has_max_output_current_ma());
    const pb::RegulatorHeatResult switching =
        AnswerTo(CalcExampleStarting("TI LM26420 Table 3, p. 25 (5 V").request).regulator_heat();
    EXPECT_FALSE(switching.has_max_drop_v());
    EXPECT_FALSE(switching.has_max_output_current_ma());

    const pb::PowerBudgetResult budget =
        AnswerTo(CalcExampleStarting("TI SWRA478D spreadsheet, p. 24, combined activities as").request)
            .power_budget();
    ASSERT_EQ(budget.rail_modes_size(), 3);
    EXPECT_EQ(budget.rail_modes(2).rail(), "3V");
    EXPECT_EQ(budget.rail_modes(2).mode(), "Shutdown");
    ASSERT_EQ(budget.battery_size(), 3);
    EXPECT_EQ(budget.battery(1).mode(), "Advertising");
}

// The old form (kind and a map of inputs) carries no sources: refused, each kind with its own reason.
TEST(CalcMappingTest, TheOldFormIsRefused)
{
    struct Case
    {
        std::string body;
        grpc::StatusCode status;
        std::string code;
        std::string input;
        std::string hintHas;
    };
    const std::vector<Case> cases = {
        {R"({"kind": "CALC_KIND_TRACK_WIDTH", "inputs": {"current_a": 10}})",
         grpc::StatusCode::INVALID_ARGUMENT, "SOURCE_MISSING", "inputs", "track_width"},
        {R"({"kind": "CALC_KIND_CRYSTAL_LOAD"})", grpc::StatusCode::INVALID_ARGUMENT, "SOURCE_MISSING",
         "calculation", "crystal_load"},
        {R"({"kind": "CALC_KIND_IMPEDANCE", "stackup_preset": "jlc4"})", grpc::StatusCode::UNIMPLEMENTED,
         "NOT_IMPLEMENTED", "kind", "B217"},
        {R"({"kind": "CALC_KIND_RC_FILTER"})", grpc::StatusCode::UNIMPLEMENTED, "NOT_IMPLEMENTED", "kind",
         "B217"},
        {R"({"kind": "CALC_KIND_VIA_CURRENT"})", grpc::StatusCode::UNIMPLEMENTED, "UNSUPPORTED_CASE", "kind",
         "B224"},
        {R"({})", grpc::StatusCode::INVALID_ARGUMENT, "INVALID_INPUT", "calculation", "track_width"},
    };
    for (const Case& test : cases) {
        const CalcRefusal refusal = RefusalOf(RequestOf(test.body));
        EXPECT_EQ(refusal.status, test.status) << test.body;
        EXPECT_EQ(refusal.error.code(), test.code) << test.body;
        EXPECT_EQ(refusal.error.input(), test.input) << test.body;
        EXPECT_NE(refusal.error.hint().find(test.hintHas), std::string::npos) << refusal.error.hint();
    }
    pb::CalculateRequest unknownKind;
    unknownKind.set_kind(static_cast<pb::CalcKind>(99)); // proto3 keeps numbers the enum doesn't define
    const CalcRefusal unknown = RefusalOf(unknownKind);
    EXPECT_EQ(unknown.error.code(), "INVALID_INPUT");
    EXPECT_EQ(unknown.error.input(), "kind");
    EXPECT_EQ(unknown.error.message(), "kind is 99 (not a kind this engine knows)");
}

// A typed calculation with a kind not its own, or with the old form's fields, is refused before it runs.
TEST(CalcMappingTest, TheRequestsFormIsChecked)
{
    pb::CalculateRequest request = CalcExampleStarting("ST AN2867").request;
    request.set_kind(pb::CALC_KIND_CRYSTAL_LOAD);
    EXPECT_TRUE(AnswerTo(request).has_crystal_load());

    request.set_kind(pb::CALC_KIND_TRACK_WIDTH);
    const CalcRefusal wrongKind = RefusalOf(request);
    EXPECT_EQ(wrongKind.error.code(), "INVALID_INPUT");
    EXPECT_EQ(wrongKind.error.input(), "kind");
    EXPECT_EQ(wrongKind.error.message(),
              "kind is CALC_KIND_TRACK_WIDTH, but the calculation is crystal_load");
    request.set_kind(static_cast<pb::CalcKind>(99));
    EXPECT_EQ(RefusalOf(request).error.message(),
              "kind is 99 (not a kind this engine knows), but the calculation is crystal_load");

    request.set_kind(pb::CALC_KIND_UNSPECIFIED);
    (*request.mutable_inputs())["cl_pf"] = 15.0;
    EXPECT_EQ(RefusalOf(request).error.input(), "inputs");
    request.clear_inputs();
    request.set_stackup_preset("jlc4");
    EXPECT_EQ(RefusalOf(request).error.input(), "stackup_preset");
}

// A calculator's refusal keeps its code, input, message and hint; NOT_IMPLEMENTED and UNSUPPORTED_CASE are
// UNIMPLEMENTED, the rest INVALID_ARGUMENT.
TEST(CalcMappingTest, TheLibrarysRefusalsKeepTheirCodeAndInput)
{
    pb::CalculateRequest oneOunce = CalcExampleStarting("Brooks and Adam, Figure 6-2").request;
    oneOunce.mutable_track_width()->mutable_copper_thickness()->set_value_nm(34'290);
    const CalcRefusal unsupported = RefusalOf(oneOunce);
    EXPECT_EQ(unsupported.status, grpc::StatusCode::UNIMPLEMENTED);
    EXPECT_EQ(unsupported.error.code(), "UNSUPPORTED_CASE");
    EXPECT_EQ(unsupported.error.input(), "track_width.copper_thickness");
    EXPECT_NE(unsupported.error.hint().find("wait for a worked example"), std::string::npos);

    pb::CalculateRequest unsourced = CalcExampleStarting("ST AN2867").request;
    unsourced.mutable_crystal_load()->mutable_stray_capacitance_pf()->mutable_source()->clear_locator();
    const CalcRefusal missing = RefusalOf(unsourced);
    EXPECT_EQ(missing.status, grpc::StatusCode::INVALID_ARGUMENT);
    EXPECT_EQ(missing.error.code(), "SOURCE_MISSING");
    EXPECT_EQ(missing.error.input(), "crystal_load.stray_capacitance_pf");
    EXPECT_FALSE(missing.error.hint().empty());

    pb::CalculateRequest badKind = CalcExampleStarting("TI LM26420 Table 3, p. 25 (5 V").request;
    badKind.mutable_regulator_heat()->set_kind(static_cast<pb::RegulatorKind>(99));
    const CalcRefusal invalid = RefusalOf(badKind);
    EXPECT_EQ(invalid.error.code(), "INVALID_INPUT");
    EXPECT_EQ(invalid.error.input(), "regulator_heat.kind");

    pb::CalculateRequest loop = CalcExampleStarting("TI LM26420 Table 3, p. 25 as a one-rail budget").request;
    loop.mutable_power_budget()->mutable_rails(0)->set_fed_by("1V2");
    const CalcRefusal railLoop = RefusalOf(loop);
    EXPECT_EQ(railLoop.error.code(), "RAIL_LOOP");
    EXPECT_EQ(railLoop.status, grpc::StatusCode::INVALID_ARGUMENT);
}

// calc_id: "sha256:" and 64 hex digits; the same calculation gives the same id (whether or not `kind` names
// it), any change to a number or a source another, and so does another method version.
TEST(CalcMappingTest, TheCalcIdNamesTheCalculation)
{
    const pb::CalculateRequest request = CalcExampleStarting("ST AN2867").request;
    const std::string id = AnswerTo(request).calc_id();
    ASSERT_EQ(id.size(), 7U + 64U) << id;
    EXPECT_TRUE(id.starts_with("sha256:")) << id;
    EXPECT_TRUE(std::ranges::all_of(id.substr(7), [](const char digit) {
        return (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f');
    })) << id;
    EXPECT_EQ(id, CalcId("crystal_load/1", request.crystal_load()));
    EXPECT_NE(id, CalcId("crystal_load/2", request.crystal_load()));

    pb::CalculateRequest named = request;
    named.set_kind(pb::CALC_KIND_CRYSTAL_LOAD);
    EXPECT_EQ(AnswerTo(named).calc_id(), id);
    pb::CalculateRequest otherValue = request;
    otherValue.mutable_crystal_load()->mutable_load_capacitance_pf()->set_value(16.0);
    EXPECT_NE(AnswerTo(otherValue).calc_id(), id);
    pb::CalculateRequest otherQuote = request;
    otherQuote.mutable_crystal_load()->mutable_load_capacitance_pf()->mutable_source()->set_quote(
        "CL = 15 pF");
    EXPECT_NE(AnswerTo(otherQuote).calc_id(), id);
}

TEST(CalcMappingTest, EqualRequestsGiveEqualReplyBytes)
{
    for (const CalcExample& example : LoadCalcExamples()) {
        EXPECT_EQ(AnswerTo(example.request).SerializeAsString(),
                  AnswerTo(example.request).SerializeAsString())
            << example.example;
    }
}

} // namespace
