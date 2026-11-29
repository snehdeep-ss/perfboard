// End-to-end Calculate (SK-T7): over gRPC every worked example (tests/integration/requests/calc) gives its
// source's numbers, in the same bytes as the mapping in process; two engine processes give equal reply bytes
// and calc_ids; a power budget's battery_average_ma, cited by its run's calc_id, feeds battery life, whose
// inputs echo that source; a refusal carries an ErrorInfo naming the input; and a calculation needs no
// session, answering within 50 ms while a placement job runs.

#include "CalcExamples.hpp"
#include "EngineProcess.hpp"
#include "perfboard/api/CalcMapping.hpp"
#include "perfboard/api/GrpcErrors.hpp"

#include <chrono>
#include <cstddef>
#include <format>
#include <future>
#include <gtest/gtest.h>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::api::ErrorInfoOf;
using perfboard::api::RunCalculation;
using perfboard::e2e::EngineProcess;
using perfboard::e2e::RepoRoot;
using perfboard::test_support::CalcExample;
using perfboard::test_support::CalcExampleStarting;
using perfboard::test_support::LoadCalcExamples;
using perfboard::test_support::Mismatches;

std::filesystem::path Ecc83()
{
    return RepoRoot() / "third_party/kicad/demos/ecc83/ecc83-pp.kicad_pcb";
}

// One Calculate call: its status, reply and ErrorInfo.
struct Call
{
    grpc::Status status;
    pb::CalculateResponse reply;
    std::optional<pb::ErrorInfo> error;
};

Call Calculate(pb::EngineService::Stub& stub, const pb::CalculateRequest& request)
{
    Call call;
    grpc::ClientContext context;
    call.status = stub.Calculate(&context, request, &call.reply);
    call.error = ErrorInfoOf(context);
    return call;
}

class CalculateTest : public ::testing::Test
{
protected:
    // Two engines, started side by side. The other has a 1 MB message limit, for an answer over it (the
    // worked examples are far smaller).
    static void SetUpTestSuite()
    {
        const std::filesystem::path root = Ecc83().parent_path();
        auto other = std::async(std::launch::async, [&root] {
            return std::make_unique<EngineProcess>(root, std::vector<std::string>{"--max-message-mb", "1"});
        });
        s_engine = std::make_unique<EngineProcess>(root);
        s_other = other.get();
    }
    static void TearDownTestSuite()
    {
        s_engine.reset();
        s_other.reset();
    }

    static pb::EngineService::Stub& Stub() { return s_engine->Stub(); }

    static std::unique_ptr<EngineProcess> s_engine;
    static std::unique_ptr<EngineProcess> s_other;
};

std::unique_ptr<EngineProcess> CalculateTest::s_engine;
std::unique_ptr<EngineProcess> CalculateTest::s_other;

TEST_F(CalculateTest, EveryWorkedExampleGivesItsSourcesNumbers)
{
    const std::vector<CalcExample> examples = LoadCalcExamples();
    ASSERT_FALSE(examples.empty());
    for (const CalcExample& example : examples) {
        const Call call = Calculate(Stub(), example.request);
        ASSERT_TRUE(call.status.ok()) << example.example << ": " << call.status.error_message();
        for (const std::string& mismatch : Mismatches(example, call.reply)) {
            ADD_FAILURE() << example.example << ": " << mismatch;
        }
        const auto inProcess = RunCalculation(example.request);
        ASSERT_TRUE(std::holds_alternative<pb::CalculateResponse>(inProcess)) << example.example;
        EXPECT_EQ(call.reply.SerializeAsString(),
                  std::get<pb::CalculateResponse>(inProcess).SerializeAsString())
            << example.example;
    }
}

TEST_F(CalculateTest, TwoEnginesGiveEqualReplyBytesAndCalcIds)
{
    for (const CalcExample& example : LoadCalcExamples()) {
        const Call first = Calculate(Stub(), example.request);
        const Call second = Calculate(s_other->Stub(), example.request);
        ASSERT_TRUE(first.status.ok() && second.status.ok()) << example.example;
        EXPECT_EQ(first.reply.calc_id(), second.reply.calc_id()) << example.example;
        EXPECT_EQ(first.reply.SerializeAsString(), second.reply.SerializeAsString()) << example.example;
    }
}

