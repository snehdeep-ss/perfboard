// End-to-end OptimizePlacement (D1-T8, D1 exit check 7) on ecc83 from its scramble: progress at least once a
// second, then one JobDone with the ApplyResult of ONE new revision, which Undo takes back to the exact
// fingerprint; an illegal winner is refused and commits nothing; a cancelled call commits nothing, frees the
// board within 200 ms (B213) and leaves the session usable; fields kept for branches are refused. (The gRPC
// journal equals `run`'s: smoke.)

#include "EngineProcess.hpp"
#include "perfboard/api/GrpcErrors.hpp"

#include <chrono>
#include <fstream>
#include <google/protobuf/util/json_util.h>
#include <gtest/gtest.h>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::e2e::EngineProcess;
using perfboard::e2e::RepoRoot;
namespace code = perfboard::api::error_code;

std::filesystem::path Ecc83()
{
    return RepoRoot() / "third_party/kicad/demos/ecc83/ecc83-pp.kicad_pcb";
}

// The body of the first line of ecc83's job file that starts with `prefix` ({"apply" or
// {"optimize_placement").
std::string LineBody(const std::string& prefix)
{
    std::ifstream in(RepoRoot() / "tests/integration/requests/ecc83-scramble.jsonl");
    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with(prefix)) {
            return nlohmann::json::parse(line).begin().value().dump();
        }
    }
    return "{}";
}

class PlacementTest : public ::testing::Test
{
protected:
    static void SetUpTestSuite() { s_engine = std::make_unique<EngineProcess>(Ecc83().parent_path()); }
    static void TearDownTestSuite() { s_engine.reset(); }

    // A session on ecc83 with the scramble applied (revision 1).
    void SetUp() override
    {
        pb::OpenSessionRequest open;
        open.set_kicad_project_path(Ecc83().string());
        pb::OpenSessionResponse opened;
        grpc::ClientContext openContext;
        ASSERT_TRUE(Stub().OpenSession(&openContext, open, &opened).ok());
        m_sessionId = opened.session_info().session_id();
        pb::ApplyRequest scramble;
        ASSERT_TRUE(google::protobuf::util::JsonStringToMessage(LineBody(R"({"apply")"),
                                                                scramble.mutable_transaction())
                        .ok());
        scramble.mutable_transaction()->mutable_branch()->set_session_id(m_sessionId);
        pb::ApplyResponse applied;
        grpc::ClientContext applyContext;
        ASSERT_TRUE(Stub().Apply(&applyContext, scramble, &applied).ok());
        ASSERT_TRUE(applied.apply_result().committed());
    }
    void TearDown() override
    {
        pb::CloseSessionRequest close;
        close.mutable_session_ref()->set_session_id(m_sessionId);
        pb::CloseSessionResponse closed;
        grpc::ClientContext context;
        static_cast<void>(Stub().CloseSession(&context, close, &closed));
    }

    static pb::EngineService::Stub& Stub() { return s_engine->Stub(); }

    // ecc83's job from its request file, for this session.
    [[nodiscard]] pb::OptimizePlacementRequest Job() const
    {
        pb::OptimizePlacementRequest request;
        EXPECT_TRUE(google::protobuf::util::JsonStringToMessage(LineBody(R"({"optimize_placement")"),
                                                                request.mutable_placement_job())
                        .ok());
        request.mutable_placement_job()->mutable_branch()->set_session_id(m_sessionId);
        return request;
    }

    [[nodiscard]] std::uint64_t Revision() const
    {
        pb::GetSessionInfoRequest request;
        request.mutable_session_ref()->set_session_id(m_sessionId);
        pb::GetSessionInfoResponse response;
        grpc::ClientContext context;
        EXPECT_TRUE(Stub().GetSessionInfo(&context, request, &response).ok());
        return response.session_info().revision();
    }

    [[nodiscard]] nlohmann::json HeadFingerprint() const
    {
        pb::GetJournalRequest request;
        request.mutable_session_ref()->set_session_id(m_sessionId);
        pb::GetJournalResponse response;
        grpc::ClientContext context;
        EXPECT_TRUE(Stub().GetJournal(&context, request, &response).ok());
        return nlohmann::json::parse(response.journal_blob().journal_json())["journal"]["head_fingerprint"];
    }

    [[nodiscard]] const std::string& SessionId() const noexcept { return m_sessionId; }

    static std::unique_ptr<EngineProcess> s_engine;

private:
    std::string m_sessionId;
};

