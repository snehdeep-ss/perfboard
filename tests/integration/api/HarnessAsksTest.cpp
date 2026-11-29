// End-to-end, the harness's asks (D1-T17d; asked by a client of the API): SessionInfo names the board's
// layers (which are used), its copper layer count, its outline box and area (also
// DesignMetrics.board_area_mm2), and, when asked, the fingerprint and a SHA-256 of the same text; GetJournal
// gives a time per entry beside the journal; Export gives the board as KiCad files and changes nothing; a DRC
// report says which rules the board turns off and which the engine skips. And B188: the same board's DRC
// gives the same findings each time it is opened again in one engine (KiCad had measured lengths in
// memory-address order: patch 0004).

#include "EngineProcess.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::e2e::EngineProcess;
using perfboard::e2e::RepoRoot;
namespace code = perfboard::api::error_code;

std::filesystem::path Demos()
{
    return RepoRoot() / "third_party/kicad/demos";
}

std::filesystem::path Ecc83()
{
    return Demos() / "ecc83/ecc83-pp.kicad_pcb";
}

std::filesystem::path OneAirMax()
{
    return Demos() / "openair-max/One-Air-Max.kicad_pcb";
}

std::int64_t NowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

class HarnessAsksTest : public ::testing::Test
{
protected:
    static void SetUpTestSuite() { s_engine = std::make_unique<EngineProcess>(Demos()); }
    static void TearDownTestSuite() { s_engine.reset(); }
    void TearDown() override { Close(); }

    static pb::EngineService::Stub& Stub() { return s_engine->Stub(); }

    void Open(const std::filesystem::path& board)
    {
        pb::OpenSessionRequest open;
        open.set_kicad_project_path(board.string());
        grpc::ClientContext context;
        ASSERT_TRUE(Stub().OpenSession(&context, open, &m_opened).ok());
    }
    void Close()
    {
        pb::CloseSessionRequest close;
        close.mutable_session_ref()->set_session_id(m_opened.session_info().session_id());
        pb::CloseSessionResponse closed;
        grpc::ClientContext context;
        static_cast<void>(Stub().CloseSession(&context, close, &closed));
    }
    [[nodiscard]] const std::string& SessionId() const { return m_opened.session_info().session_id(); }
    [[nodiscard]] const pb::SessionInfo& Opened() const { return m_opened.session_info(); }

    [[nodiscard]] pb::SessionInfo Info(const bool withFingerprint) const
    {
        pb::GetSessionInfoRequest request;
        request.mutable_session_ref()->set_session_id(SessionId());
        request.set_with_fingerprint(withFingerprint);
        pb::GetSessionInfoResponse response;
        grpc::ClientContext context;
        EXPECT_TRUE(Stub().GetSessionInfo(&context, request, &response).ok());
        return response.session_info();
    }
    [[nodiscard]] pb::GetJournalResponse Journal() const
    {
        pb::GetJournalRequest request;
        request.mutable_session_ref()->set_session_id(SessionId());
        pb::GetJournalResponse response;
        grpc::ClientContext context;
        EXPECT_TRUE(Stub().GetJournal(&context, request, &response).ok());
        return response;
    }
    // Turns `refdes` a quarter turn: one journal entry.
    void Turn(const std::string& refdes) const
    {
        pb::ApplyRequest request;
        pb::Transaction& transaction = *request.mutable_transaction();
        transaction.mutable_branch()->set_session_id(SessionId());
        transaction.set_intent("turn " + refdes);
        pb::Op& op = *transaction.add_ops();
        op.set_op_id("turn");
        op.mutable_rotate()->mutable_item()->set_refdes(refdes);
        op.mutable_rotate()->set_rotation_ddeg(900);
        pb::ApplyResponse response;
        grpc::ClientContext context;
        ASSERT_TRUE(Stub().Apply(&context, request, &response).ok());
        ASSERT_TRUE(response.apply_result().committed());
    }
    // The call's status and its ErrorInfo code (empty when it worked).
    [[nodiscard]] std::pair<grpc::StatusCode, std::string> Export(const std::vector<std::string>& formats,
                                                                  pb::ExportResponse* response,
                                                                  const std::string& preset = "") const
    {
        pb::ExportRequest request;
        for (const std::string& format : formats) {
            request.add_formats(format);
        }
        request.set_fab_preset(preset);
        return SendExport(request, response);
    }
    // L1-T3: the "kicad" files and the board for an older KiCad, `target`.
    [[nodiscard]] std::pair<grpc::StatusCode, std::string>
    ExportFor(const std::string& target, const bool shouldAcceptLoss, pb::ExportResponse* response) const
    {
        pb::ExportRequest request;
        request.add_formats("kicad");
        request.set_kicad_target(target);
        request.set_accept_loss(shouldAcceptLoss);
        return SendExport(request, response);
    }
    [[nodiscard]] std::pair<grpc::StatusCode, std::string> SendExport(pb::ExportRequest request,
                                                                      pb::ExportResponse* response) const
    {
        request.mutable_branch()->set_session_id(SessionId());
        grpc::ClientContext context;
        const grpc::Status status = Stub().Export(&context, request, response);
        return {status.error_code(), perfboard::api::ErrorInfoOf(context).value_or(pb::ErrorInfo{}).code()};
    }