// The run's number, cited by the run (kind "calc", title its method version, locator its calc_id), is the
// next calculation's input; the reply echoes that source.
TEST_F(CalculateTest, APowerBudgetRunFeedsBatteryLifeByItsCalcId)
{
    const Call budget =
        Calculate(Stub(), CalcExampleStarting("TI LM26420 Table 3, p. 25 as a one-rail").request);
    ASSERT_TRUE(budget.status.ok()) << budget.status.error_message();
    const double averageMa = budget.reply.power_budget().battery_average_ma();

    pb::CalculateRequest life;
    pb::BatteryLifeRequest& request = *life.mutable_battery_life();
    request.mutable_capacity_mah()->set_value(230.0);
    *request.mutable_capacity_mah()->mutable_source() =
        CalcExampleStarting("TI SWRA478D Eq. 6").request.battery_life().capacity_mah().source();
    request.mutable_average_current_ma()->set_value(averageMa);
    pb::Source& run = *request.mutable_average_current_ma()->mutable_source();
    run.set_kind("calc");
    run.set_title(budget.reply.method_version());
    run.set_locator(budget.reply.calc_id());
    const Call answer = Calculate(Stub(), life);
    ASSERT_TRUE(answer.status.ok()) << answer.status.error_message();
    EXPECT_NEAR(answer.reply.battery_life().life_h(), 230.0 / averageMa, 1e-12);
    ASSERT_EQ(answer.reply.inputs_size(), 2);
    EXPECT_EQ(answer.reply.inputs(1).name(), "battery_life.average_current_ma");
    EXPECT_EQ(answer.reply.inputs(1).source().SerializeAsString(), run.SerializeAsString());
    EXPECT_EQ(answer.reply.inputs(1).source().title(), "power_budget/1");
    EXPECT_TRUE(answer.reply.inputs(1).source().locator().starts_with("sha256:"));
}

// A budget at its caps (32 modes, 256 loads with 100-byte names): about 0.3 MB in and 1.4 MB out, since each
// load's current in each mode comes back as an input named by its path, which repeats the load's name.
pb::CalculateRequest BudgetAtItsCaps()
{
    pb::Source source;
    source.set_kind("user");
    source.set_title("t");
    source.set_locator("l");
    const auto cited = [&source](const double value) {
        pb::CitedNumber number;
        number.set_value(value);
        *number.mutable_source() = source;
        return number;
    };
    pb::CalculateRequest request;
    pb::PowerBudgetRequest& budget = *request.mutable_power_budget();
    *budget.mutable_battery_voltage_v() = cited(3.0);
    for (int mode = 0; mode < 32; ++mode) {
        pb::PowerBudgetRequest::Mode& added = *budget.add_modes();
        added.set_name(std::format("m{:02}", mode));
        *added.mutable_duration_ms() = cited(1.0);
    }
    pb::PowerBudgetRequest::Rail& rail = *budget.add_rails();
    rail.set_name("3V");
    *rail.mutable_voltage_v() = cited(3.0);
    rail.set_regulator(pb::REGULATOR_KIND_NONE);
    for (int load = 0; load < 256; ++load) {
        pb::PowerBudgetRequest::Load& added = *budget.add_loads();
        added.set_name(std::format("{:03}{}", load, std::string(97, 'x')));
        added.set_rail("3V");
        for (const pb::PowerBudgetRequest::Mode& mode : budget.modes()) {
            pb::PowerBudgetRequest::ModeValue& value = *added.add_current_ma();
            value.set_mode(mode.name());
            *value.mutable_value() = cited(1.0);
        }
    }
    return request;
}

// The handler measures its answer: over the server's message limit it is refused with an ErrorInfo, not cut
// off by gRPC.
TEST_F(CalculateTest, AnAnswerOverTheMessageLimitIsRefused)
{
    const pb::CalculateRequest request = BudgetAtItsCaps();
    ASSERT_LT(request.ByteSizeLong(), std::size_t{1} << 20U);
    const Call answered = Calculate(Stub(), request); // 64 MB
    ASSERT_TRUE(answered.status.ok()) << answered.status.error_message();
    EXPECT_GT(answered.reply.ByteSizeLong(), std::size_t{1} << 20U);
    const Call refused = Calculate(s_other->Stub(), request); // 1 MB
    EXPECT_EQ(refused.status.error_code(), grpc::StatusCode::RESOURCE_EXHAUSTED);
    ASSERT_TRUE(refused.error.has_value());
    EXPECT_EQ(refused.error.value_or(pb::ErrorInfo{}).code(), "ANSWER_TOO_BIG");
}