std::unique_ptr<EngineProcess> PlacementTest::s_engine;

// The events of one OptimizePlacement call, the longest wait between two (the call's start included), and
// its status.
struct Stream
{
    std::vector<pb::JobEvent> events;
    double maxGapMs = 0.0;
    grpc::Status status;
};

Stream RunJob(pb::EngineService::Stub& stub, const pb::OptimizePlacementRequest& request)
{
    Stream out;
    grpc::ClientContext context;
    const std::unique_ptr<grpc::ClientReader<pb::OptimizePlacementResponse>> reader =
        stub.OptimizePlacement(&context, request);
    pb::OptimizePlacementResponse response;
    auto last = std::chrono::steady_clock::now();
    while (reader->Read(&response)) {
        const auto now = std::chrono::steady_clock::now();
        out.maxGapMs = std::max(out.maxGapMs, std::chrono::duration<double, std::milli>(now - last).count());
        last = now;
        out.events.push_back(response.job_event());
    }
    out.status = reader->Finish();
    return out;
}

TEST_F(PlacementTest, ProgressThenOneDoneWithOneRevisionThatUndoTakesBackExactly)
{
    const nlohmann::json scrambled = HeadFingerprint();
    pb::OptimizePlacementRequest request = Job();
    request.mutable_placement_job()->set_moves_per_seed(1'500'000); // about 1.5 s: several progress events
    const Stream stream = RunJob(Stub(), request);
    ASSERT_TRUE(stream.status.ok()) << stream.status.error_message();
    ASSERT_GE(stream.events.size(), 3U);
    for (std::size_t i = 0; i + 1 < stream.events.size(); ++i) {
        EXPECT_TRUE(stream.events[i].has_progress()) << i;
        EXPECT_EQ(stream.events[i].job_id(), stream.events.back().job_id());
    }
    EXPECT_LE(stream.maxGapMs, 1'000.0); // at least once a second
    ASSERT_TRUE(stream.events.back().has_done());
    const pb::JobDone& done = stream.events.back().done();
    EXPECT_TRUE(done.apply_result().committed());
    EXPECT_EQ(done.apply_result().new_revision(), 2U);
    EXPECT_TRUE(done.placement_report().legal());
    EXPECT_EQ(done.placement_report().seeds_size(), 8);
    EXPECT_LT(done.placement_report().after().hpwl_nm(), done.placement_report().before().hpwl_nm());
    EXPECT_FALSE(done.summary().empty());
    EXPECT_EQ(Revision(), 2U);
    pb::UndoRequest undo;
    undo.mutable_branch()->set_session_id(SessionId());
    undo.set_to_revision(1);
    pb::UndoResponse undone;
    grpc::ClientContext context;
    ASSERT_TRUE(Stub().Undo(&context, undo, &undone).ok());
    EXPECT_TRUE(undone.apply_result().committed());
    EXPECT_EQ(HeadFingerprint(), scrambled);
}

TEST_F(PlacementTest, AnIllegalWinnerIsRefusedAndCommitsNothing)
{
    pb::OptimizePlacementRequest request = Job();
    pb::PlaceOnEdge* rule = request.mutable_placement_job()->add_edge_rules();
    rule->mutable_item()->set_refdes(
        "U1"); // the tube on the left edge's middle, where the fixed connectors are
    rule->set_edge(pb::EDGE_LEFT);
    rule->set_position_along(0.5);
    const Stream stream = RunJob(Stub(), request);
    ASSERT_TRUE(stream.status.ok()) << stream.status.error_message();
    ASSERT_FALSE(stream.events.empty());
    ASSERT_TRUE(stream.events.back().has_done());
    const pb::ApplyResult& result = stream.events.back().done().apply_result();
    EXPECT_FALSE(result.committed());
    EXPECT_EQ(result.transaction_error().code(), "PLACEMENT_NOT_LEGAL");
    EXPECT_GT(result.transaction_error().involved_size(), 0);
    EXPECT_FALSE(stream.events.back().done().placement_report().legal());
    EXPECT_EQ(Revision(), 1U);
}

TEST_F(PlacementTest, ACancelledCallCommitsNothingAndTheSessionStaysUsable)
{
    pb::OptimizePlacementRequest request = Job();
    request.mutable_placement_job()->set_moves_per_seed(1'000'000'000); // minutes of work, if not cancelled
    grpc::ClientContext context;
    const std::unique_ptr<grpc::ClientReader<pb::OptimizePlacementResponse>> reader =
        Stub().OptimizePlacement(&context, request);
    pb::OptimizePlacementResponse first;
    ASSERT_TRUE(reader->Read(&first));
    EXPECT_TRUE(first.job_event().has_progress());
    const auto cancelledAt = std::chrono::steady_clock::now();
    context.TryCancel();
    while (reader->Read(&first)) {
    }
    EXPECT_EQ(reader->Finish().error_code(), grpc::StatusCode::CANCELLED);
    EXPECT_EQ(Revision(), 1U); // waits for the board thread: the job is over, and committed nothing
    // B213 (TO_ENGINE item 22): the board is free soon after a cancel, not a whole progress beat (250 ms)
    // later. Release only: in a Debug build 4,096 tries can take longer than the bound.
    const auto freeAfter =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - cancelledAt);
    std::cout << "cancel to a free board: " << freeAfter.count() << " ms\n";
#ifdef NDEBUG
    EXPECT_LT(freeAfter, std::chrono::milliseconds(200));
#endif
    const Stream again = RunJob(Stub(), Job());
    ASSERT_TRUE(again.status.ok()) << again.status.error_message();
    EXPECT_TRUE(again.events.back().done().apply_result().committed());
}

TEST_F(PlacementTest, AWrongSessionIsRefusedWithoutProgress)
{
    pb::OptimizePlacementRequest request = Job();
    request.mutable_placement_job()->mutable_branch()->set_session_id("not-a-session");
    grpc::ClientContext context;
    const std::unique_ptr<grpc::ClientReader<pb::OptimizePlacementResponse>> reader =
        Stub().OptimizePlacement(&context, request);
    pb::OptimizePlacementResponse response;
    EXPECT_FALSE(reader->Read(&response)); // refused at once: no progress, no done
    EXPECT_EQ(reader->Finish().error_code(), grpc::StatusCode::NOT_FOUND);
    EXPECT_EQ(perfboard::api::ErrorInfoOf(context).value_or(pb::ErrorInfo{}).code(), code::k_unknownSession);
    EXPECT_EQ(Revision(), 1U);
}

TEST(PlacementStopTest, AServerStopCancelsARunningJobAndExitsAtOnce)
{
    EngineProcess engine(Ecc83().parent_path());
    pb::OpenSessionRequest open;
    open.set_kicad_project_path(Ecc83().string());
    pb::OpenSessionResponse opened;
    grpc::ClientContext openContext;
    ASSERT_TRUE(engine.Stub().OpenSession(&openContext, open, &opened).ok());
    pb::OptimizePlacementRequest request;
    request.mutable_placement_job()->mutable_branch()->set_session_id(opened.session_info().session_id());
    request.mutable_placement_job()->set_moves_per_seed(1'000'000'000); // minutes of work, if not cancelled
    grpc::ClientContext context;
    const std::unique_ptr<grpc::ClientReader<pb::OptimizePlacementResponse>> reader =
        engine.Stub().OptimizePlacement(&context, request);
    pb::OptimizePlacementResponse first;
    ASSERT_TRUE(reader->Read(&first)); // the job runs
    const auto stopping = std::chrono::steady_clock::now();
    EXPECT_EQ(engine.Stop(), 0); // SIGTERM: the job is cancelled, the engine closes the session and exits
    EXPECT_LT(std::chrono::steady_clock::now() - stopping, std::chrono::seconds(5));
}

TEST_F(PlacementTest, FieldsKeptForBranchesAreRefused)
{
    pb::OptimizePlacementRequest request = Job();
    request.mutable_placement_job()->set_candidates_to_return(3);
    grpc::ClientContext context;
    const std::unique_ptr<grpc::ClientReader<pb::OptimizePlacementResponse>> reader =
        Stub().OptimizePlacement(&context, request);
    pb::OptimizePlacementResponse response;
    EXPECT_FALSE(reader->Read(&response));
    EXPECT_EQ(reader->Finish().error_code(), grpc::StatusCode::INVALID_ARGUMENT);
    const std::optional<pb::ErrorInfo> error = perfboard::api::ErrorInfoOf(context);
    ASSERT_TRUE(error.has_value());
    EXPECT_EQ(error.value_or(pb::ErrorInfo{}).code(), code::k_unsupportedField);
    EXPECT_EQ(Revision(), 1U);
}

} // namespace