    static std::unique_ptr<EngineProcess> s_engine;

private:
    pb::OpenSessionResponse m_opened;
};

std::unique_ptr<EngineProcess> HarnessAsksTest::s_engine;

TEST_F(HarnessAsksTest, SessionInfoNamesTheLayersTheOutlineAndOnlyWhenAskedTheHashes)
{
    for (const auto& [board, copper] : {std::pair{Ecc83(), 2}, std::pair{OneAirMax(), 4}}) {
        SCOPED_TRACE(board.filename().string());
        Open(board);
        const pb::SessionInfo& info = Opened();
        EXPECT_EQ(info.copper_layer_count(), copper);
        const auto copperLayers = std::ranges::count_if(info.layers(), &pb::BoardLayer::is_copper);
        EXPECT_EQ(copperLayers, copper);
        ASSERT_FALSE(info.layers().empty());
        EXPECT_EQ(info.layers(0).number(), 0); // top copper first, as KiCad's layer panel
        EXPECT_TRUE(info.layers(0).is_used());
        EXPECT_FALSE(info.layers(0).name().empty());
        EXPECT_TRUE(std::ranges::any_of(info.layers(), [](const pb::BoardLayer& l) { return !l.is_used(); }))
            << "every layer used: the check would see nothing";

        ASSERT_TRUE(info.has_outline_box() && info.has_outline_area_mm2());
        const pb::Box2& box = info.outline_box();
        const double boxArea = static_cast<double>(box.max().x_nm() - box.min().x_nm()) *
                               static_cast<double>(box.max().y_nm() - box.min().y_nm()) / 1e12;
        EXPECT_GT(info.outline_area_mm2(), 0.5 * boxArea);
        EXPECT_LE(info.outline_area_mm2(), boxArea * (1.0 + 1e-12));
        EXPECT_DOUBLE_EQ(info.metrics().board_area_mm2(), info.outline_area_mm2());

        EXPECT_FALSE(info.has_hashes());
        EXPECT_FALSE(Info(false).has_hashes());
        const pb::SessionInfo hashed = Info(true);
        ASSERT_TRUE(hashed.has_hashes());
        const nlohmann::json head =
            nlohmann::json::parse(Journal().journal_blob().journal_json())["journal"]["head_fingerprint"];
        EXPECT_EQ(std::format("{:016x}", hashed.hashes().fingerprint()), head["hash"].get<std::string>());
        EXPECT_EQ(hashed.hashes().text_bytes(), head["text_bytes"].get<std::int64_t>());
        EXPECT_EQ(hashed.hashes().sha256().size(), 64U);
        EXPECT_EQ(Info(true).hashes().sha256(), hashed.hashes().sha256()); // the same board, the same hash
        Close();
    }
}

