// End-to-end tests (M3-T5+): a gRPC client with no KiCad starts `perfboard-engine serve` and checks sessions,
// edits, DRC, AI views, pictures (D1-T3), call-level errors, shutdown and repeated open/close. One engine per
// test suite (each suite is one CTest test: KiCad starts once per suite, not per case).

#include "EngineProcess.hpp"
#include "perfboard/api/EngineFacts.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/api/SchematicMapping.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib> // mkdtemp
#include <format>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/wait.h> // WIFEXITED
#include <tuple>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::api::ErrorInfoOf;
using perfboard::e2e::CorpusBoards;
using perfboard::e2e::EngineBinary;
using perfboard::e2e::EngineProcess;
using perfboard::e2e::ExtraEnvironment;
using perfboard::e2e::RepoRoot;
namespace code = perfboard::api::error_code;

std::filesystem::path DemosRoot()
{
    return RepoRoot() / "third_party/kicad/demos";
}

std::filesystem::path Ecc83()
{
    return DemosRoot() / "ecc83/ecc83-pp.kicad_pcb";
}

// The outcome of one call: its status and the ErrorInfo the server sent with it (if any).
struct CallResult
{
    grpc::StatusCode code = grpc::StatusCode::OK;
    std::string errorCode; // empty: no ErrorInfo
    std::string hint;      // the ErrorInfo's hint
    std::string message;   // the ErrorInfo's message
};

template <typename TCall> CallResult Call(const TCall& call)
{
    grpc::ClientContext context;
    const grpc::Status status = call(context);
    const std::optional<pb::ErrorInfo> error = ErrorInfoOf(context);
    return {status.error_code(), error ? error->code() : std::string(), error ? error->hint() : std::string(),
            error ? error->message() : std::string()};
}

CallResult Open(pb::EngineService::Stub& stub, const pb::OpenSessionRequest& request, std::string* sessionId)
{
    pb::OpenSessionResponse response;
    const CallResult result =
        Call([&](grpc::ClientContext& context) { return stub.OpenSession(&context, request, &response); });
    if (sessionId != nullptr) {
        *sessionId = response.session_info().session_id();
    }
    return result;
}

pb::OpenSessionRequest OpenRequest(const std::filesystem::path& board)
{
    pb::OpenSessionRequest request;
    request.set_kicad_project_path(board.string());
    return request;
}

CallResult Close(pb::EngineService::Stub& stub, const std::string& sessionId)
{
    pb::CloseSessionRequest request;
    request.mutable_session_ref()->set_session_id(sessionId);
    pb::CloseSessionResponse response;
    return Call(
        [&](grpc::ClientContext& context) { return stub.CloseSession(&context, request, &response); });
}

// The board's metrics as M2's in-process Session gives them: `perfboard-engine run` with one request the
// planner rejects (an op kind M3 doesn't do), whose result carries the unchanged board's metrics.
std::pair<std::int64_t, std::int64_t> InProcessMetrics(const std::filesystem::path& board,
                                                       const EngineProcess& engine)
{
    const std::filesystem::path requests = engine.GetFolderConst() / "metrics.jsonl";
    std::ofstream(requests) << R"({"apply": {"ops": [{"op_id": "a", "add_via": {}}]}})" << "\n";
    const std::string command =
        EngineBinary().string() + " run '" + board.string() + "' '" + requests.string() + "' 2>/dev/null";
    // NOLINTNEXTLINE(cert-env33-c): runs our own engine binary on our own paths (no outside input)
    const std::unique_ptr<FILE, int (*)(FILE*)> pipe(popen(command.c_str(), "r"), pclose);
    std::string output;
    std::array<char, 4096> buffer{};
    while (pipe && fgets(buffer.data(), static_cast<int>(buffer.size()), pipe.get()) != nullptr) {
        output += buffer.data();
    }
    // nlohmann writes keys in order: "metrics" comes before "metrics_delta".
    std::smatch length;
    std::smatch unrouted;
    EXPECT_TRUE(std::regex_search(output, length, std::regex(R"("ratsnest_length_nm":(-?\d+))"))) << output;
    EXPECT_TRUE(std::regex_search(output, unrouted, std::regex(R"("unrouted_connections":(-?\d+))")))
        << output;
    return {std::stoll(unrouted[1].str()), std::stoll(length[1].str())};
}

// ── Sessions: one engine for the whole suite ──

class SessionsTest : public ::testing::Test
{
protected:
    static void SetUpTestSuite() { s_engine = std::make_unique<EngineProcess>(DemosRoot()); }
    static void TearDownTestSuite() { s_engine.reset(); }
    static pb::EngineService::Stub& Stub() { return s_engine->Stub(); }

    static std::unique_ptr<EngineProcess> s_engine;
};

std::unique_ptr<EngineProcess> SessionsTest::s_engine;

// Open → the metrics equal the in-process Session's; close; then the next board, in the same engine.
TEST_F(SessionsTest, EachCoreBoardOpensWithTheInProcessMetrics)
{
    for (const std::filesystem::path& board : CorpusBoards("core")) {
        SCOPED_TRACE(board.filename().string());
        pb::OpenSessionResponse opened;
        const CallResult open = Call([&](grpc::ClientContext& context) {
            return Stub().OpenSession(&context, OpenRequest(board), &opened);
        });
        ASSERT_EQ(open.code, grpc::StatusCode::OK) << open.errorCode;
        const pb::SessionInfo& info = opened.session_info();
        EXPECT_EQ(info.session_id().size(), 36U); // a UUID
        EXPECT_EQ(info.main_branch_id(), "main");
        EXPECT_EQ(info.revision(), 0U);
        EXPECT_FALSE(info.engine_version().empty());

        pb::GetMetricsRequest metricsRequest;
        metricsRequest.mutable_branch_ref()->set_session_id(info.session_id());
        pb::GetMetricsResponse metrics;
        ASSERT_EQ(Call([&](grpc::ClientContext& context) {
                      return Stub().GetMetrics(&context, metricsRequest, &metrics);
                  }).code,
                  grpc::StatusCode::OK);
        const auto [unrouted, length] = InProcessMetrics(board, *s_engine);
        EXPECT_EQ(metrics.design_metrics().unrouted_connections(), unrouted);
        EXPECT_EQ(metrics.design_metrics().ratsnest_length_nm(), length);
        EXPECT_EQ(info.metrics().ratsnest_length_nm(), length);
        EXPECT_FALSE(metrics.design_metrics().has_drc_errors()); // no DRC ran

        EXPECT_EQ(Close(Stub(), info.session_id()).code, grpc::StatusCode::OK);
    }
}

// What `perfboard-engine --version` prints (L1-T10), whole.
std::string VersionOutput()
{
    const std::string command = EngineBinary().string() + " --version 2>/dev/null";
    // NOLINTNEXTLINE(cert-env33-c): runs our own engine binary (no outside input)
    const std::unique_ptr<FILE, int (*)(FILE*)> pipe(popen(command.c_str(), "r"), pclose);
    std::string output;
    std::array<char, 4096> buffer{};
    while (pipe && fgets(buffer.data(), static_cast<int>(buffer.size()), pipe.get()) != nullptr) {
        output += buffer.data();
    }
    return output;
}

// The facts of a SessionInfo back in the engine's own form, for api::VersionLines.
perfboard::api::EngineFacts FactsOf(const pb::EngineFacts& facts)
{
    perfboard::api::EngineFacts back{.version = facts.version(),
                                     .engineCommit = facts.engine_commit(),
                                     .kicadCommit = facts.kicad_commit(),
                                     .sourceAddress = facts.source_address(),
                                     .kicad = {.versionName = facts.kicad_version(),
                                               .newestBoardFileVersion = facts.newest_board_file_version(),
                                               .exportTargets = {}}};
    for (const pb::KicadRelease& release : facts.export_releases()) {
        back.kicad.exportTargets.push_back({release.name(), release.id(), release.board_file_version()});
    }
    return back;
}

// L1-T10 (B667): every SessionInfo says what the engine is (the version label and source address the build
// was given, the commits engine_version names, KiCad's file facts), and `perfboard-engine --version` prints
// the same.
TEST_F(SessionsTest, TheSessionInfoSaysWhatTheEngineIsAsVersionDoes)
{
    pb::OpenSessionResponse opened;
    ASSERT_EQ(Call([&](grpc::ClientContext& context) {
                  return Stub().OpenSession(&context, OpenRequest(Ecc83()), &opened);
              }).code,
              grpc::StatusCode::OK);
    // No ASSERT from here to the close: a failed case must not leave the suite's engine with a session open.
    const pb::SessionInfo& info = opened.session_info();
    EXPECT_TRUE(info.has_engine_facts());
    const pb::EngineFacts& facts = info.engine_facts();
    EXPECT_EQ(facts.version(), PERFBOARD_VERSION_LABEL);
    EXPECT_EQ(facts.source_address(), PERFBOARD_SOURCE_ADDRESS_TEXT);
    EXPECT_EQ(info.engine_version(), "engine " + facts.engine_commit() + ", KiCad " + facts.kicad_commit());
    EXPECT_TRUE(facts.kicad_version().starts_with("KiCad ")) << facts.kicad_version();
    EXPECT_FALSE(facts.export_releases().empty());
    for (const pb::KicadRelease& release : facts.export_releases()) {
        EXPECT_EQ(release.name(), "KiCad " + release.id());
        EXPECT_LT(release.board_file_version(), facts.newest_board_file_version()) << release.name();
    }
    std::string lines;
    for (const std::string& line : perfboard::api::VersionLines(FactsOf(facts))) {
        lines += line + "\n";
    }
    EXPECT_EQ(VersionOutput(), lines);

    pb::GetSessionInfoRequest request;
    request.mutable_session_ref()->set_session_id(info.session_id());
    pb::GetSessionInfoResponse again;
    EXPECT_EQ(Call([&](grpc::ClientContext& context) {
                  return Stub().GetSessionInfo(&context, request, &again);
              }).code,
              grpc::StatusCode::OK);
    EXPECT_EQ(again.session_info().engine_facts().SerializeAsString(), facts.SerializeAsString());
    EXPECT_EQ(Close(Stub(), info.session_id()).code, grpc::StatusCode::OK);
}

