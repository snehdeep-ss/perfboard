// End-to-end Route (D1-T14, D1 exit check 16) on ecc83 from an empty board (it ships fully routed;
// Freerouting takes about 5 s): progress at least once a second, then one JobDone with the ApplyResult of ONE
// new revision and the route report, which Undo takes back to the exact fingerprint; a cancelled call changes
// nothing and leaves the session usable; the fields kept for later are refused before anything runs. Loom
// (M7-T6): its report over gRPC, and the Session's refusals in JobDone's ApplyResult. (The gRPC journal
// equals `run`'s: smoke, on multichannel, for both routers.) M7b-T9: Loom's counts over gRPC equal `run`'s
// route line, and `serve --loom-cross-check` cross-checks every session's Loom routes.

#include "EngineProcess.hpp"
#include "perfboard/api/GrpcErrors.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <gtest/gtest.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <sstream>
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

class RouteTest : public ::testing::Test
{
protected:
    static void SetUpTestSuite() { s_engine = std::make_unique<EngineProcess>(Ecc83().parent_path()); }
    static void TearDownTestSuite() { s_engine.reset(); }

    void SetUp() override
    {
        pb::OpenSessionRequest open;
        open.set_kicad_project_path(Ecc83().string());
        pb::OpenSessionResponse opened;
        grpc::ClientContext context;
        ASSERT_TRUE(Stub().OpenSession(&context, open, &opened).ok());
        m_sessionId = opened.session_info().session_id();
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

    // A Freerouting route of the whole board from an empty one, for this session (Freerouting by name: Loom
    // is the default since M7b-T16).
    [[nodiscard]] pb::RouteRequest Job() const
    {
        pb::RouteRequest request;
        request.mutable_route_job()->set_router("freerouting");
        request.mutable_route_job()->mutable_branch()->set_session_id(m_sessionId);
        request.mutable_route_job()->set_clear_existing(true);
        request.mutable_route_job()->set_intent("route it");
        request.mutable_route_job()->set_time_budget_ms(120'000);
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

std::unique_ptr<EngineProcess> RouteTest::s_engine;

TEST_F(RouteTest, ProgressThenOneDoneWithTheReportThatUndoTakesBackExactly)
{
    const nlohmann::json atLoad = HeadFingerprint();
    grpc::ClientContext context;
    const std::unique_ptr<grpc::ClientReader<pb::RouteResponse>> reader = Stub().Route(&context, Job());
    pb::RouteResponse response;
    std::vector<pb::JobEvent> events;
    double maxGapMs = 0.0;
    auto last = std::chrono::steady_clock::now();
    while (reader->Read(&response)) {
        const auto now = std::chrono::steady_clock::now();
        maxGapMs = std::max(maxGapMs, std::chrono::duration<double, std::milli>(now - last).count());
        last = now;
        events.push_back(response.job_event());
    }
    const grpc::Status status = reader->Finish();
    ASSERT_TRUE(status.ok()) << status.error_message();
    ASSERT_GE(events.size(), 2U);
    EXPECT_LE(maxGapMs, 1000.0);
    for (std::size_t i = 0; i + 1 < events.size(); ++i) {
        EXPECT_TRUE(events[i].has_progress()) << i;
    }
    const pb::JobDone& done = events.back().done();
    EXPECT_TRUE(done.apply_result().committed());
    EXPECT_EQ(done.apply_result().new_revision(), 1U);
    EXPECT_EQ(done.route_report().router(), "freerouting 2.5.0");
    EXPECT_EQ(done.route_report().existing_tracks(), pb::RouteReport::EXISTING_TRACKS_CLEAR);
    EXPECT_GT(done.route_report().created_items(), 0);
    EXPECT_GT(done.route_report().removed_items(), 0); // ecc83's own tracks, replaced
    EXPECT_EQ(done.apply_result().metrics().via_count(), done.route_report().via_count());
    // M7b-T4: set even when 0, so a reader can tell it from an engine made before the count.
    EXPECT_TRUE(done.route_report().has_stacked_vias());
    EXPECT_FALSE(done.summary().empty());

    pb::UndoRequest undo;
    undo.mutable_branch()->set_session_id(SessionId());
    undo.set_to_revision(0);
    pb::UndoResponse undone;
    grpc::ClientContext undoContext;
    ASSERT_TRUE(Stub().Undo(&undoContext, undo, &undone).ok());
    EXPECT_TRUE(undone.apply_result().committed());
    EXPECT_EQ(HeadFingerprint(), atLoad);
}

TEST_F(RouteTest, ACancelledRouteChangesNothingAndTheSessionStaysUsable)
{
    grpc::ClientContext context;
    const std::unique_ptr<grpc::ClientReader<pb::RouteResponse>> reader = Stub().Route(&context, Job());
    pb::RouteResponse first;
    ASSERT_TRUE(reader->Read(&first)); // Freerouting runs
    EXPECT_TRUE(first.job_event().has_progress());
    context.TryCancel();
    while (reader->Read(&first)) {
    }
    EXPECT_EQ(reader->Finish().error_code(), grpc::StatusCode::CANCELLED);
    EXPECT_EQ(Revision(), 0U); // waits for the board thread: the route is over, and changed nothing
}

TEST_F(RouteTest, FieldsKeptForLaterAreRefused)
{
    pb::RouteRequest request = Job();
    request.mutable_route_job()->add_nets("GND");
    grpc::ClientContext context;
    const std::unique_ptr<grpc::ClientReader<pb::RouteResponse>> reader = Stub().Route(&context, request);
    pb::RouteResponse response;
    EXPECT_FALSE(reader->Read(&response));
    EXPECT_EQ(reader->Finish().error_code(), grpc::StatusCode::INVALID_ARGUMENT);
    EXPECT_EQ(perfboard::api::ErrorInfoOf(context).value_or(pb::ErrorInfo{}).code(),
              code::k_unsupportedField);
    EXPECT_EQ(Revision(), 0U);
}

TEST_F(RouteTest, LoomRoutesOverGrpcAndItsRefusalsComeInJobDone)
{
    const auto eventsOf = [](const pb::RouteRequest& request) { // until the stream ends, which must be OK
        grpc::ClientContext context;
        const std::unique_ptr<grpc::ClientReader<pb::RouteResponse>> reader = Stub().Route(&context, request);
        std::vector<pb::JobEvent> events;
        pb::RouteResponse response;
        while (reader->Read(&response)) {
            events.push_back(response.job_event());
        }
        const grpc::Status status = reader->Finish();
        EXPECT_TRUE(status.ok()) << status.error_message();
        return events;
    };
    pb::RouteRequest loom = Job();
    loom.mutable_route_job()->clear_router(); // M7b-T16: no router named is Loom, the default
    const std::vector<pb::JobEvent> events = eventsOf(loom);
    ASSERT_FALSE(events.empty());
    for (std::size_t i = 0; i + 1 < events.size(); ++i) {
        EXPECT_NE(events[i].progress().stage().find("Loom's drawing"), std::string::npos) << i;
    }
    const pb::JobDone& done = events.back().done();
    ASSERT_TRUE(done.apply_result().committed()) << done.summary();
    const pb::RouteReport& report = done.route_report();
    EXPECT_EQ(report.router(), "loom 2.0");
    EXPECT_EQ(report.tracks_sha256().size(), 64U);
    EXPECT_TRUE(report.session_sha256().empty());
    EXPECT_EQ(report.unrouted_after(), 0); // ecc83: every connection
    EXPECT_GE(report.refill_ms(), 0.0);
    EXPECT_LE(report.refill_ms(), report.import_ms());
    // M7b-T9: Loom's own counts; this engine was not told to cross-check.
    ASSERT_TRUE(report.has_loom());
    EXPECT_EQ(report.loom().failed() + report.loom().not_tried(),
              report.unrouted_after()); // Loom's own count
    EXPECT_GT(report.loom().drawn_first_pass(), 0);
    EXPECT_FALSE(report.loom().has_cross_check());
    EXPECT_LE(report.search_ms(), report.router_ms());

    // Refused by the Session, not the API: gRPC says OK and the JobDone carries the code; nothing changes.
    pb::RouteRequest freeroutingLayers = Job();
    freeroutingLayers.mutable_route_job()->add_allowed_layers(0);
    const std::vector<pb::JobEvent> unsupported = eventsOf(freeroutingLayers);
    ASSERT_FALSE(unsupported.empty());
    EXPECT_EQ(unsupported.back().done().apply_result().transaction_error().code(), code::k_unsupportedField);
    pb::RouteRequest twice = loom;
    twice.mutable_route_job()->add_allowed_layers(0);
    twice.mutable_route_job()->add_allowed_layers(0);
    const std::vector<pb::JobEvent> repeated = eventsOf(twice);
    ASSERT_FALSE(repeated.empty());
    EXPECT_EQ(repeated.back().done().apply_result().transaction_error().code(), "INVALID_JOB");
    EXPECT_EQ(Revision(), 1U);
}

// `perfboard-engine run --loom-cross-check` on ecc83 with one Loom route from an empty board: the route
// line's body (stdout only).
nlohmann::json RunLoomRoute(const std::filesystem::path& folder)
{
    const std::filesystem::path requests = folder / "loom-route.jsonl";
    std::ofstream(requests)
        << R"({"route": {"router": "loom", "clear_existing": true, "intent": "route it", "time_budget_ms": 120000}})"
        << "\n";
    const std::string command = perfboard::e2e::EngineBinary().string() + " run '" + Ecc83().string() +
                                "' '" + requests.string() + "' --loom-cross-check 2>/dev/null";
    // NOLINTNEXTLINE(cert-env33-c): runs our own engine binary on our own paths (no outside input)
    const std::unique_ptr<FILE, int (*)(FILE*)> pipe(popen(command.c_str(), "r"), pclose);
    std::string output;
    std::array<char, 4096> buffer{};
    while (pipe && fgets(buffer.data(), static_cast<int>(buffer.size()), pipe.get()) != nullptr) {
        output += buffer.data();
    }
    std::istringstream lines(output);
    for (std::string line; std::getline(lines, line);) {
        const nlohmann::json parsed = nlohmann::json::parse(line, nullptr, false);
        if (parsed.is_object() && parsed.contains("route")) {
            return parsed["route"];
        }
    }
    ADD_FAILURE() << "no route line in: " << output;
    return {};
}

// M7b-T9: an engine started with --loom-cross-check gives the same Loom counts over gRPC as `run`'s route
// line, the cross-check's too.
TEST_F(RouteTest, LoomsCountsOverGrpcEqualRunsRouteLineAndTheCrossCheckIsOn)
{
    EngineProcess engine(Ecc83().parent_path(), {"--loom-cross-check"});
    pb::OpenSessionRequest open;
    open.set_kicad_project_path(Ecc83().string());
    pb::OpenSessionResponse opened;
    grpc::ClientContext openContext;
    ASSERT_TRUE(engine.Stub().OpenSession(&openContext, open, &opened).ok());
    pb::RouteRequest request;
    pb::RouteJob& job = *request.mutable_route_job();
    job.mutable_branch()->set_session_id(opened.session_info().session_id());
    job.set_router("loom");
    job.set_clear_existing(true);
    job.set_intent("route it");
    job.set_time_budget_ms(120'000);
    grpc::ClientContext context;
    const std::unique_ptr<grpc::ClientReader<pb::RouteResponse>> reader =
        engine.Stub().Route(&context, request);
    pb::RouteResponse response;
    pb::JobDone done;
    while (reader->Read(&response)) {
        if (response.job_event().has_done()) {
            done = response.job_event().done();
        }
    }
    ASSERT_TRUE(reader->Finish().ok());
    ASSERT_TRUE(done.apply_result().committed()) << done.summary();
    const pb::RouteReport& report = done.route_report();
    ASSERT_TRUE(report.has_loom());
    const pb::LoomCounts& counts = report.loom();

    const nlohmann::json line = RunLoomRoute(engine.GetFolderConst());
    ASSERT_TRUE(line.contains("loom")) << line.dump();
    const nlohmann::json& loom = line["loom"];
    EXPECT_EQ(report.tracks_sha256(),
              line["report"]["router"]["tracks_sha256"].get<std::string>()); // the same route
    EXPECT_EQ(counts.planned(), loom["planned"]);
    EXPECT_EQ(counts.drawn_first_pass(), loom["drawn_planned"]);
    EXPECT_EQ(counts.drawn_in_passes(), loom["drawn_rip_up"]);
    EXPECT_EQ(counts.drawn_fallback(), loom["drawn_fallback"]);
    EXPECT_EQ(counts.fallback_tries(), loom["fallback_tries"]);
    EXPECT_EQ(counts.failed(), loom["failed"]);
    EXPECT_EQ(counts.not_tried(), loom["not_tried"]);
    EXPECT_EQ(counts.own_check_refused(), loom["own_check_refused"]);
    EXPECT_EQ(counts.refused_by_walls(), loom["refused_by_walls"]);
    EXPECT_EQ(counts.refused_by_copper(), loom["refused_by_copper"]);
    EXPECT_EQ(counts.refused_by_own_via(), loom["refused_by_own_via"]);
    EXPECT_EQ(counts.vias_cleaned(), loom["vias_cleaned"]);
    EXPECT_EQ(counts.no_access(), loom["no_access"]);
    EXPECT_EQ(counts.vias(), loom["vias"]);
    EXPECT_EQ(counts.passes(), loom["rip_up_passes"]);
    EXPECT_EQ(counts.tries(), loom["rip_up_tries"]);
    EXPECT_EQ(counts.searches(), loom["searches"]);
    ASSERT_TRUE(counts.has_cross_check());
    ASSERT_TRUE(loom.contains("cross_check")) << loom.dump();
    ASSERT_TRUE(counts.cross_check().error().empty()) << counts.cross_check().error(); // the check ran
    EXPECT_GT(counts.cross_check().pieces(), 0);
    EXPECT_EQ(counts.cross_check().pieces(), loom["cross_check"]["pieces"]);
    EXPECT_EQ(counts.cross_check().differences(), loom["cross_check"]["differences"]);
}

} // namespace