TEST_F(HarnessAsksTest, EachJournalEntryGetsATimeBesideTheJournal)
{
    for (const std::filesystem::path& board : {Ecc83(), OneAirMax()}) {
        SCOPED_TRACE(board.filename().string());
        Open(board);
        EXPECT_TRUE(Journal().committed_unix_ms().empty());
        const std::int64_t before = NowMs();
        Turn("C1");
        Turn("C2");
        const std::int64_t after = NowMs();
        const pb::GetJournalResponse journal = Journal();
        ASSERT_EQ(journal.committed_unix_ms_size(), 2);
        EXPECT_GE(journal.committed_unix_ms(0), before);
        EXPECT_LE(journal.committed_unix_ms(0), journal.committed_unix_ms(1));
        EXPECT_LE(journal.committed_unix_ms(1), after);
        // never in the journal itself: the same requests give the same journal text
        EXPECT_EQ(journal.journal_blob().journal_json().find(std::to_string(journal.committed_unix_ms(0))),
                  std::string::npos);
        Close();
        Open(board); // a new session starts with no times
        EXPECT_TRUE(Journal().committed_unix_ms().empty());
        Close();
    }
}

TEST_F(HarnessAsksTest, ExportGivesTheKicadFilesAndChangesNothing)
{
    for (const std::filesystem::path& board : {Ecc83(), OneAirMax()}) {
        SCOPED_TRACE(board.filename().string());
        const std::string stem = board.stem().string();
        Open(board);
        Turn("C1");
        const pb::SessionInfo before = Info(true);
        pb::ExportResponse exported;
        ASSERT_EQ(Export({"kicad"}, &exported).first, grpc::StatusCode::OK);
        ASSERT_TRUE(exported.files().contains(stem + ".kicad_pcb"));
        EXPECT_TRUE(exported.files().contains(stem + ".kicad_pro")); // the rules come along
        EXPECT_NE(exported.files().at(stem + ".kicad_pcb").find("(kicad_pcb"), std::string::npos);
        const pb::SessionInfo after = Info(true);
        EXPECT_EQ(after.hashes().sha256(), before.hashes().sha256());
        EXPECT_EQ(after.revision(), before.revision());

        pb::ExportResponse refused;
        EXPECT_EQ(Export({}, &refused),
                  std::pair(grpc::StatusCode::INVALID_ARGUMENT, std::string(code::k_noFormat)));
        EXPECT_EQ(Export({"kicad", "gerber"}, &refused),
                  std::pair(grpc::StatusCode::UNIMPLEMENTED, std::string(code::k_notImplemented)));
        EXPECT_EQ(Export({"kicad"}, &refused, "jlcpcb_assembly"),
                  std::pair(grpc::StatusCode::INVALID_ARGUMENT, std::string(code::k_unsupportedField)));
        EXPECT_EQ(Info(true).hashes().sha256(), before.hashes().sha256());
        Close();
    }
}

