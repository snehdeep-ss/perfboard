// End-to-end, the re-layout over gRPC (M8b2-T8's row; the lead's rules: T2.11 T8 of
// docs/plan/milestones/M8b2-readable-drawing.md): `perfboard-engine serve` with a real schematic worker. A
// new schematic gets the beacon-like design's first transactions, then LayoutSchematic of every page: one
// journal entry with one result ("layout") whose note names the pages; an undo across it gives back the
// exported bytes of before, an undo to it the tidy bytes; the journal, replayed by the worker in a new
// process, gives the same bytes again. An unknown sheet is refused with the sheets in its hint and nothing
// changed. A page that the re-layout shrinks says so (page_shrunk).

#include "EngineProcess.hpp"
#include "SchematicApiSupport.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::e2e::EngineBinary;
using perfboard::e2e::schematic_api::BeaconLines;
using perfboard::e2e::schematic_api::SchematicSessionFixture;
using Json = nlohmann::json;

constexpr std::size_t k_transactions = 3; // SchematicApiTest's: two sheets, the radio module and its parts

class SchematicLayoutApiTest : public SchematicSessionFixture
{
protected:
    static pb::ApplyResult Layout(const std::string& sessionId, const std::vector<std::string>& sheets)
    {
        pb::LayoutSchematicRequest request;
        request.mutable_branch()->set_session_id(sessionId);
        for (const std::string& sheet : sheets) {
            request.add_sheets(sheet);
        }
        pb::LayoutSchematicResponse response;
        grpc::ClientContext context;
        const grpc::Status status = Stub().LayoutSchematic(&context, request, &response);
        EXPECT_TRUE(status.ok()) << status.error_message();
        return response.apply_result();
    }
    // The session's .kicad_sch files as Export gives them, by name.
    static std::map<std::string, std::string> Sheets(const std::string& sessionId)
    {
        pb::ExportRequest request;
        request.mutable_branch()->set_session_id(sessionId);
        request.add_formats("kicad");
        pb::ExportResponse exported;
        grpc::ClientContext context;
        EXPECT_TRUE(Stub().Export(&context, request, &exported).ok());
        std::map<std::string, std::string> sheets;
        for (const auto& [name, bytes] : exported.files()) {
            if (name.ends_with(".kicad_sch")) {
                sheets.emplace(name, bytes);
            }
        }
        return sheets;
    }
    static pb::ApplyResult Undo(const std::string& sessionId, const std::uint64_t revision)
    {
        pb::UndoRequest request;
        request.mutable_branch()->set_session_id(sessionId);
        request.set_to_revision(revision);
        pb::UndoResponse response;
        grpc::ClientContext context;
        EXPECT_TRUE(Stub().Undo(&context, request, &response).ok());
        return response.apply_result();
    }
    static std::string Journal(const std::string& sessionId)
    {
        pb::GetJournalRequest request;
        request.mutable_session_ref()->set_session_id(sessionId);
        pb::GetJournalResponse response;
        grpc::ClientContext context;
        EXPECT_TRUE(Stub().GetJournal(&context, request, &response).ok());
        return response.journal_blob().journal_json();
    }
};

// The bytes of one file ("" when it can't be read).
std::string ReadBytes(const std::filesystem::path& file)
{
    const std::ifstream in(file, std::ios::binary);
    std::ostringstream bytes;
    bytes << in.rdbuf();
    return bytes.str();
}

// The .kicad_sch files of a folder, by name.
std::map<std::string, std::string> SheetsIn(const std::filesystem::path& folder)
{
    std::map<std::string, std::string> sheets;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        if (entry.path().extension() == ".kicad_sch") {
            sheets.emplace(entry.path().filename().string(), ReadBytes(entry.path()));
        }
    }
    return sheets;
}

// The worker's `replay` of `journal` in a process of its own, its copy saved into `copy`; its exit code.
int ReplayInANewProcess(const std::filesystem::path& journal, const std::filesystem::path& copy,
                        const std::filesystem::path& output)
{
    const std::filesystem::path worker = EngineBinary().parent_path() / "perfboard-schematic";
    const std::string command =
        std::format("PERFBOARD_ENGINE_DATA='{}' '{}' replay '{}' --save-copy '{}' > '{}' 2>&1",
                    (copy.parent_path() / "replay-data").string(), worker.string(), journal.string(),
                    copy.string(), output.string());
    // NOLINTNEXTLINE(cert-env33-c,concurrency-mt-unsafe): the test's own shell line, on its own files
    const int status = std::system(command.c_str());
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1; // NOLINT(hicpp-signed-bitwise): POSIX's macros
}

