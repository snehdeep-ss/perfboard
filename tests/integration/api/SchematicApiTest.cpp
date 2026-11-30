// End-to-end, the schematic over gRPC (M8b-T8, exit check 8's gRPC half; the rules: "M8b-T8: the API rules"
// in docs/plan/milestones/M8b-schematic-engine.md): `perfboard-engine serve` with a real schematic worker. A
// new schematic gets the beacon-like design's first transactions (tests/schematics/beacon-like/), then ERC,
// the sheet query, pictures (PNG and SVG), an undo, an export and the journal. The kinds never mix
// (WRONG_SESSION_KIND both ways). A worker killed in the middle of a call answers WORKER_DIED, and the engine
// stays up: the session closes and a new one opens. Its support (the proto's form of a line, the fixture) is
// in SchematicApiSupport.hpp, shared with SchematicLayoutApiTest (M8b2-T8).

#include "EngineProcess.hpp"
#include "SchematicApiSupport.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/SchematicMapping.hpp"
#include "perfboard/kernel/SchematicWorker.hpp"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <future>
#include <gtest/gtest.h>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
namespace code = perfboard::api::error_code;
using perfboard::e2e::EngineProcess;
using perfboard::e2e::RepoRoot;
using perfboard::e2e::schematic_api::BeaconLines;
using perfboard::e2e::schematic_api::Call;
using perfboard::e2e::schematic_api::Demos;
using perfboard::e2e::schematic_api::FactsOf;
using perfboard::e2e::schematic_api::Outcome;
using perfboard::e2e::schematic_api::SchematicSessionFixture;
using perfboard::e2e::schematic_api::SessionFacts;
using perfboard::e2e::schematic_api::ToProto;
using Json = nlohmann::json;

// How many of the beacon-like design's transactions the tests apply (its first: two sheets, the radio module
// and its decoupling; then more parts on them).
constexpr std::size_t k_transactions = 3;

// The engine's child that is the schematic worker (its name, as /proc/<pid>/stat cuts it), or -1.
pid_t WorkerOf(const pid_t engine)
{
    for (const auto& entry : std::filesystem::directory_iterator("/proc")) {
        std::ifstream stat(entry.path() / "stat");
        std::string text;
        if (!std::getline(stat, text)) {
            continue;
        }
        const std::size_t open = text.find('(');
        const std::size_t close = text.rfind(')');
        if (open == std::string::npos || close == std::string::npos) {
            continue;
        }
        std::istringstream rest(text.substr(close + 2));
        char state = 0;
        pid_t parent = 0;
        rest >> state >> parent;
        if (parent == engine && text.substr(open + 1, close - open - 1).starts_with("perfboard-schem")) {
            return static_cast<pid_t>(std::stol(text.substr(0, open)));
        }
    }
    return -1;
}

class SchematicApiTest : public SchematicSessionFixture
{
};