// L1-T3: the board for KiCad 9.0 beside the newest files, with KiCad's report; the session unchanged; an
// unknown target, or accept_loss alone, refused before anything is written.
TEST_F(HarnessAsksTest, ExportForAnOlderKicadGivesItsFilesAndReport)
{
    const std::filesystem::path board = Ecc83();
    const std::string stem = board.stem().string();
    Open(board);
    Turn("C1");
    const pb::SessionInfo before = Info(true);
    pb::ExportResponse exported;
    ASSERT_EQ(ExportFor("KiCad 9.0", false, &exported).first, grpc::StatusCode::OK);
    const pb::KicadDowngrade& downgrade = exported.downgrade();
    EXPECT_EQ(downgrade.outcome(), pb::KicadDowngrade::OUTCOME_WRITTEN) << downgrade.reason();
    EXPECT_EQ(downgrade.target(), "KiCad 9.0");
    EXPECT_EQ(downgrade.file_version(), 20241229);
    EXPECT_TRUE(downgrade.changes().empty());
    ASSERT_TRUE(downgrade.files().contains(stem + ".kicad_pcb"));
    EXPECT_NE(downgrade.files().at(stem + ".kicad_pcb").find("(version 20241229)"), std::string::npos);
    EXPECT_TRUE(downgrade.files().contains(stem + ".kicad_pro"));
    ASSERT_TRUE(exported.files().contains(stem + ".kicad_pcb")); // the newest format, always
    EXPECT_EQ(exported.files().at(stem + ".kicad_pcb").find("(version 20241229)"), std::string::npos);
    EXPECT_EQ(Info(true).hashes().sha256(), before.hashes().sha256());
    EXPECT_EQ(Info(true).revision(), before.revision());

    pb::ExportResponse refused;
    EXPECT_EQ(ExportFor("8.0", false, &refused),
              std::pair(grpc::StatusCode::INVALID_ARGUMENT, std::string(code::k_unknownKicadTarget)));
    EXPECT_EQ(ExportFor("", true, &refused),
              std::pair(grpc::StatusCode::INVALID_ARGUMENT, std::string(code::k_unsupportedField)));
    pb::ExportResponse newest;
    ASSERT_EQ(Export({"kicad"}, &newest).first, grpc::StatusCode::OK);
    EXPECT_FALSE(newest.has_downgrade()); // only when asked
    Close();
}

TEST_F(HarnessAsksTest, TheDrcReportSaysWhichRulesAreOffAndWhy)
{
    for (const std::filesystem::path& board : {Ecc83(), OneAirMax()}) {
        SCOPED_TRACE(board.filename().string());
        Open(board);
        pb::RunDrcRequest request;
        request.mutable_branch()->set_session_id(SessionId());
        request.set_full(true);
        pb::RunDrcResponse response;
        grpc::ClientContext context;
        ASSERT_TRUE(Stub().RunDrc(&context, request, &response).ok());
        const pb::CheckReport& report = response.check_report();
        // M5-T6: ecc83's parts are all in its project's own library, so all checked; One-Air-Max's libraries
        // are in no table it has, so the library checks are skipped there, and the report says which
        // libraries.
        const std::vector<std::string> skipped =
            board == OneAirMax() ? std::vector<std::string>{"lib_footprint_issues", "lib_footprint_mismatch"}
                                 : std::vector<std::string>{};
        EXPECT_EQ(std::vector<std::string>(report.engine_skipped_rules().begin(),
                                           report.engine_skipped_rules().end()),
                  skipped);
        EXPECT_EQ(report.libraries_not_checked_size() > 0, board == OneAirMax());
        std::set<std::string> both(report.board_disabled_rules().begin(),
                                   report.board_disabled_rules().end());
        both.insert(report.engine_skipped_rules().begin(), report.engine_skipped_rules().end());
        EXPECT_EQ(std::vector<std::string>(both.begin(), both.end()),
                  std::vector<std::string>(report.disabled_rules().begin(), report.disabled_rules().end()));
        if (board == OneAirMax()) {
            EXPECT_FALSE(report.board_disabled_rules().empty()); // One-Air-Max turns some off itself
        }
        Close();
    }
}

std::filesystem::path Microwave()
{
    return Demos() / "microwave/microwave.kicad_pcb";
}

// Item 16: on microwave four parts share the refdes POLY; the views give each a unique name, which names
// exactly that part in an `items` query.
TEST_F(HarnessAsksTest, AUniqueNameNamesOnePartOfASharedRefdes)
{
    Open(Microwave());
    const auto query = [&](const std::string& refdes) {
        pb::QueryRequest request;
        request.mutable_branch()->set_session_id(SessionId());
        request.mutable_items()->add_items()->set_refdes(refdes);
        pb::QueryResponse response;
        grpc::ClientContext context;
        EXPECT_TRUE(Stub().Query(&context, request, &response).ok());
        return nlohmann::json::parse(response.items_json());
    };
    const nlohmann::json shared = query("POLY")["footprints"];
    ASSERT_GE(shared.size(), 2U);
    std::set<std::string> names;
    for (const nlohmann::json& part : shared) {
        ASSERT_TRUE(part.contains("name") && part.contains("id")) << part.dump();
        names.insert(part["name"].get<std::string>());
        const nlohmann::json one = query(part["name"].get<std::string>())["footprints"];
        ASSERT_EQ(one.size(), 1U) << part["name"];
        EXPECT_EQ(one[0]["id"], part["id"]);
    }
    EXPECT_EQ(names.size(), shared.size()); // each its own name
}