TEST_F(SchematicLayoutApiTest, AReLayoutAnUndoAcrossItAndAReplayInANewProcessGiveTheSameBytes)
{
    const std::vector<std::string> lines = BeaconLines();
    ASSERT_GE(lines.size(), k_transactions);
    const std::string session = OpenNew(""); // "perfboard": the worker's own copy names the files the same
    for (std::size_t i = 0; i < k_transactions; ++i) {
        ASSERT_TRUE(Apply(lines[i], session).committed()) << "transaction " << i + 1;
    }
    const std::map<std::string, std::string> before = Sheets(session);

    const pb::ApplyResult tidy = Layout(session, {});
    ASSERT_TRUE(tidy.committed()) << tidy.transaction_error().code() << ": "
                                  << tidy.transaction_error().message();
    EXPECT_EQ(tidy.new_revision(), k_transactions + 1);
    ASSERT_EQ(tidy.results_size(), 1);
    EXPECT_EQ(tidy.results(0).op_id(), "layout");
    EXPECT_EQ(tidy.results(0).status(), pb::OpResult::STATUS_OK);
    ASSERT_EQ(tidy.results(0).notes_size(), 1);
    const std::string& note = tidy.results(0).notes(0);
    EXPECT_TRUE(note.starts_with("laid out anew at once by the tidy rules: the root page, sheet ")) << note;
    EXPECT_NE(note.find("every part on them may have moved"), std::string::npos) << note;
    const std::map<std::string, std::string> tidied = Sheets(session);
    EXPECT_NE(tidied, before) << "the re-layout moved nothing on the beacon-like design's first transactions";

    const pb::ApplyResult undone = Undo(session, k_transactions);
    ASSERT_TRUE(undone.committed()) << undone.transaction_error().message();
    EXPECT_EQ(Sheets(session), before) << "one undo must give back the bytes of before";
    const pb::ApplyResult redone = Undo(session, k_transactions + 1);
    ASSERT_TRUE(redone.committed()) << redone.transaction_error().message();
    EXPECT_EQ(Sheets(session), tidied);

    const std::filesystem::path folder = s_engine->GetFolderConst() / "layout-replay";
    std::filesystem::create_directories(folder);
    const std::filesystem::path journal = folder / "session.journal";
    std::ofstream(journal, std::ios::binary) << Journal(session);
    ASSERT_EQ(ReplayInANewProcess(journal, folder / "copy", folder / "replay.out"), 0)
        << ReadBytes(folder / "replay.out");
    EXPECT_EQ(SheetsIn(folder / "copy"), tidied) << "the replay in a new process drew other bytes";
    Close(session);
}

TEST_F(SchematicLayoutApiTest, AnUnknownSheetIsRefusedWithTheSheetsInItsHintAndNothingChanged)
{
    const std::vector<std::string> lines = BeaconLines();
    const std::string session = OpenNew("unknown");
    ASSERT_TRUE(Apply(lines.front(), session).committed());
    const std::map<std::string, std::string> before = Sheets(session);
    const pb::ApplyResult refused = Layout(session, {"radio", "nope"});
    EXPECT_FALSE(refused.committed());
    EXPECT_EQ(refused.new_revision(), 1U);
    EXPECT_EQ(refused.transaction_error().code(), "UNKNOWN_SHEET");
    EXPECT_EQ(refused.transaction_error().message(), R"(the design has no sheet "nope")");
    EXPECT_NE(refused.transaction_error().hint().find(R"("/" (the root page), )"), std::string::npos)
        << refused.transaction_error().hint();
    EXPECT_NE(refused.transaction_error().hint().find(R"("radio")"), std::string::npos)
        << refused.transaction_error().hint();
    ASSERT_EQ(refused.results_size(), 1);
    EXPECT_EQ(refused.results(0).status(), pb::OpResult::STATUS_SKIPPED);
    EXPECT_EQ(Sheets(session), before);
    EXPECT_EQ(std::ranges::count(Journal(session), '\n'), 2); // the header and the one transaction
    Close(session);
}

// B873 item 2 and B870: the one place a page shrinks. A part wider than A3 grows the root page to A2
// (SchematicApiTest's), and a step never shrinks it, even with the part gone; the re-layout of the root page
// puts it back on A3 and says so: an INFO finding, type page_shrunk.
TEST_F(SchematicLayoutApiTest, APageTheReLayoutShrinksSaysSoInTheAnswer)
{
    const std::string session = OpenNew("shrink");
    const std::string text =
        "(symbol \"Odd:Wide\" (property \"Reference\" \"X\") (property \"Value\" \"Wide\")\n"
        "  (symbol \"Wide_1_1\"\n"
        "    (pin passive line (at -228.6 0 0) (length 2.54) (name \"A\") (number \"1\"))\n"
        "    (pin passive line (at 228.6 0 180) (length 2.54) (name \"B\") (number \"2\"))))\n";
    const Json wide{
        {"intent", "a wide part"},
        {"ops", Json::array({Json{{"op_id", "w"},
                                  {"add_symbol", Json{{"refdes_prefix", "X"}, {"symbol_text", text}}}}})}};
    ASSERT_TRUE(Apply(wide.dump(), session).committed());
    pb::ApplySchematicRequest remove;
    remove.mutable_schematic_transaction()->mutable_branch()->set_session_id(session);
    pb::SchOp* op = remove.mutable_schematic_transaction()->add_ops();
    op->set_op_id("x");
    op->mutable_remove_symbol()->mutable_symbol()->set_refdes("X1");
    pb::ApplySchematicResponse removed;
    {
        grpc::ClientContext context;
        ASSERT_TRUE(Stub().ApplySchematic(&context, remove, &removed).ok());
    }
    ASSERT_TRUE(removed.apply_result().committed()) << removed.apply_result().transaction_error().message();
    const pb::ApplyResult tidy = Layout(session, {"/"});
    ASSERT_TRUE(tidy.committed()) << tidy.transaction_error().message();
    std::vector<std::string> pages;
    for (const pb::Finding& finding : tidy.new_findings()) {
        if (finding.checker() == "schematic_layout") {
            EXPECT_EQ(finding.type(), "page_shrunk");
            EXPECT_EQ(finding.severity(), pb::Finding::SEVERITY_INFO);
            pages.push_back(finding.message());
        }
    }
    EXPECT_EQ(pages,
              std::vector<std::string>{"the root page shrank from A2 to A3: laid out again, it fits A3"});
    Close(session);
}

} // namespace