// L1-T4: the open's facts (the warnings at open): RoyalBlue54L-Feather's net class USB_DIFF sets its USB
// pair's width and gap away from KiCad's defaults; the same facts come with every SessionInfo of the session.
TEST_F(SessionsTest, TheOpenGivesTheBoardsOpenFactsInEverySessionInfo)
{
    pb::OpenSessionResponse opened;
    ASSERT_EQ(Call([&](grpc::ClientContext& context) {
                  return Stub().OpenSession(
                      &context,
                      OpenRequest(DemosRoot() / "royalblue54L_feather/RoyalBlue54L-Feather.kicad_pcb"),
                      &opened);
              }).code,
              grpc::StatusCode::OK);
    // No ASSERT from here to the close: a failed case must not leave the suite's engine with a session open.
    const pb::SessionInfo& info = opened.session_info();
    EXPECT_TRUE(info.has_open_facts());
    const pb::OpenFacts& facts = info.open_facts();
    EXPECT_EQ(facts.project_file(), "RoyalBlue54L-Feather.kicad_pro");
    EXPECT_EQ(facts.rules_file(), "");
    EXPECT_EQ(facts.pair_length_rules_size(), 1);
    if (facts.pair_length_rules_size() == 1) {
        const pb::PairLengthRule& rule = facts.pair_length_rules(0);
        EXPECT_EQ(rule.source(), pb::PairLengthRule::SOURCE_NET_CLASS);
        EXPECT_EQ(rule.name(), "USB_DIFF");
        EXPECT_EQ(std::vector<std::string>(rule.kinds().begin(), rule.kinds().end()),
                  (std::vector<std::string>{"diff_pair_width", "diff_pair_gap"}));
        EXPECT_EQ(rule.diff_pair_width_nm(), 125'000);
        EXPECT_EQ(rule.diff_pair_gap_nm(), 203'200);
        EXPECT_EQ(rule.pairs_size(), 1);
        if (rule.pairs_size() > 0) {
            EXPECT_EQ(rule.pairs(0), "/Debugger/D+ / /Debugger/D-");
        }
    }
    EXPECT_EQ(facts.grid_parts_size(), 1); // measured 2026-11-29 (B947): one BGA-class part
    EXPECT_EQ(facts.pour_ties_size(), 0);

    pb::GetSessionInfoRequest request;
    request.mutable_session_ref()->set_session_id(info.session_id());
    pb::GetSessionInfoResponse again;
    EXPECT_EQ(Call([&](grpc::ClientContext& context) {
                  return Stub().GetSessionInfo(&context, request, &again);
              }).code,
              grpc::StatusCode::OK);
    EXPECT_EQ(again.session_info().open_facts().SerializeAsString(), facts.SerializeAsString());
    EXPECT_EQ(Close(Stub(), info.session_id()).code, grpc::StatusCode::OK);
}

// L1-T4: a BGA-class part is named as the views name it (tinytapeout's J4, a board-to-board connector with a
// grid of surface pads under it).
TEST_F(SessionsTest, TheOpenNamesBgaClassPartsAsTheViewsDo)
{
    pb::OpenSessionResponse opened;
    ASSERT_EQ(Call([&](grpc::ClientContext& context) {
                  return Stub().OpenSession(
                      &context, OpenRequest(DemosRoot() / "tiny_tapeout/tinytapeout-demo.kicad_pcb"),
                      &opened);
              }).code,
              grpc::StatusCode::OK);
    const pb::OpenFacts& facts = opened.session_info().open_facts(); // no ASSERT before the close (above)
    EXPECT_EQ(facts.grid_parts_size(), 1);
    if (facts.grid_parts_size() == 1) {
        EXPECT_EQ(facts.grid_parts(0).part(), "J4");
        EXPECT_EQ(facts.grid_parts(0).pads(), 80U);
        EXPECT_EQ(facts.grid_parts(0).pads_under(), 36U);
        EXPECT_EQ(facts.grid_parts(0).nets_under(), 26U);
    }
    EXPECT_EQ(Close(Stub(), opened.session_info().session_id()).code, grpc::StatusCode::OK);
}

TEST_F(SessionsTest, ASecondOpenIsRefused)
{
    std::string sessionId;
    ASSERT_EQ(Open(Stub(), OpenRequest(Ecc83()), &sessionId).code, grpc::StatusCode::OK);
    const CallResult second = Open(Stub(), OpenRequest(Ecc83()), nullptr);
    EXPECT_EQ(second.code, grpc::StatusCode::FAILED_PRECONDITION);
    EXPECT_EQ(second.errorCode, code::k_sessionOpen);
    EXPECT_EQ(Close(Stub(), sessionId).code, grpc::StatusCode::OK);
}

TEST_F(SessionsTest, AWrongOrClosedSessionIdIsUnknown)
{
    pb::GetSessionInfoRequest request;
    request.mutable_session_ref()->set_session_id("not-a-session");
    pb::GetSessionInfoResponse response;
    const CallResult wrong = Call(
        [&](grpc::ClientContext& context) { return Stub().GetSessionInfo(&context, request, &response); });
    EXPECT_EQ(wrong.code, grpc::StatusCode::NOT_FOUND);
    EXPECT_EQ(wrong.errorCode, code::k_unknownSession);

    std::string sessionId;
    ASSERT_EQ(Open(Stub(), OpenRequest(Ecc83()), &sessionId).code, grpc::StatusCode::OK);
    ASSERT_EQ(Close(Stub(), sessionId).code, grpc::StatusCode::OK);
    request.mutable_session_ref()->set_session_id(sessionId);
    const CallResult closed = Call(
        [&](grpc::ClientContext& context) { return Stub().GetSessionInfo(&context, request, &response); });
    EXPECT_EQ(closed.errorCode, code::k_unknownSession);
    EXPECT_EQ(Close(Stub(), sessionId).errorCode, code::k_unknownSession);
}

TEST_F(SessionsTest, ABoardOutsideTheRootIsRefused)
{
    const std::filesystem::path outside = RepoRoot() / "tests/boards/embedded-fonts/embedded-fonts.kicad_pcb";
    EXPECT_EQ(Open(Stub(), OpenRequest(outside), nullptr).errorCode, code::k_boardOutsideRoot);
    // ".." can't climb out: the path is made canonical first.
    const std::filesystem::path climbing =
        DemosRoot() / "../../../tests/boards/embedded-fonts/embedded-fonts.kicad_pcb";
    const CallResult climb = Open(Stub(), OpenRequest(climbing), nullptr);
    EXPECT_EQ(climb.code, grpc::StatusCode::PERMISSION_DENIED);
    EXPECT_EQ(climb.errorCode, code::k_boardOutsideRoot);
}

// A relative path is taken inside the board root.
TEST_F(SessionsTest, ARelativePathIsTakenInsideTheRoot)
{
    std::string sessionId;
    ASSERT_EQ(Open(Stub(), OpenRequest("ecc83/ecc83-pp.kicad_pcb"), &sessionId).code, grpc::StatusCode::OK);
    EXPECT_EQ(Close(Stub(), sessionId).code, grpc::StatusCode::OK);
}

TEST_F(SessionsTest, RequestsM3CantHonourAreRefusedNeverIgnored)
{
    pb::OpenSessionRequest seeded = OpenRequest(Ecc83());
    seeded.set_seed(7);
    EXPECT_EQ(Open(Stub(), seeded, nullptr).errorCode, code::k_unsupportedSeed);

    pb::OpenSessionRequest withFab = OpenRequest(Ecc83());
    withFab.mutable_fab()->set_name("jlcpcb");
    EXPECT_EQ(Open(Stub(), withFab, nullptr).errorCode, code::k_unsupportedField);

    pb::OpenSessionRequest newDesign;
    newDesign.mutable_new_design()->set_name("blank");
    EXPECT_EQ(Open(Stub(), newDesign, nullptr).errorCode, code::k_unsupportedField);

    pb::OpenSessionRequest pinned = OpenRequest(Ecc83());
    pinned.set_pin_engine_version("engine 0000000, KiCad 0000000");
    EXPECT_EQ(Open(Stub(), pinned, nullptr).errorCode, code::k_engineVersionMismatch);

    EXPECT_EQ(Open(Stub(), OpenRequest(DemosRoot() / "no/such/board.kicad_pcb"), nullptr).errorCode,
              code::k_boardNotFound);
    EXPECT_EQ(Open(Stub(), OpenRequest(DemosRoot() / "ecc83/ecc83-pp.kicad_pro"), nullptr).errorCode,
              code::k_badBoardPath);
}

TEST_F(SessionsTest, AnRpcNotBuiltYetAnswersUnimplementedWithAnErrorInfo)
{
    pb::CreateBranchRequest request;
    pb::CreateBranchResponse response;
    const CallResult result =
        Call([&](grpc::ClientContext& context) { return Stub().CreateBranch(&context, request, &response); });
    EXPECT_EQ(result.code, grpc::StatusCode::UNIMPLEMENTED);
    EXPECT_EQ(result.errorCode, code::k_notImplemented); // every RPC is walked in the Unbuilt suite (M4-T12)
}

// ── Edits over gRPC (M3-T6), in the Sessions engine ──

// Opens ecc83 for one test and closes it at the end.
class Ecc83Session
{
public:
    explicit Ecc83Session(pb::EngineService::Stub& stub) : m_stub(&stub)
    {
        EXPECT_EQ(Open(stub, OpenRequest(Ecc83()), &m_id).code, grpc::StatusCode::OK);
    }
    ~Ecc83Session() { static_cast<void>(Close(*m_stub, m_id)); }
    Ecc83Session(const Ecc83Session&) = delete;
    Ecc83Session& operator=(const Ecc83Session&) = delete;
    Ecc83Session(Ecc83Session&&) = delete;
    Ecc83Session& operator=(Ecc83Session&&) = delete;

    // A transaction on this session (its ops added by the caller).
    [[nodiscard]] pb::Transaction Transaction() const
    {
        pb::Transaction transaction;
        transaction.mutable_branch()->set_session_id(m_id);
        return transaction;
    }

    pb::ApplyResult Apply(const pb::Transaction& transaction, CallResult* call = nullptr)
    {
        pb::ApplyRequest request;
        *request.mutable_transaction() = transaction;
        pb::ApplyResponse response;
        const CallResult result =
            Call([&](grpc::ClientContext& context) { return m_stub->Apply(&context, request, &response); });
        if (call != nullptr) {
            *call = result;
        } else {
            EXPECT_EQ(result.code, grpc::StatusCode::OK) << result.errorCode;
        }
        return response.apply_result();
    }

    pb::ApplyResult Undo(std::uint64_t toRevision)
    {
        pb::UndoRequest request;
        request.mutable_branch()->set_session_id(m_id);
        request.set_to_revision(toRevision);
        request.set_intent("test undo");
        pb::UndoResponse response;
        EXPECT_EQ(Call([&](grpc::ClientContext& context) {
                      return m_stub->Undo(&context, request, &response);
                  }).code,
                  grpc::StatusCode::OK);
        return response.apply_result();
    }

    pb::SessionInfo Info()
    {
        pb::GetSessionInfoRequest request;
        request.mutable_session_ref()->set_session_id(m_id);
        pb::GetSessionInfoResponse response;
        EXPECT_EQ(Call([&](grpc::ClientContext& context) {
                      return m_stub->GetSessionInfo(&context, request, &response);
                  }).code,
                  grpc::StatusCode::OK);
        return response.session_info();
    }

    [[nodiscard]] const std::string& GetIdConst() const noexcept { return m_id; }

private:
    pb::EngineService::Stub* m_stub;
    std::string m_id;
};

// Adds a flip of `refdes`; its op ID is "flip-<refdes>".
void AddFlip(pb::Transaction& transaction, const std::string& refdes)
{
    pb::Op* op = transaction.add_ops();
    op->set_op_id("flip-" + refdes);
    op->mutable_flip()->mutable_item()->set_refdes(refdes);
}

// M5-T15 (B254, the harness's item 27): GetMetrics and SessionInfo give the pours, the filled pours and the
// parts with copper beyond their pads; an edit's ApplyResult leaves them unset. ecc83 has one pour, filled;
// microwave's copper is in its 4 footprints.
TEST_F(SessionsTest, MetricsCountPoursAndPartsWithCopperButAnEditLeavesThemUnset)
{
    const auto metricsOf = [](const std::string& sessionId) {
        pb::GetMetricsRequest request;
        request.mutable_branch_ref()->set_session_id(sessionId);
        pb::GetMetricsResponse response;
        EXPECT_EQ(Call([&](grpc::ClientContext& context) {
                      return Stub().GetMetrics(&context, request, &response);
                  }).code,
                  grpc::StatusCode::OK);
        return response.design_metrics();
    };
    {
        Ecc83Session session(Stub());
        const pb::DesignMetrics metrics = metricsOf(session.GetIdConst());
        EXPECT_TRUE(metrics.has_zone_count());
        EXPECT_EQ(metrics.zone_count(), 1);
        EXPECT_EQ(metrics.filled_zone_count(), 1);
        EXPECT_EQ(metrics.parts_with_copper(), 0);
        EXPECT_EQ(session.Info().metrics().zone_count(), 1);
        pb::Transaction flip = session.Transaction();
        AddFlip(flip, "R1");
        const pb::ApplyResult applied = session.Apply(flip);
        EXPECT_TRUE(applied.committed());
        EXPECT_FALSE(applied.metrics().has_zone_count()); // not counted after each edit
        EXPECT_FALSE(applied.metrics().has_parts_with_copper());
    }
    std::string microwave;
    ASSERT_EQ(Open(Stub(), OpenRequest(DemosRoot() / "microwave/microwave.kicad_pcb"), &microwave).code,
              grpc::StatusCode::OK);
    const pb::DesignMetrics metrics = metricsOf(microwave);
    EXPECT_EQ(metrics.zone_count(), 0);
    EXPECT_EQ(metrics.parts_with_copper(), 4);
    EXPECT_EQ(metrics.routed_length_nm(), 0); // the harness's guard today sees nothing here
    EXPECT_EQ(Close(Stub(), microwave).code, grpc::StatusCode::OK);
}

TEST_F(SessionsTest, AStaleExpectRevisionIsARefusalWithStatusOkAndChangesNothing)
{
    Ecc83Session session(Stub());
    pb::Transaction stale = session.Transaction();
    stale.set_expect_revision(5);
    AddFlip(stale, "C1");
    const pb::ApplyResult result = session.Apply(stale); // status OK is checked inside
    EXPECT_FALSE(result.committed());
    EXPECT_EQ(result.transaction_error().code(), "STALE_REVISION");
    EXPECT_EQ(session.Info().revision(), 0U);
    EXPECT_EQ(session.Info().journal_entries(), 0U);
}

TEST_F(SessionsTest, AnUnsetAllowPartialMeansAllOrNothing)
{
    Ecc83Session session(Stub());
    pb::Transaction transaction = session.Transaction();
    AddFlip(transaction, "C1");
    AddFlip(transaction, "NO_SUCH_PART");
    const pb::ApplyResult atomic = session.Apply(transaction);
    EXPECT_FALSE(atomic.committed());
    ASSERT_EQ(atomic.results_size(), 2);
    EXPECT_EQ(atomic.results(0).status(), pb::OpResult::STATUS_SKIPPED);
    EXPECT_EQ(atomic.results(1).status(), pb::OpResult::STATUS_REJECTED);
    EXPECT_EQ(atomic.results(1).error().code(), "UNKNOWN_REF");
    EXPECT_EQ(session.Info().revision(), 0U);

    transaction.set_allow_partial(true);
    const pb::ApplyResult partial = session.Apply(transaction);
    EXPECT_TRUE(partial.committed());
    EXPECT_EQ(partial.new_revision(), 1U);
    EXPECT_EQ(partial.results(0).status(), pb::OpResult::STATUS_OK);
}

TEST_F(SessionsTest, AnUnsetExpectRevisionIsNotCheckedButZeroIs)
{
    Ecc83Session session(Stub());
    pb::Transaction unchecked = session.Transaction();
    AddFlip(unchecked, "C1");
    EXPECT_TRUE(session.Apply(unchecked).committed()); // revision 0 → 1
    EXPECT_TRUE(session.Apply(unchecked).committed()); // 1 → 2: still not checked
    pb::Transaction atZero = unchecked;
    atZero.set_expect_revision(0); // 0 is "revision 0", not "unset"
    const pb::ApplyResult stale = session.Apply(atZero);
    EXPECT_FALSE(stale.committed());
    EXPECT_EQ(stale.transaction_error().code(), "STALE_REVISION");
}

TEST_F(SessionsTest, UndoAndTheJournalWorkOverGrpc)
{
    Ecc83Session session(Stub());
    pb::Transaction flip = session.Transaction();
    AddFlip(flip, "C1");
    ASSERT_TRUE(session.Apply(flip).committed());
    const pb::ApplyResult undone = session.Undo(0);
    EXPECT_TRUE(undone.committed());
    EXPECT_EQ(undone.new_revision(), 2U); // undo is a new revision (M2-Q2)
    EXPECT_EQ(undone.results_size(), 0);
    EXPECT_EQ(session.Undo(2).transaction_error().code(), "NOTHING_TO_UNDO"); // already at revision 2

    pb::GetJournalRequest request;
    request.mutable_session_ref()->set_session_id(session.GetIdConst());
    pb::GetJournalResponse journal;
    ASSERT_EQ(Call([&](grpc::ClientContext& context) {
                  return Stub().GetJournal(&context, request, &journal);
              }).code,
              grpc::StatusCode::OK);
    EXPECT_TRUE(journal.journal_blob().journal_json().starts_with(R"({"journal":)"));
    EXPECT_EQ(session.Info().journal_entries(), 2U);
    EXPECT_GT(session.Info().journal_bytes(), 1'000U); // an estimate: about 1.3–1.6 KB per entry on ecc83
}

// A wrong branch: Apply leaves it to the planner (a refused transaction, status OK), Undo checks it as a
// call-level problem (NOT_FOUND), as M2's command line does for each. An undo past the head is refused too.
TEST_F(SessionsTest, AWrongBranchAndAnUnknownRevisionAreRefused)
{
    Ecc83Session session(Stub());
    pb::Transaction onBranch = session.Transaction();
    onBranch.mutable_branch()->set_branch_id("x");
    AddFlip(onBranch, "C1");
    const pb::ApplyResult apply = session.Apply(onBranch); // status OK is checked inside
    EXPECT_FALSE(apply.committed());
    EXPECT_EQ(apply.transaction_error().code(), "UNKNOWN_BRANCH");

    pb::UndoRequest undo;
    undo.mutable_branch()->set_session_id(session.GetIdConst());
    undo.mutable_branch()->set_branch_id("x");
    pb::UndoResponse response;
    const CallResult branch =
        Call([&](grpc::ClientContext& context) { return Stub().Undo(&context, undo, &response); });
    EXPECT_EQ(branch.code, grpc::StatusCode::NOT_FOUND);
    EXPECT_EQ(branch.errorCode, code::k_unknownBranch);

    EXPECT_EQ(session.Undo(99).transaction_error().code(), "UNKNOWN_REVISION");
    EXPECT_EQ(session.Info().revision(), 0U);
}

TEST_F(SessionsTest, AMalformedTransactionIsInvalidArgumentWithAnErrorInfo)
{
    Ecc83Session session(Stub());
    pb::Transaction transaction = session.Transaction();
    pb::Op* op = transaction.add_ops();
    op->set_op_id("a");
    op->mutable_place_at()->mutable_item()->set_refdes("C1");
    op->mutable_place_at()->set_side(static_cast<pb::Side>(9));
    CallResult call;
    static_cast<void>(session.Apply(transaction, &call));
    EXPECT_EQ(call.code, grpc::StatusCode::INVALID_ARGUMENT);
    EXPECT_EQ(call.errorCode, perfboard::api::error_code::k_badEnum);

    pb::Transaction wrongSession = session.Transaction();
    wrongSession.mutable_branch()->set_session_id("not-this-session");
    AddFlip(wrongSession, "C1");
    static_cast<void>(session.Apply(wrongSession, &call));
    EXPECT_EQ(call.code, grpc::StatusCode::NOT_FOUND);
    EXPECT_EQ(call.errorCode, code::k_unknownSession);
    EXPECT_EQ(session.Info().revision(), 0U);
}

// ── DRC (M3-T7): its own engine (a full DRC on cm5 takes seconds) ──

// The output of `perfboard-engine <args>` (stdout only).
std::string EngineOutput(const std::string& args)
{
    const std::string command = EngineBinary().string() + " " + args + " 2>/dev/null";
    // NOLINTNEXTLINE(cert-env33-c): runs our own engine binary on our own paths (no outside input)
    const std::unique_ptr<FILE, int (*)(FILE*)> pipe(popen(command.c_str(), "r"), pclose);
    std::string output;
    std::array<char, 4096> buffer{};
    while (pipe && fgets(buffer.data(), static_cast<int>(buffer.size()), pipe.get()) != nullptr) {
        output += buffer.data();
    }
    return output;
}

// `perfboard-engine hello`'s DRC counts by type and its DRC time. Since M5-T6 both count the library checks
// the same way: parts not checked are in neither.
struct HelloDrc
{
    std::map<std::string, std::int64_t> countByType;
    double durationMs = 0;
};

HelloDrc HelloDrcOf(const std::filesystem::path& board)
{
    const nlohmann::json hello =
        nlohmann::json::parse(EngineOutput("hello '" + board.string() + "'"), nullptr, false);
    HelloDrc result;
    if (!hello.is_object() || !hello.contains("drc")) {
        ADD_FAILURE() << "hello gave no DRC for " << board;
        return result;
    }
    for (const auto& [type, count] : hello["drc"]["by_type"].items()) {
        result.countByType[type] = count.get<std::int64_t>();
    }
    result.durationMs = hello["timing_ms"]["drc_full"].get<double>();
    return result;
}

CallResult Drc(pb::EngineService::Stub& stub, const pb::RunDrcRequest& request, pb::CheckReport* report)
{
    pb::RunDrcResponse response;
    const CallResult result =
        Call([&](grpc::ClientContext& context) { return stub.RunDrc(&context, request, &response); });
    if (report != nullptr) {
        *report = response.check_report();
    }
    return result;
}

pb::RunDrcRequest DrcRequest(const std::string& sessionId)
{
    pb::RunDrcRequest request;
    request.mutable_branch()->set_session_id(sessionId);
    request.set_full(true);
    return request;
}

// Every finding, as bytes.
std::string FindingBytes(const pb::CheckReport& report)
{
    std::string bytes;
    for (const pb::Finding& finding : report.findings()) {
        bytes += finding.type() + "|" + finding.SerializeAsString() + "\n";
    }
    return bytes;
}

class DrcTest : public ::testing::Test
{
protected:
    static void SetUpTestSuite() { s_engine = std::make_unique<EngineProcess>(DemosRoot()); }
    static void TearDownTestSuite() { s_engine.reset(); }
    static pb::EngineService::Stub& Stub() { return s_engine->Stub(); }

    static std::unique_ptr<EngineProcess> s_engine;
};

std::unique_ptr<EngineProcess> DrcTest::s_engine;

// B3, B40, exit check 8: no cut-off, and a report can stay small. One-Air-Max has more `drill_out_of_range`
// than KiCad's limit lets through.
TEST_F(DrcTest, AShortReportHasExactCountsAndAtMostThatManyOfEachType)
{
    const std::filesystem::path board = DemosRoot() / "openair-max/One-Air-Max.kicad_pcb";
    std::string sessionId;
    ASSERT_EQ(Open(Stub(), OpenRequest(board), &sessionId).code, grpc::StatusCode::OK);
    pb::CheckReport whole;
    ASSERT_EQ(Drc(Stub(), DrcRequest(sessionId), &whole).code, grpc::StatusCode::OK);

    constexpr std::int32_t k_perType = 5;
    pb::RunDrcRequest request = DrcRequest(sessionId);
    request.set_max_findings_per_type(k_perType);
    pb::CheckReport brief;
    ASSERT_EQ(Drc(Stub(), request, &brief).code, grpc::StatusCode::OK);

    EXPECT_EQ(whole.capped_types_size(), 0);
    std::map<std::string, std::int32_t> wholeCounts;
    for (const pb::Finding& finding : whole.findings()) {
        ++wholeCounts[finding.type()];
    }
    EXPECT_GT(wholeCounts["drill_out_of_range"], 199);
    std::map<std::string, std::int32_t> briefCounts;
    for (const pb::Finding& finding : brief.findings()) {
        ++briefCounts[finding.type()];
    }
    for (const auto& [type, count] : briefCounts) {
        EXPECT_LE(count, k_perType) << type;
    }
    EXPECT_LT(brief.findings_size(), whole.findings_size());
    EXPECT_EQ(brief.errors(), whole.errors());
    EXPECT_EQ(brief.warnings(), whole.warnings());
    ASSERT_EQ(brief.counts_size(), whole.counts_size());
    ASSERT_EQ(brief.counts_size(), static_cast<int>(wholeCounts.size()));
    for (int i = 0; i < brief.counts_size(); ++i) {
        EXPECT_EQ(brief.counts(i).type(), whole.counts(i).type());
        EXPECT_EQ(brief.counts(i).errors() + brief.counts(i).warnings(), wholeCounts[whole.counts(i).type()]);
    }
    EXPECT_EQ(Close(Stub(), sessionId).code, grpc::StatusCode::OK);
}

TEST_F(DrcTest, ANegativeMaximumIsRefused)
{
    const Ecc83Session session(Stub());
    pb::RunDrcRequest request = DrcRequest(session.GetIdConst());
    request.set_max_findings_per_type(-1);
    pb::CheckReport report;
    const CallResult call = Drc(Stub(), request, &report);
    EXPECT_EQ(call.code, grpc::StatusCode::INVALID_ARGUMENT);
    EXPECT_EQ(call.errorCode, "BAD_MAX_ITEMS");
}

// The counts by type equal hello's; two runs give the same findings; the board, revision and journal are
// untouched; the metrics carry the counts at the revision checked.
TEST_F(DrcTest, EachCoreBoardMatchesHelloAndRunsTwiceTheSame)
{
    for (const std::filesystem::path& board : CorpusBoards("core")) {
        SCOPED_TRACE(board.filename().string());
        std::string sessionId;
        ASSERT_EQ(Open(Stub(), OpenRequest(board), &sessionId).code, grpc::StatusCode::OK);
        pb::CheckReport first;
        const CallResult call = Drc(Stub(), DrcRequest(sessionId), &first);
        ASSERT_EQ(call.code, grpc::StatusCode::OK) << call.errorCode;

        std::map<std::string, std::int64_t> countByType;
        for (int i = 0; i < first.findings_size(); ++i) {
            const pb::Finding& finding = first.findings(i);
            ++countByType[finding.type()];
            EXPECT_EQ(finding.id(), "drc-" + std::to_string(i + 1));
            EXPECT_EQ(finding.checker(), "drc");
        }
        const HelloDrc hello = HelloDrcOf(board);
        EXPECT_EQ(countByType, hello.countByType);
        EXPECT_EQ(first.errors() + first.warnings(), first.findings_size());
        // M5-T6: the library checks are listed as skipped exactly when some part wasn't checked.
        for (const std::string_view type : perfboard::api::k_libraryDrcTypes) {
            EXPECT_EQ(std::ranges::find(first.disabled_rules(), type) != first.disabled_rules().end(),
                      first.libraries_not_checked_size() > 0)
                << type;
        }

        pb::GetMetricsRequest metricsRequest;
        metricsRequest.mutable_branch_ref()->set_session_id(sessionId);
        pb::GetMetricsResponse metrics;
        ASSERT_EQ(Call([&](grpc::ClientContext& context) {
                      return Stub().GetMetrics(&context, metricsRequest, &metrics);
                  }).code,
                  grpc::StatusCode::OK);
        EXPECT_EQ(metrics.design_metrics().drc_errors(), first.errors());
        EXPECT_EQ(metrics.design_metrics().drc_warnings(), first.warnings());

        pb::CheckReport second;
        ASSERT_EQ(Drc(Stub(), DrcRequest(sessionId), &second).code, grpc::StatusCode::OK);
        EXPECT_EQ(FindingBytes(first), FindingBytes(second)); // B6: with no cut-off, every type repeats
        EXPECT_EQ(first.capped_types_size(), 0);
        EXPECT_EQ(first.disabled_rules_size(), second.disabled_rules_size());

        pb::GetSessionInfoRequest infoRequest;
        infoRequest.mutable_session_ref()->set_session_id(sessionId);
        pb::GetSessionInfoResponse info;
        ASSERT_EQ(Call([&](grpc::ClientContext& context) {
                      return Stub().GetSessionInfo(&context, infoRequest, &info);
                  }).code,
                  grpc::StatusCode::OK);
        EXPECT_EQ(info.session_info().revision(), 0U);
        EXPECT_EQ(info.session_info().journal_entries(), 0U);
        // For the record (the timing check is a manual run, docs/plan/milestones/M3-engine-api.md).
        std::cout << std::format("[ drc ] {}: {} findings, {:.1f} ms over gRPC, {:.1f} ms in hello\n",
                                 board.filename().string(), first.findings_size(),
                                 static_cast<double>(first.duration_us()) / 1000.0, hello.durationMs);
        EXPECT_EQ(Close(Stub(), sessionId).code, grpc::StatusCode::OK);
    }
}

// "apply, RunDrc, apply" leaves the same journal (and fingerprint, which the journal carries) as
// "apply, apply"; after the second apply the metrics no longer claim the old DRC counts.
TEST_F(DrcTest, ADrcBetweenEditsLeavesTheSameJournal)
{
    const auto journalOf = [](const bool withDrc) {
        Ecc83Session session(Stub());
        pb::Transaction first = session.Transaction();
        AddFlip(first, "C1");
        EXPECT_TRUE(session.Apply(first).committed());
        if (withDrc) {
            EXPECT_EQ(Drc(Stub(), DrcRequest(session.GetIdConst()), nullptr).code, grpc::StatusCode::OK);
            EXPECT_TRUE(session.Info().metrics().has_drc_errors()); // checked at revision 1
            EXPECT_EQ(session.Info().revision(), 1U);
        }
        pb::Transaction second = session.Transaction();
        AddFlip(second, "C2");
        EXPECT_TRUE(session.Apply(second).committed());
        EXPECT_FALSE(session.Info().metrics().has_drc_errors()); // revision 2 was never checked
        pb::GetJournalRequest request;
        request.mutable_session_ref()->set_session_id(session.GetIdConst());
        pb::GetJournalResponse journal;
        EXPECT_EQ(Call([&](grpc::ClientContext& context) {
                      return Stub().GetJournal(&context, request, &journal);
                  }).code,
                  grpc::StatusCode::OK);
        return journal.journal_blob().journal_json();
    };
    const std::string withDrc = journalOf(true);
    EXPECT_FALSE(withDrc.empty());
    EXPECT_EQ(withDrc, journalOf(false));
}

// M5-T8b: the scoped DRC is built (ScopedDrcApiTest.cpp); the rest of what RunDrc can't do is refused.
TEST_F(DrcTest, UnsupportedRequestsAreRefused)
{
    const Ecc83Session session(Stub());
    pb::RunDrcRequest items = DrcRequest(session.GetIdConst());
    items.mutable_items()->add_items()->set_refdes("C1");
    pb::CheckReport scoped;
    CallResult call = Drc(Stub(), items, &scoped);
    EXPECT_EQ(call.code, grpc::StatusCode::OK) << call.errorCode;
    EXPECT_EQ(scoped.scope(), pb::CHECK_SCOPE_ITEMS);

    pb::RunDrcRequest parity = DrcRequest(session.GetIdConst());
    parity.set_include_schematic_parity(true);
    call = Drc(Stub(), parity, nullptr);
    EXPECT_EQ(call.code, grpc::StatusCode::INVALID_ARGUMENT);
    EXPECT_EQ(call.errorCode, code::k_unsupportedField);

    // "No rule disabled" (M5-T6): the check runs, then the call is refused when a rule wasn't checked.
    // ecc83's parts all sit in its project's library, so the library checks ran; but its project turns
    // footprint_filters_mismatch off itself, so the request is still refused, naming that rule.
    pb::CheckReport plain;
    ASSERT_EQ(Drc(Stub(), DrcRequest(session.GetIdConst()), &plain).code, grpc::StatusCode::OK);
    EXPECT_EQ(plain.scope(), pb::CHECK_SCOPE_FULL);
    for (const pb::TypeNotChecked& type : plain.types_not_checked()) { // only the schematic parity types
        EXPECT_EQ(type.reason(), pb::NOT_CHECKED_REASON_NEEDS_SCHEMATIC) << type.type();
    }
    EXPECT_GT(plain.checked_types_size(), 0);
    EXPECT_EQ(plain.libraries_not_checked_size(), 0);
    EXPECT_EQ(plain.engine_skipped_rules_size(), 0);
    pb::RunDrcRequest strict = DrcRequest(session.GetIdConst());
    strict.set_fail_on_disabled_rules(true);
    call = Drc(Stub(), strict, nullptr);
    EXPECT_EQ(call.code, grpc::StatusCode::FAILED_PRECONDITION);
    EXPECT_EQ(call.errorCode, code::k_rulesDisabled);
    EXPECT_NE(call.message.find("footprint_filters_mismatch"), std::string::npos) << call.message;
    EXPECT_EQ(call.message.find("lib_footprint_"), std::string::npos) << call.message;

    pb::RunDrcRequest unset = DrcRequest(session.GetIdConst());
    unset.clear_full(); // no scope means full
    EXPECT_EQ(Drc(Stub(), unset, nullptr).code, grpc::StatusCode::OK);

    pb::RunDrcRequest branch = DrcRequest(session.GetIdConst());
    branch.mutable_branch()->set_branch_id("x");
    EXPECT_EQ(Drc(Stub(), branch, nullptr).errorCode, code::k_unknownBranch);
    EXPECT_EQ(Drc(Stub(), DrcRequest("not-this-session"), nullptr).errorCode, code::k_unknownSession);
}

// M5-T6: on One-Air-Max no footprint library is in a table, so the library checks are skipped, and a request
// for "no rule disabled" is refused naming them and the libraries not checked (the board's own ignored rules
// too).
TEST_F(DrcTest, AStrictRequestNamesTheLibrariesNotChecked)
{
    std::string sessionId;
    ASSERT_EQ(Open(Stub(), OpenRequest(DemosRoot() / "openair-max/One-Air-Max.kicad_pcb"), &sessionId).code,
              grpc::StatusCode::OK);
    pb::RunDrcRequest strict = DrcRequest(sessionId);
    strict.set_fail_on_disabled_rules(true);
    const CallResult call = Drc(Stub(), strict, nullptr);
    EXPECT_EQ(call.code, grpc::StatusCode::FAILED_PRECONDITION);
    EXPECT_EQ(call.errorCode, code::k_rulesDisabled);
    for (const std::string_view named :
         {"lib_footprint_issues", "lib_footprint_mismatch", "easyeda2kicad (196 parts"}) {
        EXPECT_NE(call.message.find(named), std::string::npos) << named << " in: " << call.message;
    }
    EXPECT_EQ(Close(Stub(), sessionId).code, grpc::StatusCode::OK);
}

// ── AI views (M3-T8): two engines, to check that two processes give the same bytes ──

CallResult Query(pb::EngineService::Stub& stub, const pb::QueryRequest& request, pb::QueryResponse* response)
{
    return Call([&](grpc::ClientContext& context) { return stub.Query(&context, request, response); });
}

// Every footprint: a region far bigger than any board (KiCad's coordinates are 32-bit nanometres).
pb::QueryRequest AllFootprints(const std::string& sessionId)
{
    pb::QueryRequest request;
    request.mutable_branch()->set_session_id(sessionId);
    request.mutable_region()->mutable_min()->set_x_nm(-3'000'000'000);
    request.mutable_region()->mutable_min()->set_y_nm(-3'000'000'000);
    request.mutable_region()->mutable_max()->set_x_nm(3'000'000'000);
    request.mutable_region()->mutable_max()->set_y_nm(3'000'000'000);
    request.set_max_items(100'000);
    return request;
}

pb::QueryRequest NetQuery(const std::string& sessionId, const std::string_view net)
{
    pb::QueryRequest request;
    request.mutable_branch()->set_session_id(sessionId);
    request.set_net(std::string(net));
    return request;
}

pb::QueryRequest UnroutedQuery(const std::string& sessionId)
{
    pb::QueryRequest request;
    request.mutable_branch()->set_session_id(sessionId);
    request.set_unrouted(true);
    request.set_max_items(100'000);
    return request;
}

std::filesystem::path Multichannel()
{
    return DemosRoot() / "multichannel/multichannel_mixer-unrouted.kicad_pcb";
}

std::string ReadFile(const std::filesystem::path& path)
{
    const std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// p50 and p99 (nearest rank) of `runs` calls, in ms.
template <typename TCall> std::pair<double, double> Percentiles(const int runs, const TCall& call)
{
    std::vector<double> ms;
    for (int i = 0; i < runs; ++i) {
        const auto start = std::chrono::steady_clock::now();
        call();
        ms.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    std::ranges::sort(ms);
    const auto rank = [&](const double p) {
        return ms.at(static_cast<std::size_t>(std::ceil(p * static_cast<double>(ms.size()))) - 1);
    };
    return {rank(0.50), rank(0.99)};
}

class ViewsTest : public ::testing::Test
{
protected:
    static void SetUpTestSuite()
    {
        s_engine = std::make_unique<EngineProcess>(DemosRoot());
        s_other = std::make_unique<EngineProcess>(DemosRoot());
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

std::unique_ptr<EngineProcess> ViewsTest::s_engine;
std::unique_ptr<EngineProcess> ViewsTest::s_other;

// The exact bytes on ecc83. If the format changes on purpose, update docs/design/ai-views.md and the file
// (perfboard-client run ... with {"query": ...}; the "items" part of its line).
TEST_F(ViewsTest, Ecc83MatchesTheGoldenFile)
{
    const Ecc83Session session(Stub());
    pb::QueryResponse response;
    ASSERT_EQ(Query(Stub(), AllFootprints(session.GetIdConst()), &response).code, grpc::StatusCode::OK);
    const std::string golden = ReadFile(RepoRoot() / "tests/integration/api/golden/ecc83-footprints.json");
    ASSERT_FALSE(golden.empty());
    EXPECT_EQ(response.items_json() + "\n", golden);
    EXPECT_EQ(response.summary(), "15 footprints in the region");
}

// Two processes, the same bytes; the size and speed for the record (targets in the M3 plan, T8).
TEST_F(ViewsTest, TwoProcessesGiveTheSameBytesOnEachCoreBoard)
{
    for (const std::filesystem::path& board : CorpusBoards("core")) {
        SCOPED_TRACE(board.filename().string());
        std::string first;
        std::string second;
        ASSERT_EQ(Open(Stub(), OpenRequest(board), &first).code, grpc::StatusCode::OK);
        ASSERT_EQ(Open(s_other->Stub(), OpenRequest(board), &second).code, grpc::StatusCode::OK);
        pb::QueryResponse one;
        pb::QueryResponse two;
        ASSERT_EQ(Query(Stub(), AllFootprints(first), &one).code, grpc::StatusCode::OK);
        ASSERT_EQ(Query(s_other->Stub(), AllFootprints(second), &two).code, grpc::StatusCode::OK);
        EXPECT_EQ(one.items_json(), two.items_json());
        EXPECT_EQ(one.summary(), two.summary());
        for (const auto& [request, other] : {std::pair{UnroutedQuery(first), UnroutedQuery(second)},
                                             std::pair{NetQuery(first, "GND"), NetQuery(second, "GND")}}) {
            pb::QueryResponse a;
            pb::QueryResponse b;
            const CallResult callA = Query(Stub(), request, &a);
            EXPECT_EQ(callA.code,
                      Query(s_other->Stub(), other, &b).code); // a board without GND: both NOT_FOUND
            EXPECT_EQ(a.items_json(), b.items_json());
            std::cout << std::format("[ view ] {}: {} → {} bytes, {}\n", board.filename().string(),
                                     request.has_net() ? "net GND" : "unrouted", a.items_json().size(),
                                     callA.code == grpc::StatusCode::OK ? a.summary() : callA.errorCode);
        }
        pb::QueryRequest unroutedCapped = UnroutedQuery(first);
        unroutedCapped.set_max_items(0); // the default cap
        const auto [unroutedP50, unroutedP99] =
            Percentiles(50, [&] { static_cast<void>(Query(Stub(), unroutedCapped, &one)); });
        std::cout << std::format("[ view ] {}: unrouted (default cap) p50 {:.2f} ms p99 {:.2f} ms\n",
                                 board.filename().string(), unroutedP50, unroutedP99);
        ASSERT_EQ(Query(Stub(), AllFootprints(first), &one).code,
                  grpc::StatusCode::OK); // `one` again: all footprints

        // 20 footprints by refdes: the first 20 of the board's view.
        pb::QueryRequest twenty;
        twenty.mutable_branch()->set_session_id(first);
        const std::regex refdes(R"re(\{"ref":"([^"]+)")re");
        for (auto match = std::sregex_iterator(one.items_json().begin(), one.items_json().end(), refdes);
             match != std::sregex_iterator() && twenty.items().items_size() < 20; ++match) {
            twenty.mutable_items()->add_items()->set_refdes((*match)[1].str());
        }
        pb::QueryResponse answer;
        const auto [p50, p99] = Percentiles(200, [&] { static_cast<void>(Query(Stub(), twenty, &answer)); });
        const auto [allP50, allP99] =
            Percentiles(50, [&] { static_cast<void>(Query(Stub(), AllFootprints(first), &answer)); });
        const std::size_t count = static_cast<std::size_t>(std::ranges::count(one.items_json(), '{')) - 1;
        std::cout << std::format(
            "[ view ] {}: {} footprints, {:.1f} B each; 20 items p50 {:.2f} ms p99 {:.2f} "
            "ms; all p50 {:.2f} ms p99 {:.2f} ms\n",
            board.filename().string(), count,
            static_cast<double>(one.items_json().size()) / static_cast<double>(count), p50, p99, allP50,
            allP99);
        EXPECT_EQ(Close(Stub(), first).code, grpc::StatusCode::OK);
        EXPECT_EQ(Close(s_other->Stub(), second).code, grpc::StatusCode::OK);
    }
}

// The net and unrouted views' exact bytes (M3-T9): ecc83's GND net, every unrouted connection on
// multichannel.
TEST_F(ViewsTest, TheNetAndUnroutedViewsMatchTheGoldenFiles)
{
    { // one session at a time: ecc83 closes at the end of this block
        const Ecc83Session ecc83(Stub());
        pb::QueryResponse net;
        ASSERT_EQ(Query(Stub(), NetQuery(ecc83.GetIdConst(), "GND"), &net).code, grpc::StatusCode::OK);
        EXPECT_EQ(net.items_json() + "\n",
                  ReadFile(RepoRoot() / "tests/integration/api/golden/ecc83-net-gnd.json"));
        EXPECT_EQ(net.summary(), "net GND: 7 pads, all routed");
    }
    std::string sessionId;
    ASSERT_EQ(Open(Stub(), OpenRequest(Multichannel()), &sessionId).code, grpc::StatusCode::OK);
    pb::QueryResponse unrouted;
    ASSERT_EQ(Query(Stub(), UnroutedQuery(sessionId), &unrouted).code, grpc::StatusCode::OK);
    EXPECT_EQ(unrouted.items_json() + "\n",
              ReadFile(RepoRoot() / "tests/integration/api/golden/multichannel-unrouted.json"));
    EXPECT_EQ(unrouted.summary(), "148 unrouted connections, 2656.238 mm in all");
    pb::QueryResponse gnd; // a net with unrouted lines, one of them to a zone
    ASSERT_EQ(Query(Stub(), NetQuery(sessionId, "GND"), &gnd).code, grpc::StatusCode::OK);
    EXPECT_EQ(gnd.items_json() + "\n",
              ReadFile(RepoRoot() / "tests/integration/api/golden/multichannel-net-gnd.json"));
    EXPECT_EQ(gnd.summary(), "net GND: 28 pads, 4 unrouted connections (98.422 mm)");
    EXPECT_EQ(Close(Stub(), sessionId).code, grpc::StatusCode::OK);
}

// The unrouted view agrees with the metrics, before and after a move: the count, and the total to 1 µm.
TEST_F(ViewsTest, AfterAMoveTheUnroutedViewChangesAsTheMetricsSay)
{
    std::string sessionId;
    ASSERT_EQ(Open(Stub(), OpenRequest(Multichannel()), &sessionId).code, grpc::StatusCode::OK);
    const auto check = [&](const pb::DesignMetrics& metrics) {
        pb::QueryResponse response;
        EXPECT_EQ(Query(Stub(), UnroutedQuery(sessionId), &response).code, grpc::StatusCode::OK);
        const nlohmann::json view = nlohmann::json::parse(response.items_json());
        EXPECT_EQ(view["count"].get<std::int64_t>(), metrics.unrouted_connections());
        EXPECT_EQ(view["unrouted"].size(), static_cast<std::size_t>(metrics.unrouted_connections()));
        const std::int64_t um = (metrics.ratsnest_length_nm() + 500) / 1000; // whole µm, on purpose
        EXPECT_DOUBLE_EQ(view["total_mm"].get<double>(), static_cast<double>(um) / 1000.0);
        return view["count"].get<std::int64_t>();
    };
    pb::GetMetricsRequest metricsRequest;
    metricsRequest.mutable_branch_ref()->set_session_id(sessionId);
    pb::GetMetricsResponse before;
    ASSERT_EQ(Call([&](grpc::ClientContext& context) {
                  return Stub().GetMetrics(&context, metricsRequest, &before);
              }).code,
              grpc::StatusCode::OK);
    const std::int64_t countBefore = check(before.design_metrics());

    pb::ApplyRequest move;
    move.mutable_transaction()->mutable_branch()->set_session_id(sessionId);
    pb::Op* op = move.mutable_transaction()->add_ops();
    op->set_op_id("move-J5");
    op->mutable_place_at()->mutable_item()->set_refdes("J5");
    op->mutable_place_at()->mutable_position()->set_x_nm(192'285'000);
    op->mutable_place_at()->mutable_position()->set_y_nm(87'885'000);
    pb::ApplyResponse applied;
    ASSERT_EQ(Call([&](grpc::ClientContext& context) { return Stub().Apply(&context, move, &applied); }).code,
              grpc::StatusCode::OK);
    ASSERT_TRUE(applied.apply_result().committed());
    const std::int64_t countAfter = check(applied.apply_result().metrics());
    EXPECT_EQ(static_cast<double>(countAfter - countBefore),
              applied.apply_result().metrics_delta().at("unrouted_connections"));
    EXPECT_NE(applied.apply_result().metrics_delta().at("ratsnest_length_nm"), 0.0); // the move changed it
    EXPECT_EQ(Close(Stub(), sessionId).code, grpc::StatusCode::OK);
}

TEST_F(ViewsTest, TheViewShowsTheHeadAfterAnEdit)
{
    Ecc83Session session(Stub());
    pb::QueryRequest request;
    request.mutable_branch()->set_session_id(session.GetIdConst());
    request.mutable_items()->add_items()->set_refdes("C1");
    request.mutable_items()->add_items()->set_refdes("NOPE");
    pb::QueryResponse before;
    ASSERT_EQ(Query(Stub(), request, &before).code, grpc::StatusCode::OK);
    EXPECT_EQ(before.items_json().find(R"("bot":true)"), std::string::npos);
    EXPECT_TRUE(before.items_json().ends_with(R"(,"unknown":["NOPE"]})")) << before.items_json();
    EXPECT_EQ(before.summary(), "1 footprint; 1 not found");

    pb::Transaction flip = session.Transaction();
    AddFlip(flip, "C1");
    ASSERT_TRUE(session.Apply(flip).committed());
    pb::QueryResponse after;
    ASSERT_EQ(Query(Stub(), request, &after).code, grpc::StatusCode::OK);
    EXPECT_NE(after.items_json().find(R"("bot":true)"), std::string::npos) << after.items_json();
}

// ── Regions and items by group, region or net (M4-T10) ──

pb::QueryRequest RegionsQuery(const std::string& sessionId)
{
    pb::QueryRequest request;
    request.mutable_branch()->set_session_id(sessionId);
    request.set_regions(true);
    return request;
}

pb::QueryRequest ItemsQuery(const std::string& sessionId, const std::function<void(pb::ItemRef&)>& fill)
{
    pb::QueryRequest request;
    request.mutable_branch()->set_session_id(sessionId);
    request.set_max_items(100'000);
    fill(*request.mutable_items()->add_items());
    return request;
}

// How many footprints a footprint view lists.
std::size_t FootprintCount(const std::string& json)
{
    std::size_t count = 0;
    for (std::size_t at = json.find(R"({"ref":)"); at != std::string::npos;
         at = json.find(R"({"ref":)", at + 1)) {
        ++count;
    }
    return count;
}

// The number after `"<key>":` following `from` in `json` (the views write whole numbers there).
std::size_t NumberAfter(const std::string& json, const std::string& from, const std::string& key)
{
    const std::size_t at = json.find(key + "\":", json.find(from));
    return at == std::string::npos ? 0 : std::stoul(json.substr(at + key.size() + 2));
}

// The regions view's exact bytes on multichannel: its 4 placement areas by sheet, 4 unnamed groups, its
// sheets. If the format changes on purpose, update docs/design/ai-views.md and the file.
TEST_F(ViewsTest, TheRegionsViewMatchesTheGoldenFileOnMultichannel)
{
    std::string sessionId;
    ASSERT_EQ(Open(Stub(), OpenRequest(Multichannel()), &sessionId).code, grpc::StatusCode::OK);
    pb::QueryResponse regions;
    ASSERT_EQ(Query(Stub(), RegionsQuery(sessionId), &regions).code, grpc::StatusCode::OK);
    EXPECT_EQ(regions.items_json() + "\n",
              ReadFile(RepoRoot() / "tests/integration/api/golden/multichannel-regions.json"));
    std::cout << "[ view ] multichannel regions: " << regions.summary() << ", " << regions.items_json().size()
              << " bytes\n";
    // Items by region: a placement area's parts, as many as the regions view says it holds.
    const std::string area = "auto-placement-area-/CH1/";
    pb::QueryResponse items;
    ASSERT_EQ(Query(Stub(), ItemsQuery(sessionId, [&](pb::ItemRef& r) { r.set_region(area); }), &items).code,
              grpc::StatusCode::OK);
    EXPECT_GT(FootprintCount(items.items_json()), 0U);
    EXPECT_EQ(FootprintCount(items.items_json()), NumberAfter(regions.items_json(), area, "parts"));
    EXPECT_EQ(Close(Stub(), sessionId).code, grpc::StatusCode::OK);
}

// The decoupling view's exact bytes on One-Air-Max (D1-T9), the same from a second engine process; after a
// capacitor moves, its pair is the same (the pairs follow the board as opened), only its distance changes. If
// the format changes on purpose, update docs/design/ai-views.md and the file.
TEST_F(ViewsTest, TheDecouplingViewMatchesTheGoldenFileOnOneAirMax)
{
    const std::filesystem::path board = DemosRoot() / "openair-max/One-Air-Max.kicad_pcb";
    const auto query = [&board](pb::EngineService::Stub& stub, std::string& sessionId) {
        if (sessionId.empty()) {
            EXPECT_EQ(Open(stub, OpenRequest(board), &sessionId).code, grpc::StatusCode::OK);
        }
        pb::QueryRequest request;
        request.mutable_branch()->set_session_id(sessionId);
        request.set_decoupling(true);
        pb::QueryResponse response;
        EXPECT_EQ(Query(stub, request, &response).code, grpc::StatusCode::OK);
        return response;
    };
    std::string sessionId;
    std::string otherId;
    const pb::QueryResponse view = query(Stub(), sessionId);
    std::cout << "[ view ] One-Air-Max decoupling: " << view.summary() << ", " << view.items_json().size()
              << " bytes\n";
    EXPECT_EQ(view.items_json() + "\n",
              ReadFile(RepoRoot() / "tests/integration/api/golden/one-air-max-decoupling.json"))
        << view.items_json();
    EXPECT_EQ(query(s_other->Stub(), otherId).items_json(), view.items_json());
    pb::ApplyRequest move;
    move.mutable_transaction()->mutable_branch()->set_session_id(sessionId);
    pb::Op* op = move.mutable_transaction()->add_ops();
    op->set_op_id("move-C7");
    op->mutable_place_at()->mutable_item()->set_refdes("C7");
    op->mutable_place_at()->mutable_position()->set_x_nm(150'000'000);
    op->mutable_place_at()->mutable_position()->set_y_nm(80'000'000);
    pb::ApplyResponse applied;
    ASSERT_EQ(Call([&](grpc::ClientContext& context) { return Stub().Apply(&context, move, &applied); }).code,
              grpc::StatusCode::OK);
    ASSERT_TRUE(applied.apply_result().committed());
    const auto pairOf = [](const std::string& json, const std::string& cap) {
        const nlohmann::json parsed = nlohmann::json::parse(json); // kept: the loop reads inside it
        for (const nlohmann::json& pair : parsed["pairs"]) {
            if (pair["cap"] == cap) {
                return pair;
            }
        }
        return nlohmann::json();
    };
    nlohmann::json before = pairOf(view.items_json(), "C7");
    nlohmann::json after = pairOf(query(Stub(), sessionId).items_json(), "C7");
    ASSERT_FALSE(before.is_null());
    EXPECT_NE(before["loop_mm"], after["loop_mm"]); // it moved
    before.erase("loop_mm");
    after.erase("loop_mm");
    EXPECT_EQ(before, after); // the same pair
    EXPECT_EQ(Close(Stub(), sessionId).code, grpc::StatusCode::OK);
    EXPECT_EQ(Close(s_other->Stub(), otherId).code, grpc::StatusCode::OK);
}

// Items by group on cm5: every group with parts lists as many parts as the regions view says; by net, the
// parts with a pad on it. An unknown group, region or net is listed under "unknown", not refused.
TEST_F(ViewsTest, ItemsByGroupAndNetOnCm5)
{
    std::string sessionId;
    ASSERT_EQ(Open(Stub(), OpenRequest(DemosRoot() / "cm5_minima/CM5_MINIMA_3.kicad_pcb"), &sessionId).code,
              grpc::StatusCode::OK);
    pb::QueryResponse regions;
    ASSERT_EQ(Query(Stub(), RegionsQuery(sessionId), &regions).code, grpc::StatusCode::OK);
    const std::regex group(R"re(\{"name":"([^"]+)"(?:,"auto":true)?,"parts":(\d+))re");
    const std::string& json = regions.items_json();
    const std::size_t groupsAt = json.find(R"("groups":)");
    const std::string groups = json.substr(groupsAt, json.find(R"("sheets":)") - groupsAt); // groups only
    int withParts = 0;
    for (auto match = std::sregex_iterator(groups.begin(), groups.end(), group);
         match != std::sregex_iterator(); ++match) {
        const std::string name = (*match)[1].str();
        const std::size_t parts = std::stoul((*match)[2].str());
        pb::QueryResponse items;
        ASSERT_EQ(
            Query(Stub(), ItemsQuery(sessionId, [&](pb::ItemRef& r) { r.set_group(name); }), &items).code,
            grpc::StatusCode::OK);
        EXPECT_EQ(FootprintCount(items.items_json()), parts) << name;
        withParts += parts > 0 ? 1 : 0;
    }
    EXPECT_GT(withParts, 0);
    pb::QueryResponse gnd;
    ASSERT_EQ(Query(Stub(), ItemsQuery(sessionId, [](pb::ItemRef& r) { r.set_net("GND"); }), &gnd).code,
              grpc::StatusCode::OK);
    EXPECT_GT(FootprintCount(gnd.items_json()), 10U);
    pb::QueryResponse none;
    ASSERT_EQ(
        Query(Stub(), ItemsQuery(sessionId, [](pb::ItemRef& r) { r.set_group("no-such-group"); }), &none)
            .code,
        grpc::StatusCode::OK);
    EXPECT_EQ(none.items_json(), R"({"footprints":[],"unknown":["group:no-such-group"]})");
    EXPECT_EQ(Close(Stub(), sessionId).code, grpc::StatusCode::OK);
}

// The regions view gives the same bytes from two processes on every core board; its size for the record.
TEST_F(ViewsTest, TheRegionsViewIsTheSameFromTwoProcesses)
{
    for (const std::filesystem::path& board : CorpusBoards("core")) {
        SCOPED_TRACE(board.filename().string());
        std::string first;
        std::string second;
        ASSERT_EQ(Open(Stub(), OpenRequest(board), &first).code, grpc::StatusCode::OK);
        ASSERT_EQ(Open(s_other->Stub(), OpenRequest(board), &second).code, grpc::StatusCode::OK);
        pb::QueryResponse one;
        pb::QueryResponse two;
        ASSERT_EQ(Query(Stub(), RegionsQuery(first), &one).code, grpc::StatusCode::OK);
        ASSERT_EQ(Query(s_other->Stub(), RegionsQuery(second), &two).code, grpc::StatusCode::OK);
        EXPECT_EQ(one.items_json(), two.items_json());
        const std::size_t regions = [&] {
            const std::string list = one.items_json().substr(0, one.items_json().find(R"("groups":)"));
            std::size_t count = 0;
            for (std::size_t at = list.find(R"({"name":)"); at != std::string::npos;
                 at = list.find(R"({"name":)", at + 1)) {
                ++count;
            }
            return count;
        }();
        const std::size_t regionBytes =
            one.items_json().find(R"("groups":)") - std::string(R"({"regions":)").size();
        std::cout << std::format(
            "[ view ] {}: {}; {} bytes in all, {:.1f} B per rule area\n", board.filename().string(),
            one.summary(), one.items_json().size(),
            regions == 0 ? 0.0 : static_cast<double>(regionBytes) / static_cast<double>(regions));
        EXPECT_EQ(Close(Stub(), first).code, grpc::StatusCode::OK);
        EXPECT_EQ(Close(s_other->Stub(), second).code, grpc::StatusCode::OK);
    }
}

// Unique part names (M4-T11): tinytapeout uses STITCH1 on 130 parts. In the GND net view every pad has its
// own name ("STITCH1@<8 ID digits>.1"), and the footprint view gives each STITCH1 its name next to its ID.
TEST_F(ViewsTest, RepeatedRefdesGetUniqueNamesInEveryView)
{
    std::string sessionId;
    ASSERT_EQ(
        Open(Stub(), OpenRequest(DemosRoot() / "tiny_tapeout/tinytapeout-demo.kicad_pcb"), &sessionId).code,
        grpc::StatusCode::OK);
    pb::QueryRequest gndQuery = NetQuery(sessionId, "GND");
    gndQuery.set_max_items(100'000);
    pb::QueryResponse gnd;
    ASSERT_EQ(Query(Stub(), gndQuery, &gnd).code, grpc::StatusCode::OK);
    const std::string& json = gnd.items_json();
    const std::string padList = json.substr(
        json.find(R"("pads":[)"), json.find(']', json.find(R"("pads":[)")) - json.find(R"("pads":[)"));
    const std::regex quoted(R"re("([^"]+)")re");
    std::vector<std::string> pads;
    for (auto match = std::sregex_iterator(padList.begin(), padList.end(), quoted);
         match != std::sregex_iterator(); ++match) {
        pads.push_back((*match)[1].str());
    }
    pads.erase(pads.begin()); // the key "pads"
    const auto stitches =
        std::ranges::count_if(pads, [](const std::string& p) { return p.starts_with("STITCH1@"); });
    EXPECT_GT(stitches, 100);
    EXPECT_EQ(std::set<std::string>(pads.begin(), pads.end()).size(), pads.size()); // no name twice
    pb::QueryResponse stitch;
    ASSERT_EQ(
        Query(Stub(), ItemsQuery(sessionId, [](pb::ItemRef& r) { r.set_refdes("STITCH1"); }), &stitch).code,
        grpc::StatusCode::OK);
    EXPECT_EQ(static_cast<std::size_t>(std::ranges::count(stitch.items_json(), '{')) - 1, 130U);
    EXPECT_NE(stitch.items_json().find(R"({"ref":"STITCH1","name":"STITCH1@)"), std::string::npos);
    EXPECT_EQ(Close(Stub(), sessionId).code, grpc::StatusCode::OK);
}

TEST_F(ViewsTest, QueriesM3CantAnswerAreRefused)
{
    const Ecc83Session session(Stub());
    const auto refused = [&](const std::function<void(pb::QueryRequest&)>& fill) {
        pb::QueryRequest request;
        request.mutable_branch()->set_session_id(session.GetIdConst());
        fill(request);
        pb::QueryResponse response;
        return Query(Stub(), request, &response);
    };
    const CallResult constraints = refused([](pb::QueryRequest& r) { r.set_constraints(true); });
    EXPECT_EQ(constraints.code, grpc::StatusCode::UNIMPLEMENTED);
    EXPECT_EQ(constraints.errorCode, code::k_unsupportedQuery);
    // M8b-T8: the sheet query is a schematic session's.
    const CallResult sheet = refused([](pb::QueryRequest& r) { r.set_sheet("root"); });
    EXPECT_EQ(sheet.code, grpc::StatusCode::FAILED_PRECONDITION);
    EXPECT_EQ(sheet.errorCode, code::k_wrongSessionKind);
    EXPECT_EQ(refused([](pb::QueryRequest&) {}).errorCode, code::k_emptyQuery);
    EXPECT_EQ(refused([](pb::QueryRequest& r) { r.set_net(""); }).errorCode, code::k_emptyQuery);
    const CallResult noNet = refused([](pb::QueryRequest& r) { r.set_net("NO_SUCH_NET"); });
    EXPECT_EQ(noNet.code, grpc::StatusCode::NOT_FOUND);
    EXPECT_EQ(noNet.errorCode, code::k_unknownNet);
    EXPECT_EQ(refused([](pb::QueryRequest& r) { r.mutable_items(); }).errorCode, code::k_emptyQuery);
    EXPECT_EQ(refused([](pb::QueryRequest& r) { r.mutable_items()->add_items(); }).errorCode,
              code::k_emptyRef);
    EXPECT_EQ(refused([](pb::QueryRequest& r) { r.mutable_region()->mutable_min()->set_x_nm(1); }).errorCode,
              code::k_badRegion);
    EXPECT_EQ(refused([](pb::QueryRequest& r) {
                  r.mutable_items()->add_items()->set_refdes("C1");
                  r.set_max_items(-1);
              }).errorCode,
              code::k_badMaxItems);
    const pb::QueryRequest wrongSession = AllFootprints("not-this-session");
    pb::QueryResponse response;
    EXPECT_EQ(Query(Stub(), wrongSession, &response).errorCode, code::k_unknownSession);
}

// ── Journal limit (M3-T10): its own engine, started with --max-journal-entries 1 ──

TEST(JournalLimitTest, TheEntryAfterTheLimitIsAJournalFullRefusal)
{
    EngineProcess engine(DemosRoot(), {"--max-journal-entries", "1"});
    Ecc83Session session(engine.Stub());
    pb::Transaction flip = session.Transaction();
    AddFlip(flip, "C1");
    EXPECT_TRUE(session.Apply(flip).committed());
    const std::uint64_t bytes = session.Info().journal_bytes();
    const pb::ApplyResult full = session.Apply(flip); // status OK, refused in the result
    EXPECT_FALSE(full.committed());
    EXPECT_EQ(full.transaction_error().code(), "JOURNAL_FULL");
    EXPECT_FALSE(full.transaction_error().hint().empty());
    EXPECT_EQ(full.results(0).status(), pb::OpResult::STATUS_SKIPPED);
    EXPECT_EQ(session.Info().revision(), 1U);
    EXPECT_EQ(session.Info().journal_bytes(), bytes);
}

// ── Undo memory (L1-F2): --max-journal-mb, a bad value refused at start, 1 MB reached, 0 for no limit ──

// The exit code of `perfboard-engine serve` with `option` and `value`, and what it wrote; it must stop at the
// command line, so its socket is never made.
std::pair<int, std::string> ServeWith(const std::string& option, const std::string& value)
{
    const std::string command = EngineBinary().string() + " serve --board-root '" + DemosRoot().string() +
                                "' --listen unix:/nonexistent-folder/engine.sock " + option + " '" + value +
                                "' 2>&1";
    // NOLINTNEXTLINE(cert-env33-c): runs our own engine binary on our own paths (no outside input)
    std::unique_ptr<FILE, int (*)(FILE*)> pipe(popen(command.c_str(), "r"), pclose);
    std::string output;
    std::array<char, 4096> buffer{};
    while (pipe && fgets(buffer.data(), static_cast<int>(buffer.size()), pipe.get()) != nullptr) {
        output += buffer.data();
    }
    const int status = pipe ? pclose(pipe.release()) : -1;
    return {WIFEXITED(status) ? WEXITSTATUS(status) : -1, output};
}

// Refills of ecc83's pour until one is refused (at most `most`): how many were made, and the refusal.
std::pair<int, pb::ErrorInfo> RefillUntilRefused(EngineProcess& engine, const int most)
{
    Ecc83Session session(engine.Stub());
    for (int made = 0; made < most; ++made) {
        pb::Transaction refill = session.Transaction();
        refill.mutable_checks()->set_refill_zones(true);
        const pb::ApplyResult result = session.Apply(refill);
        if (!result.committed()) {
            return {made, result.transaction_error()};
        }
    }
    return {most, {}};
}

TEST(JournalLimitTest, MaxJournalMbRefusesBadValuesAtStartAndZeroIsNoLimit)
{
    for (const char* bad : {"-1", "abc", "1000001", ""}) {
        const auto [code, output] = ServeWith("--max-journal-mb", bad);
        EXPECT_EQ(code, 2) << "'" << bad << "': " << output;
        EXPECT_NE(output.find("--max-journal-mb N"), std::string::npos) << output; // the usage line names it
    }
    int madeAtOneMb = 0;
    {
        EngineProcess engine(DemosRoot(), {"--max-journal-mb", "1"});
        const auto [made, refusal] = RefillUntilRefused(engine, 1'000);
        madeAtOneMb = made;
        EXPECT_GE(made, 1);
        EXPECT_LT(made, 1'000) << "1 MB was never reached";
        EXPECT_EQ(refusal.code(), "JOURNAL_FULL");
        EXPECT_NE(refusal.message().find("its limit is 1.0 MB"), std::string::npos) << refusal.message();
    }
    EngineProcess unlimited(DemosRoot(), {"--max-journal-mb", "0"});
    EXPECT_EQ(RefillUntilRefused(unlimited, madeAtOneMb + 5).first, madeAtOneMb + 5);
}

// ── Root: its own engine, on a temporary board root with symlinks pointing out of it ──

TEST(RootTest, SymlinksOutOfTheRootAndTheRootItselfAreRefused)
{
    std::string folder = (std::filesystem::temp_directory_path() / "perfboard-e2e-root-XXXXXX").string();
    ASSERT_NE(mkdtemp(folder.data()), nullptr);
    const std::filesystem::path root = folder;
    const std::filesystem::path outsideBoard =
        RepoRoot() / "tests/boards/embedded-fonts/embedded-fonts.kicad_pcb";
    std::filesystem::create_symlink(outsideBoard, root / "escape.kicad_pcb");
    std::filesystem::create_directory_symlink(RepoRoot() / "tests/boards", root / "outside");
    {
        EngineProcess engine(root);
        const CallResult file = Open(engine.Stub(), OpenRequest("escape.kicad_pcb"), nullptr);
        EXPECT_EQ(file.code, grpc::StatusCode::PERMISSION_DENIED);
        EXPECT_EQ(file.errorCode, code::k_boardOutsideRoot);
        EXPECT_EQ(Open(engine.Stub(), OpenRequest(root / "outside/embedded-fonts/embedded-fonts.kicad_pcb"),
                       nullptr)
                      .errorCode,
                  code::k_boardOutsideRoot);
        EXPECT_EQ(Open(engine.Stub(), OpenRequest(root), nullptr).errorCode, code::k_badBoardPath);
        EXPECT_EQ(engine.Stop(), 0);
    }
    std::filesystem::remove_all(root); // removes the links, not what they point to
}

// ── Shutdown: its own engine ──

std::string FolderDigest(const std::filesystem::path& folder)
{
    const std::string command =
        "cd '" + folder.string() + "' && find . -type f -print0 | sort -z | xargs -0 sha256sum";
    // NOLINTNEXTLINE(cert-env33-c): runs our own engine binary on our own paths (no outside input)
    const std::unique_ptr<FILE, int (*)(FILE*)> pipe(popen(command.c_str(), "r"), pclose);
    std::string output;
    std::array<char, 4096> buffer{};
    while (pipe && fgets(buffer.data(), static_cast<int>(buffer.size()), pipe.get()) != nullptr) {
        output += buffer.data();
    }
    return output;
}

TEST(ShutdownTest, SigtermWithAnOpenSessionExitsCleanly)
{
    const std::filesystem::path folder = Ecc83().parent_path();
    const std::string before = FolderDigest(folder);
    EngineProcess engine(DemosRoot());
    std::string sessionId;
    ASSERT_EQ(Open(engine.Stub(), OpenRequest(Ecc83()), &sessionId).code, grpc::StatusCode::OK);
    const std::filesystem::path socket = engine.GetSocketConst();
    EXPECT_EQ(engine.Stop(), 0);
    EXPECT_FALSE(std::filesystem::exists(socket));
    EXPECT_EQ(FolderDigest(folder), before); // nothing written, no lock file left
}

// ── Open / close soak (M3 exit check 4): its own engine ──

// M5-T13 (B444): the soak's engine keeps one malloc heap, and the engine hands freed pages back at every
// close (EngineService::CloseSession). glibc gives each thread that frees memory a heap of its own (an
// "arena") and keeps what is freed there; KiCad's pool threads make and free a board's data on whichever
// thread got the job, so with many heaps the resident memory after 50 opens swung by 14 to 24 MB with no leak
// at all, and with the trim alone it still climbed about 0.33 MB an open (each heap breaks up on its own).
// One heap with the trim levels off: what is left is what is held. This is the test's setting only: `serve`
// keeps glibc's default heaps (the M5 plan's "M5-T13 notes" has every run).
constexpr const char* k_oneMallocHeap = "MALLOC_ARENA_MAX=1";
// The cycle count and the growth limit by M5-T13's rule v3 (the M5 plan's "M5-T13 notes"): the limit sits
// halfway between the largest growth with no leak and the smallest with a planted leak of 64 KiB an open,
// rounded down to 0.1 MB, and the two must be at least 1 MB apart. B800 (2026-11-22, the build machine)
// measured it again, alone and beside a real build. With 50 cycles the gap did not hold: no leak reached
// 8.25 MB in a chain that shared the machine (load 41), and the planted leak read 9.02 MB at the least
// (M5-T13). With 100 cycles the growth with no leak levels off while a leak keeps adding: 25 runs each way
// (10 alone, 10 beside one build at load 14 to 19, 5 beside two builds at load 30 to 34) gave 6.59 to 8.12 MB
// with no leak and 12.94 to 14.25 MB with the planted leak. Halfway: (8.12 + 12.94) / 2 = 10.53 MB, rounded
// down to 10.5 MB. The BACKLOG's row B800 has every run.
constexpr int k_soakCycles = 100;
constexpr std::int64_t k_soakGrowthLimitBytes = 10'500'000;

TEST(SoakTest, HundredOpenCloseCyclesOnCm5)
{
    const std::filesystem::path cm5 = DemosRoot() / "cm5_minima/CM5_MINIMA_3.kicad_pcb";
    EngineProcess engine(DemosRoot(), {}, ExtraEnvironment{{k_oneMallocHeap}});
    std::int64_t afterFive = 0;
    for (int cycle = 1; cycle <= k_soakCycles; ++cycle) {
        std::string sessionId;
        ASSERT_EQ(Open(engine.Stub(), OpenRequest(cm5), &sessionId).code, grpc::StatusCode::OK) << cycle;
        ASSERT_EQ(Close(engine.Stub(), sessionId).code, grpc::StatusCode::OK) << cycle;
        if (cycle == 5) {
            afterFive = engine.ResidentBytes();
        }
    }
    const std::int64_t growth = engine.ResidentBytes() - afterFive;
    std::cout << std::format(
        "open/close soak on cm5: resident memory after cycle 5 {:.1f} MB, growth to cycle {} "
        "{:.2f} MB\n",
        static_cast<double>(afterFive) / 1e6, k_soakCycles, static_cast<double>(growth) / 1e6);
    EXPECT_LE(growth, k_soakGrowthLimitBytes) // M3 exit check 4, with one heap (B444)
        << "growth to cycle " << k_soakCycles << ": " << growth << " bytes";
    EXPECT_EQ(engine.Stop(), 0);
}

// ── Render (D1-T3): pictures over gRPC, two engines ──

class RenderTest : public ::testing::Test
{
protected:
    static void SetUpTestSuite()
    {
        s_engine = std::make_unique<EngineProcess>(DemosRoot());
        s_other = std::make_unique<EngineProcess>(DemosRoot());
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

std::unique_ptr<EngineProcess> RenderTest::s_engine;
std::unique_ptr<EngineProcess> RenderTest::s_other;

CallResult Render(pb::EngineService::Stub& stub, const pb::RenderRequest& request,
                  pb::RenderResponse* response)
{
    return Call([&](grpc::ClientContext& context) { return stub.Render(&context, request, response); });
}

// The pictures each core board is drawn as: the default PNG and SVG, F.Cu alone as PNG (800 px) and SVG, a 10
// mm SVG region (its box is filled in by the test), and (D1-T15) every mark with GND highlighted, as PNG and
// SVG.
std::vector<pb::RenderRequest> PictureRequests(const std::string& sessionId)
{
    std::vector<pb::RenderRequest> requests(7);
    for (pb::RenderRequest& request : requests) {
        request.mutable_branch()->set_session_id(sessionId);
    }
    requests[1].set_format(pb::RenderRequest::FORMAT_SVG);
    requests[2].add_layers(0);
    requests[2].set_width_px(800);
    requests[3].add_layers(0);
    requests[3].set_format(pb::RenderRequest::FORMAT_SVG);
    requests[4].set_format(pb::RenderRequest::FORMAT_SVG);
    for (const std::size_t marked : {5U, 6U}) {
        requests[marked].add_highlight_nets("GND");
        requests[marked].set_annotate_findings(true);
        requests[marked].set_mark_decoupling(true);
        requests[marked].set_mark_fixed_parts(true);
    }
    requests[6].set_format(pb::RenderRequest::FORMAT_SVG);
    return requests;
}

// The head's fingerprint from the journal line (the board must be unchanged by pictures).
std::string HeadFingerprint(pb::EngineService::Stub& stub, const std::string& sessionId)
{
    pb::GetJournalRequest request;
    request.mutable_session_ref()->set_session_id(sessionId);
    pb::GetJournalResponse journal;
    EXPECT_EQ(
        Call([&](grpc::ClientContext& context) { return stub.GetJournal(&context, request, &journal); }).code,
        grpc::StatusCode::OK);
    const nlohmann::json line = nlohmann::json::parse(journal.journal_blob().journal_json());
    EXPECT_EQ(line["journal"]["head_fingerprint"], line["journal"]["header"]["load_fingerprint"]);
    return line["journal"]["head_fingerprint"].dump();
}

TEST_F(RenderTest, EachCoreBoardGivesTheSameBytesFromTwoProcessesAndStaysUnchanged)
{
    for (const std::filesystem::path& board : CorpusBoards("core")) {
        SCOPED_TRACE(board.filename().string());
        std::string first;
        std::string second;
        ASSERT_EQ(Open(Stub(), OpenRequest(board), &first).code, grpc::StatusCode::OK);
        ASSERT_EQ(Open(s_other->Stub(), OpenRequest(board), &second).code, grpc::StatusCode::OK);
        std::vector<pb::RenderRequest> mine = PictureRequests(first);
        std::vector<pb::RenderRequest> theirs = PictureRequests(second);
        for (std::size_t i = 0; i < mine.size(); ++i) {
            pb::RenderResponse one;
            pb::RenderResponse two;
            if (i == 4) { // 10 mm around the middle of the default picture
                pb::RenderResponse whole;
                ASSERT_EQ(Render(Stub(), mine[0], &whole).code, grpc::StatusCode::OK);
                const std::int64_t x = (whole.region().min().x_nm() + whole.region().max().x_nm()) / 2;
                const std::int64_t y = (whole.region().min().y_nm() + whole.region().max().y_nm()) / 2;
                for (pb::RenderRequest* request : {&mine[4], &theirs[4]}) {
                    request->mutable_region()->mutable_min()->set_x_nm(x - 5'000'000);
                    request->mutable_region()->mutable_min()->set_y_nm(y - 5'000'000);
                    request->mutable_region()->mutable_max()->set_x_nm(x + 5'000'000);
                    request->mutable_region()->mutable_max()->set_y_nm(y + 5'000'000);
                }
            }
            ASSERT_EQ(Render(Stub(), mine[i], &one).code, grpc::StatusCode::OK);
            ASSERT_EQ(Render(s_other->Stub(), theirs[i], &two).code, grpc::StatusCode::OK);
            EXPECT_EQ(one.image(), two.image()) << "picture " << i;
            EXPECT_EQ(one.summary(), two.summary());
            const bool isSvg = mine[i].format() == pb::RenderRequest::FORMAT_SVG;
            EXPECT_TRUE(one.image().starts_with(isSvg ? std::string("<?xml") : std::string("\x89PNG")));
            EXPECT_EQ(one.width_px() == 0, isSvg);
            EXPECT_EQ(one.layers_size(), one.layer_names_size());
            std::cout << std::format("[ render ] {}: {} bytes, {}\n", board.filename().string(),
                                     one.image().size(), one.summary());
        }
        EXPECT_EQ(HeadFingerprint(Stub(), first), HeadFingerprint(s_other->Stub(), second));
        EXPECT_EQ(Close(Stub(), first).code, grpc::StatusCode::OK);
        EXPECT_EQ(Close(s_other->Stub(), second).code, grpc::StatusCode::OK);
    }
}

// D1-T15: the marks and their counts. ecc83 has no DRC errors, no decoupling pairs (no ICs) and 8 parts a
// placement job keeps (its connectors).
TEST_F(RenderTest, MarksAreDrawnAndCounted)
{
    const Ecc83Session session(Stub());
    pb::RenderRequest plain;
    plain.mutable_branch()->set_session_id(session.GetIdConst());
    pb::RenderRequest marked = plain;
    marked.add_highlight_nets("GND");
    marked.set_annotate_findings(true);
    marked.set_mark_decoupling(true);
    marked.set_mark_fixed_parts(true);
    pb::RenderResponse plainPicture;
    pb::RenderResponse markedPicture;
    ASSERT_EQ(Render(Stub(), plain, &plainPicture).code, grpc::StatusCode::OK);
    ASSERT_EQ(Render(Stub(), marked, &markedPicture).code, grpc::StatusCode::OK);
    EXPECT_NE(markedPicture.image(), plainPicture.image());
    EXPECT_EQ(markedPicture.findings_marked(), 0);
    EXPECT_EQ(markedPicture.drc_errors(), 0);
    EXPECT_TRUE(
        markedPicture.summary().ends_with("; highlighted GND (yellow); 0 of 0 DRC errors marked; 0 "
                                          "decoupling pairs: 0 green (up to 3 mm), 0 amber (up "
                                          "to 10 mm), 0 red; 8 fixed parts outlined (8 by a guess, dashed); "
                                          "copper pours as filled at revision 0 (fresh)")) // M5-T9
        << markedPicture.summary();
    static_cast<void>(HeadFingerprint(Stub(), session.GetIdConst())); // it checks the board is unchanged
}

TEST_F(RenderTest, RequestsNotBuiltOrMalformedAreRefusedAndTheSessionStaysUsable)
{
    const Ecc83Session session(Stub());
    const auto request = [&] {
        pb::RenderRequest r;
        r.mutable_branch()->set_session_id(session.GetIdConst());
        return r;
    };
    pb::RenderResponse response;
    pb::RenderRequest schematic = request();
    schematic.set_view(pb::RenderRequest::VIEW_SCHEMATIC);
    pb::RenderRequest threeD = request();
    threeD.set_view(pb::RenderRequest::VIEW_BOARD_3D);
    pb::RenderRequest tooMany = request();
    for (int i = 0; i < 9; ++i) {
        tooMany.add_highlight_nets("N" + std::to_string(i));
    }
    pb::RenderRequest twice = request();
    twice.add_highlight_nets("GND");
    twice.add_highlight_nets("GND");
    pb::RenderRequest unknown = request();
    unknown.add_highlight_nets("GDN");
    pb::RenderRequest wide = request();
    wide.set_width_px(9'000);
    pb::RenderRequest empty = request();
    empty.mutable_region()->mutable_min()->set_x_nm(5);
    empty.mutable_region()->mutable_max()->set_x_nm(5);
    empty.mutable_region()->mutable_max()->set_y_nm(9);
    pb::RenderRequest noLayer = request();
    noLayer.add_layers(4); // In1.Cu: ecc83 has 2 copper layers
    const std::vector<std::tuple<pb::RenderRequest, grpc::StatusCode, std::string_view>> cases{
        {schematic, grpc::StatusCode::FAILED_PRECONDITION, code::k_wrongSessionKind}, // M8b-T8
        {threeD, grpc::StatusCode::UNIMPLEMENTED, code::k_unsupportedView},
        {tooMany, grpc::StatusCode::INVALID_ARGUMENT, code::k_badRender},
        {twice, grpc::StatusCode::INVALID_ARGUMENT, code::k_badRender},
        {unknown, grpc::StatusCode::NOT_FOUND, code::k_unknownNet},
        {wide, grpc::StatusCode::INVALID_ARGUMENT, code::k_badWidth},
        {empty, grpc::StatusCode::INVALID_ARGUMENT, code::k_badRegion},
        {noLayer, grpc::StatusCode::INVALID_ARGUMENT, code::k_badRender},
    };
    for (const auto& [refused, status, errorCode] : cases) {
        const CallResult result = Render(Stub(), refused, &response);
        EXPECT_EQ(result.code, status) << errorCode;
        EXPECT_EQ(result.errorCode, errorCode);
        EXPECT_FALSE(result.hint.empty()) << errorCode;
    }
    // A schematic picture's hint says how to get one (M8b-T8); an unknown net's, the closest names (D1-T15).
    EXPECT_NE(Render(Stub(), schematic, &response).hint.find("schematic session"), std::string::npos);
    EXPECT_NE(Render(Stub(), unknown, &response).hint.find("the closest: GND"), std::string::npos);
    EXPECT_EQ(Render(Stub(), request(), &response).code, grpc::StatusCode::OK); // still usable
    EXPECT_FALSE(response.image().empty());
}

} // namespace