// Item 17: a close that expects another revision is refused and closes nothing.
TEST_F(HarnessAsksTest, ACloseExpectingAnotherRevisionIsRefused)
{
    for (const std::filesystem::path& board : {Ecc83(), OneAirMax()}) {
        SCOPED_TRACE(board.filename().string());
        Open(board);
        Turn("C1");
        pb::CloseSessionRequest close;
        close.mutable_session_ref()->set_session_id(SessionId());
        close.set_expect_revision(0);
        pb::CloseSessionResponse closed;
        {
            grpc::ClientContext context;
            EXPECT_EQ(Stub().CloseSession(&context, close, &closed).error_code(),
                      grpc::StatusCode::FAILED_PRECONDITION);
            EXPECT_EQ(perfboard::api::ErrorInfoOf(context).value_or(pb::ErrorInfo{}).code(),
                      perfboard::kernel::error_code::k_staleRevision);
        }
        EXPECT_EQ(Info(false).revision(), 1U); // still open, unchanged
        close.set_expect_revision(1);
        grpc::ClientContext context;
        EXPECT_TRUE(Stub().CloseSession(&context, close, &closed).ok());
    }
}

// Decision 1: an export over the server's message limit is refused, named, and changes nothing (One-Air-Max's
// files are about 2.5 MB; this engine allows 1 MB).
class ExportLimitTest : public HarnessAsksTest
{
protected:
    static void SetUpTestSuite()
    {
        s_engine =
            std::make_unique<EngineProcess>(Demos(), std::vector<std::string>{"--max-message-mb", "1"});
    }
};

TEST_F(ExportLimitTest, AnExportOverTheMessageLimitIsRefused)
{
    Open(OneAirMax());
    const std::string before = Info(true).hashes().sha256();
    pb::ExportResponse exported;
    EXPECT_EQ(Export({"kicad"}, &exported),
              std::pair(grpc::StatusCode::RESOURCE_EXHAUSTED, std::string(code::k_exportTooBig)));
    EXPECT_TRUE(exported.files().empty());
    EXPECT_EQ(Info(true).hashes().sha256(), before);
}

// B188: KiCad measured track lengths, found from-to paths and listed a finding's items in memory-address
// order, which changes each time a board is opened again in one process (vme-wren: 17.5136 mm, then 17.5062
// mm). Patches 0004 and 0005, and the items in ID order (BoardInspector), fixed it. With KiCad's cut-off
// lifted (patch 0008), every finding must be the same each time, its number aside.
class DrcReloadTest : public HarnessAsksTest
{
};

TEST_F(DrcReloadTest, TheSameBoardOpenedAgainGivesTheSameFindings)
{
    std::vector<std::multiset<std::string>> runs;
    for (int run = 0; run < 2; ++run) {
        Open(Demos() / "vme-wren/vme-wren.kicad_pcb");
        pb::RunDrcRequest request;
        request.mutable_branch()->set_session_id(SessionId());
        request.set_full(true);
        pb::RunDrcResponse response;
        grpc::ClientContext context;
        ASSERT_TRUE(Stub().RunDrc(&context, request, &response).ok());
        const pb::CheckReport& report = response.check_report();
        EXPECT_EQ(report.capped_types_size(), 0);
        std::multiset<std::string> findings;
        for (pb::Finding finding : report.findings()) {
            finding.clear_id();
            findings.insert(finding.SerializeAsString());
        }
        runs.push_back(std::move(findings));
        Close();
    }
    EXPECT_GT(runs[0].size(), 100U);
    EXPECT_TRUE(runs[1] == runs[0]) << "the second opening's DRC differs";
}

} // namespace