TEST_F(CalculateTest, ARefusalCarriesAnErrorInfoNamingTheInput)
{
    pb::CalculateRequest unsourced = CalcExampleStarting("ST AN2867").request;
    unsourced.mutable_crystal_load()->mutable_load_capacitance_pf()->mutable_source()->clear_title();
    const Call missing = Calculate(Stub(), unsourced);
    EXPECT_EQ(missing.status.error_code(), grpc::StatusCode::INVALID_ARGUMENT);
    ASSERT_TRUE(missing.error.has_value());
    EXPECT_EQ(missing.error.value_or(pb::ErrorInfo{}).code(), "SOURCE_MISSING");
    EXPECT_EQ(missing.error.value_or(pb::ErrorInfo{}).input(), "crystal_load.load_capacitance_pf");
    EXPECT_FALSE(missing.error.value_or(pb::ErrorInfo{}).hint().empty());

    pb::CalculateRequest impedance;
    impedance.set_kind(pb::CALC_KIND_IMPEDANCE);
    const Call unbuilt = Calculate(Stub(), impedance);
    EXPECT_EQ(unbuilt.status.error_code(), grpc::StatusCode::UNIMPLEMENTED);
    ASSERT_TRUE(unbuilt.error.has_value());
    EXPECT_EQ(unbuilt.error.value_or(pb::ErrorInfo{}).code(), "NOT_IMPLEMENTED");
    EXPECT_NE(unbuilt.error.value_or(pb::ErrorInfo{}).hint().find("B217"), std::string::npos);
}

// No session in the request, none needed: a calculation answers on its own gRPC thread while the board thread
// is busy with a placement job.
TEST_F(CalculateTest, AnswersWithin50MsDuringAPlacementJob)
{
    pb::OpenSessionRequest open;
    open.set_kicad_project_path(Ecc83().string());
    pb::OpenSessionResponse opened;
    grpc::ClientContext openContext;
    ASSERT_TRUE(Stub().OpenSession(&openContext, open, &opened).ok());
    pb::OptimizePlacementRequest job;
    job.mutable_placement_job()->mutable_branch()->set_session_id(opened.session_info().session_id());
    job.mutable_placement_job()->set_intent("keep the board thread busy");
    job.mutable_placement_job()->set_moves_per_seed(1'000'000'000); // minutes of work, if not cancelled
    grpc::ClientContext jobContext;
    const std::unique_ptr<grpc::ClientReader<pb::OptimizePlacementResponse>> reader =
        Stub().OptimizePlacement(&jobContext, job);
    pb::OptimizePlacementResponse event;
    ASSERT_TRUE(reader->Read(&event));
    ASSERT_TRUE(event.job_event().has_progress()); // the search is running

    const pb::CalculateRequest request = CalcExampleStarting("ST AN2867").request;
    for (int i = 0; i < 3; ++i) {
        const auto start = std::chrono::steady_clock::now();
        const Call call = Calculate(Stub(), request);
        const auto took =
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start);
        EXPECT_TRUE(call.status.ok()) << call.status.error_message();
        EXPECT_LT(took, std::chrono::milliseconds(50));
        std::cout << "Calculate during a placement job: " << took.count() << " µs\n";
    }
    jobContext.TryCancel();
    while (reader->Read(&event)) {
    }
    EXPECT_EQ(reader->Finish().error_code(), grpc::StatusCode::CANCELLED);
    pb::CloseSessionRequest close;
    close.mutable_session_ref()->set_session_id(opened.session_info().session_id());
    pb::CloseSessionResponse closed;
    grpc::ClientContext closeContext;
    EXPECT_TRUE(Stub().CloseSession(&closeContext, close, &closed).ok());
}

} // namespace