TEST_F(SchematicApiTest, ANewSchematicIsDrawnCheckedSeenUndoneAndExported)
{
    const std::vector<std::string> lines = BeaconLines();
    ASSERT_GE(lines.size(), k_transactions);
    const std::string session = OpenNew("beacon");
    for (std::size_t i = 0; i < k_transactions; ++i) {
        const pb::ApplyResult result = Apply(lines[i], session);
        EXPECT_TRUE(result.committed())
            << "transaction " << i + 1 << ": " << result.transaction_error().code() << ": "
            << result.transaction_error().message();
        EXPECT_EQ(result.new_revision(), i + 1);
    }

    pb::RunErcRequest erc;
    *erc.mutable_branch() = Branch(session);
    pb::RunErcResponse checked;
    {
        grpc::ClientContext context;
        ASSERT_TRUE(Stub().RunErc(&context, erc, &checked).ok());
    }
    const pb::CheckReport& report = checked.check_report();
    std::int32_t errors = 0;
    for (const pb::FindingCount& count : report.counts()) {
        errors += count.errors();
    }
    EXPECT_EQ(errors, report.errors());
    EXPECT_EQ(report.findings_size(), report.errors() + report.warnings());
    for (const pb::Finding& finding : report.findings()) {
        EXPECT_EQ(finding.checker(), "erc");
        EXPECT_FALSE(finding.sheet_path().empty());
    }
    std::cout << "ERC after " << k_transactions << " transactions: " << report.errors() << " errors, "
              << report.warnings() << " warnings\n";

    pb::QueryRequest sheet;
    *sheet.mutable_branch() = Branch(session);
    sheet.set_sheet("radio");
    pb::QueryResponse view;
    {
        grpc::ClientContext context;
        const grpc::Status status = Stub().Query(&context, sheet, &view);
        ASSERT_TRUE(status.ok()) << status.error_message();
    }
    const Json items = Json::parse(view.items_json());
    EXPECT_EQ(items.at("sheet"), "/radio/");
    EXPECT_FALSE(items.at("parts").empty());
    EXPECT_FALSE(items.at("nets").empty());
    EXPECT_TRUE(view.summary().starts_with("sheet /radio/: ")) << view.summary();
    sheet.set_sheet("no_such_sheet");
    const Outcome unknown =
        Call([&](grpc::ClientContext& context) { return Stub().Query(&context, sheet, &view); });
    EXPECT_EQ(unknown.code, grpc::StatusCode::NOT_FOUND);
    EXPECT_EQ(unknown.errorCode, code::k_unknownSheet);

    pb::RenderRequest render;
    *render.mutable_branch() = Branch(session);
    render.set_view(pb::RenderRequest::VIEW_SCHEMATIC);
    render.set_sheet("radio");
    pb::RenderResponse picture;
    {
        grpc::ClientContext context;
        const grpc::Status status = Stub().Render(&context, render, &picture);
        ASSERT_TRUE(status.ok()) << status.error_message();
    }
    EXPECT_TRUE(picture.image().starts_with(std::string("\x89PNG\r\n\x1a\n", 8)));
    EXPECT_GT(picture.image().size(), 10'000U);
    EXPECT_LT(picture.image().size(), 20'000'000U);
    EXPECT_NEAR(picture.width_px(), 1600, 20);
    EXPECT_GT(picture.height_px(), 0);
    render.set_format(pb::RenderRequest::FORMAT_SVG);
    render.set_sheet("/");
    {
        grpc::ClientContext context;
        ASSERT_TRUE(Stub().Render(&context, render, &picture).ok());
    }
    EXPECT_NE(picture.image().find("<svg"), std::string::npos);
    render.add_layers(0);
    const Outcome boardField =
        Call([&](grpc::ClientContext& context) { return Stub().Render(&context, render, &picture); });
    EXPECT_EQ(boardField.errorCode, code::k_unsupportedField);

    pb::UndoRequest undo;
    *undo.mutable_branch() = Branch(session);
    undo.set_to_revision(1);
    pb::UndoResponse undone;
    {
        grpc::ClientContext context;
        const grpc::Status status = Stub().Undo(&context, undo, &undone);
        ASSERT_TRUE(status.ok()) << status.error_message();
    }
    EXPECT_TRUE(undone.apply_result().committed()) << undone.apply_result().transaction_error().message();
    EXPECT_EQ(undone.apply_result().new_revision(), k_transactions + 1);

    pb::ExportRequest exportRequest;
    *exportRequest.mutable_branch() = Branch(session);
    exportRequest.add_formats("kicad");
    pb::ExportResponse exported;
    {
        grpc::ClientContext context;
        const grpc::Status status = Stub().Export(&context, exportRequest, &exported);
        ASSERT_TRUE(status.ok()) << status.error_message();
    }
    EXPECT_TRUE(exported.files().contains("beacon.kicad_sch"));
    EXPECT_TRUE(exported.files().contains("beacon.kicad_pro"));
    EXPECT_TRUE(exported.files().contains("radio.kicad_sch"));
    EXPECT_TRUE(exported.files().at("beacon.kicad_sch").starts_with("(kicad_sch"));

    pb::GetJournalRequest journal;
    journal.mutable_session_ref()->set_session_id(session);
    pb::GetJournalResponse journaled;
    {
        grpc::ClientContext context;
        ASSERT_TRUE(Stub().GetJournal(&context, journal, &journaled).ok());
    }
    const std::string& text = journaled.journal_blob().journal_json();
    EXPECT_EQ(static_cast<std::size_t>(journaled.committed_unix_ms_size()), k_transactions + 1); // beside it
    EXPECT_EQ(static_cast<std::size_t>(std::ranges::count(text, '\n')),
              k_transactions + 2); // header, entries
    pb::GetSessionInfoRequest info;
    info.mutable_session_ref()->set_session_id(session);
    pb::GetSessionInfoResponse described;
    {
        grpc::ClientContext context;
        ASSERT_TRUE(Stub().GetSessionInfo(&context, info, &described).ok());
    }
    EXPECT_EQ(described.session_info().revision(), k_transactions + 1);
    EXPECT_EQ(described.session_info().journal_entries(), k_transactions + 1);
    EXPECT_FALSE(described.session_info().is_read_only());

    // A board RPC on the schematic session.
    pb::RunDrcRequest drc;
    *drc.mutable_branch() = Branch(session);
    drc.set_full(true);
    pb::RunDrcResponse drcResponse;
    const Outcome wrongKind =
        Call([&](grpc::ClientContext& context) { return Stub().RunDrc(&context, drc, &drcResponse); });
    EXPECT_EQ(wrongKind.code, grpc::StatusCode::FAILED_PRECONDITION);
    EXPECT_EQ(wrongKind.errorCode, code::k_wrongSessionKind);
    Close(session);
}

// B870 (M8b2-T7): a transaction whose new part does not fit the sheet's A3 page grows it to A2, and the
// answer says so: an INFO finding of the checker "schematic_layout", type "page_grown", in the plain sentence
// of the worker's report. A part wider than A3's drawing area (its two pins 457.2 mm apart) and narrower than
// A2's.
TEST_F(SchematicApiTest, APageThatGrowsSaysSoInTheAnswer)
{
    const std::string session = OpenNew("wide");
    const std::string text =
        "(symbol \"Odd:Wide\" (property \"Reference\" \"X\") (property \"Value\" \"Wide\")\n"
        "  (symbol \"Wide_1_1\"\n"
        "    (pin passive line (at -228.6 0 0) (length 2.54) (name \"A\") (number \"1\"))\n"
        "    (pin passive line (at 228.6 0 180) (length 2.54) (name \"B\") (number \"2\"))))\n";
    const Json line{
        {"intent", "a wide part"},
        {"ops", Json::array({Json{{"op_id", "w"},
                                  {"add_symbol", Json{{"refdes_prefix", "X"}, {"symbol_text", text}}}}})}};
    const pb::ApplyResult result = Apply(line.dump(), session);
    ASSERT_TRUE(result.committed()) << result.transaction_error().code() << ": "
                                    << result.transaction_error().message();
    std::vector<std::string> pages;
    for (const pb::Finding& finding : result.new_findings()) {
        if (finding.checker() == "schematic_layout" && finding.type() == "page_grown") {
            EXPECT_EQ(finding.severity(), pb::Finding::SEVERITY_INFO);
            pages.push_back(finding.message());
        }
    }
    EXPECT_EQ(pages,
              std::vector<std::string>{"the root page grew from A3 to A2: the new parts did not fit A3"});
    Close(session);
}

TEST_F(SchematicApiTest, AnExportOpensAgainReadOnlyWithTheSameErcAndSheets)
{
    const std::vector<std::string> lines = BeaconLines();
    const std::string session = OpenNew("beacon");
    for (std::size_t i = 0; i < k_transactions; ++i) {
        EXPECT_TRUE(Apply(lines[i], session).committed());
    }
    const SessionFacts drawn = FactsOf(Stub(), session);
    pb::ExportRequest exportRequest;
    *exportRequest.mutable_branch() = Branch(session);
    exportRequest.add_formats("kicad");
    pb::ExportResponse exported;
    {
        grpc::ClientContext context;
        ASSERT_TRUE(Stub().Export(&context, exportRequest, &exported).ok());
    }
    Close(session);

    // The files as a user saves them, in a folder that is the root of a second engine.
    std::string root = (std::filesystem::temp_directory_path() / "perfboard-e2e-export-XXXXXX").string();
    ASSERT_NE(mkdtemp(root.data()), nullptr);
    std::filesystem::create_directory(std::filesystem::path(root) / "beacon");
    for (const auto& [name, bytes] : exported.files()) {
        std::ofstream(std::filesystem::path(root) / "beacon" / name, std::ios::binary) << bytes;
    }
    {
        EngineProcess second(root);
        pb::OpenSessionRequest open;
        open.set_schematic_project_path("beacon/beacon.kicad_pro");
        pb::OpenSessionResponse opened;
        {
            grpc::ClientContext context;
            const grpc::Status status = second.Stub().OpenSession(&context, open, &opened);
            ASSERT_TRUE(status.ok()) << status.error_message();
        }
        const std::string again = opened.session_info().session_id();
        EXPECT_TRUE(opened.session_info().is_read_only());
        const SessionFacts reopened = FactsOf(second.Stub(), again);
        EXPECT_EQ(reopened.erc.errors(), drawn.erc.errors());
        EXPECT_EQ(reopened.erc.warnings(), drawn.erc.warnings());
        ASSERT_EQ(reopened.erc.counts_size(), drawn.erc.counts_size());
        for (int i = 0; i < drawn.erc.counts_size(); ++i) {
            EXPECT_EQ(reopened.erc.counts(i).SerializeAsString(), drawn.erc.counts(i).SerializeAsString())
                << drawn.erc.counts(i).type();
        }
        EXPECT_EQ(reopened.views, drawn.views);
        // Read only: no transaction.
        pb::ApplySchematicRequest apply;
        *apply.mutable_schematic_transaction() = ToProto(lines.front(), again);
        pb::ApplySchematicResponse applied;
        {
            grpc::ClientContext context;
            ASSERT_TRUE(second.Stub().ApplySchematic(&context, apply, &applied).ok());
        }
        EXPECT_FALSE(applied.apply_result().committed());
        EXPECT_EQ(applied.apply_result().transaction_error().code(), "READ_ONLY_PROJECT");
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

// M8b3-T6: Export with kicad_target on a schematic session: every sheet and the project file for KiCad 10.0
// and 9.0 by KiCad's own downgrade, the same bytes when asked again, stamped with the release's file version;
// the 10.0 copy opened in a second engine has the same sheets' views and ERC as the session. An unknown
// target and accept_loss alone are refused, as for a board.
TEST_F(SchematicApiTest, AnExportForAnOlderKicadHasEverySheetAndOpensAgain)
{
    const std::vector<std::string> lines = BeaconLines();
    const std::string session = OpenNew("beacon");
    for (std::size_t i = 0; i < k_transactions; ++i) {
        EXPECT_TRUE(Apply(lines[i], session).committed());
    }
    const SessionFacts drawn = FactsOf(Stub(), session);
    const auto exportFor = [&](const std::string& target, pb::ExportResponse& exported) {
        pb::ExportRequest request;
        *request.mutable_branch() = Branch(session);
        request.add_formats("kicad");
        request.set_kicad_target(target);
        grpc::ClientContext context;
        return Stub().Export(&context, request, &exported);
    };
    pb::ExportResponse ten;
    pb::ExportResponse tenAgain;
    pb::ExportResponse nine;
    ASSERT_TRUE(exportFor("10.0", ten).ok());
    ASSERT_TRUE(exportFor("KiCad 10.0", tenAgain).ok());
    ASSERT_TRUE(exportFor("9.0", nine).ok());
    for (const auto& [exported, version] :
         {std::pair{&ten, std::string("20260306")}, std::pair{&nine, std::string("20250114")}}) {
        const pb::KicadDowngrade& downgrade = exported->downgrade();
        ASSERT_EQ(downgrade.outcome(), pb::KicadDowngrade::OUTCOME_WRITTEN) << downgrade.reason();
        EXPECT_EQ(std::to_string(downgrade.file_version()), version);
        EXPECT_TRUE(downgrade.changes().empty()) << downgrade.changes(0).feature();
        ASSERT_EQ(downgrade.files_size(), exported->files_size());
        for (const auto& [name, bytes] : exported->files()) {
            ASSERT_TRUE(downgrade.files().contains(name)) << name;
            if (name.ends_with(".kicad_sch")) {
                EXPECT_NE(downgrade.files().at(name).find("(version " + version + ")"), std::string::npos)
                    << name;
            }
        }
    }
    // File by file: a proto map's serialized order is not fixed, so the messages' bytes are not compared.
    ASSERT_EQ(ten.downgrade().files_size(), tenAgain.downgrade().files_size());
    for (const auto& [name, bytes] : ten.downgrade().files()) {
        ASSERT_TRUE(tenAgain.downgrade().files().contains(name)) << name;
        EXPECT_TRUE(bytes == tenAgain.downgrade().files().at(name)) << name << " differs when asked again";
    }
    pb::ExportResponse refused;
    const Outcome unknown = Call([&](grpc::ClientContext& context) {
        pb::ExportRequest request;
        *request.mutable_branch() = Branch(session);
        request.add_formats("kicad");
        request.set_kicad_target("8.0");
        return Stub().Export(&context, request, &refused);
    });
    EXPECT_EQ(unknown.errorCode, code::k_unknownKicadTarget);
    const Outcome lossAlone = Call([&](grpc::ClientContext& context) {
        pb::ExportRequest request;
        *request.mutable_branch() = Branch(session);
        request.add_formats("kicad");
        request.set_accept_loss(true);
        return Stub().Export(&context, request, &refused);
    });
    EXPECT_EQ(lossAlone.errorCode, code::k_unsupportedField);
    // The downgrades left the live session as it was: the same views and ERC, and it still takes a change.
    const SessionFacts after = FactsOf(Stub(), session);
    EXPECT_EQ(after.views, drawn.views);
    EXPECT_EQ(after.erc.errors(), drawn.erc.errors());
    EXPECT_EQ(after.erc.warnings(), drawn.erc.warnings());
    EXPECT_TRUE(Apply(lines[k_transactions], session).committed());
    Close(session);

    std::string root = (std::filesystem::temp_directory_path() / "perfboard-e2e-older-XXXXXX").string();
    ASSERT_NE(mkdtemp(root.data()), nullptr);
    std::filesystem::create_directory(std::filesystem::path(root) / "beacon");
    for (const auto& [name, bytes] : ten.downgrade().files()) {
        std::ofstream(std::filesystem::path(root) / "beacon" / name, std::ios::binary) << bytes;
    }
    {
        EngineProcess second(root);
        pb::OpenSessionRequest open;
        open.set_schematic_project_path("beacon/beacon.kicad_pro");
        pb::OpenSessionResponse opened;
        {
            grpc::ClientContext context;
            const grpc::Status status = second.Stub().OpenSession(&context, open, &opened);
            ASSERT_TRUE(status.ok()) << status.error_message();
        }
        const SessionFacts reopened = FactsOf(second.Stub(), opened.session_info().session_id());
        EXPECT_EQ(reopened.views, drawn.views);
        EXPECT_EQ(reopened.erc.errors(), drawn.erc.errors());
        EXPECT_EQ(reopened.erc.warnings(), drawn.erc.warnings());
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST_F(SchematicApiTest, AProjectOutsideTheRootIsRefused)
{
    pb::OpenSessionRequest open;
    open.set_schematic_project_path(
        (RepoRoot() / "tests/schematics/beacon-like").string()); // outside the demos
    pb::OpenSessionResponse opened;
    const Outcome outside =
        Call([&](grpc::ClientContext& context) { return Stub().OpenSession(&context, open, &opened); });
    EXPECT_EQ(outside.code, grpc::StatusCode::PERMISSION_DENIED);
    EXPECT_EQ(outside.errorCode, code::k_schematicOutsideRoot);
    open.set_schematic_project_path("no_such_project");
    EXPECT_EQ(Call([&](grpc::ClientContext& context) {
                  return Stub().OpenSession(&context, open, &opened);
              }).errorCode,
              code::k_schematicNotFound);
}

TEST_F(SchematicApiTest, SchematicRpcsOnABoardSessionAreRefused)
{
    pb::OpenSessionRequest open;
    open.set_kicad_project_path((Demos() / "ecc83/ecc83-pp.kicad_pcb").string());
    pb::OpenSessionResponse opened;
    {
        grpc::ClientContext context;
        ASSERT_TRUE(Stub().OpenSession(&context, open, &opened).ok());
    }
    const std::string session = opened.session_info().session_id();
    EXPECT_EQ(opened.session_info().kind(), pb::SESSION_KIND_BOARD);
    pb::RunErcRequest erc;
    *erc.mutable_branch() = Branch(session);
    pb::RunErcResponse checked;
    const Outcome refusedErc =
        Call([&](grpc::ClientContext& context) { return Stub().RunErc(&context, erc, &checked); });
    EXPECT_EQ(refusedErc.code, grpc::StatusCode::FAILED_PRECONDITION);
    EXPECT_EQ(refusedErc.errorCode, code::k_wrongSessionKind);
    pb::QueryRequest sheet;
    *sheet.mutable_branch() = Branch(session);
    sheet.set_sheet("/");
    pb::QueryResponse view;
    EXPECT_EQ(
        Call([&](grpc::ClientContext& context) { return Stub().Query(&context, sheet, &view); }).errorCode,
        code::k_wrongSessionKind);
    pb::ApplySchematicRequest apply;
    apply.mutable_schematic_transaction()->mutable_branch()->set_session_id(session);
    apply.mutable_schematic_transaction()->add_ops()->set_op_id("x");
    apply.mutable_schematic_transaction()->mutable_ops(0)->mutable_name_net()->set_old_name("A");
    pb::ApplySchematicResponse applied;
    EXPECT_EQ(Call([&](grpc::ClientContext& context) {
                  return Stub().ApplySchematic(&context, apply, &applied);
              }).errorCode,
              code::k_wrongSessionKind);
    Close(session);
}

TEST_F(SchematicApiTest, AWorkerKilledMidCallGivesWorkerDiedAndTheEngineStaysUp)
{
    const std::vector<std::string> lines = BeaconLines();
    const std::string session = OpenNew("");
    EXPECT_TRUE(Apply(lines.front(), session).committed());
    const pid_t worker = WorkerOf(s_engine->GetPid());
    ASSERT_GT(worker, 0) << "no schematic worker under the engine";
    ASSERT_EQ(kill(worker, SIGSTOP), 0); // so the call below is surely in the middle when the worker dies
    pb::RunErcRequest erc;
    *erc.mutable_branch() = Branch(session);
    auto pending = std::async(std::launch::async, [&] {
        pb::RunErcResponse checked;
        return Call([&](grpc::ClientContext& context) { return Stub().RunErc(&context, erc, &checked); });
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    ASSERT_EQ(kill(worker, SIGKILL), 0);
    const Outcome died = pending.get();
    EXPECT_EQ(died.code, grpc::StatusCode::FAILED_PRECONDITION);
    EXPECT_EQ(died.errorCode, perfboard::kernel::error_code::k_workerDied);
    pb::RunErcResponse again;
    EXPECT_EQ(
        Call([&](grpc::ClientContext& context) { return Stub().RunErc(&context, erc, &again); }).errorCode,
        perfboard::kernel::error_code::k_workerDied);
    Close(session);
    const std::string next = OpenNew("after");
    EXPECT_TRUE(Apply(lines.front(), next).committed());
    Close(next);
}

} // namespace
