// TransactionJson (M8b-T6): schematic transactions read from the worker's JSON lines, and reports written as
// one JSON line each.

#include "perfboard/schematic/TransactionJson.hpp"

#include <gtest/gtest.h>
#include <string>
#include <variant>

namespace perfboard::schematic {
namespace {

SchematicTransaction Read(const std::string& line)
{
    auto read = ReadTransactionJson(line);
    if (const auto* reason = std::get_if<std::string>(&read)) {
        ADD_FAILURE() << *reason;
        return {};
    }
    return std::get<SchematicTransaction>(std::move(read));
}

std::string ReasonOf(const std::string& line)
{
    auto read = ReadTransactionJson(line);
    const auto* reason = std::get_if<std::string>(&read);
    return reason == nullptr ? std::string("(read)") : *reason;
}

TEST(TransactionJsonTest, ReadsEveryOpKind)
{
    const SchematicTransaction transaction = Read(
        R"({"intent":"a beacon","branch":"main","expect_revision":3,"allow_partial":true,"ops":[)"
        R"({"op_id":"s","add_sheet":{"name":"radio"}},)"
        R"({"op_id":"r","rationale":"pull-up","sources":[{"kind":"datasheet","title":"T","locator":"p.1","quote":"q"}],)"
        R"("add_symbol":{"refdes_prefix":"R","symbol_lib_id":"Device:R","sheet":"radio","fields":{"Value":"10k"}}},)"
        R"({"op_id":"f","set_fields":{"symbol":"@r","fields":{"MPN":"X1"}}},)"
        R"({"op_id":"c","connect":{"net":"GND","pins":[{"ref":"@r","pin":"2"}]}},)"
        R"({"op_id":"d","disconnect":{"pins":[{"ref":"R1","pin":"1"}]}},)"
        R"({"op_id":"n","name_net":{"old_name":"A","new_name":"B"}},)"
        R"({"op_id":"m","mark_no_connect":{"pin":{"ref":"U1","pin":"3"}}},)"
        R"({"op_id":"x","remove_symbol":{"symbol":"R9"}},)"
        R"({"op_id":"b","add_block":{"block_id":"ldo"}},)"
        R"({"op_id":"t","add_sch_test_point":{"net":"GND"}}]})");
    EXPECT_EQ(transaction.intent, "a beacon");
    EXPECT_EQ(transaction.branchId, "main");
    EXPECT_EQ(transaction.expectRevision, 3U);
    EXPECT_TRUE(transaction.isPartialAllowed);
    ASSERT_EQ(transaction.ops.size(), 10U);
    EXPECT_EQ(std::get<AddSheet>(transaction.ops[0].kind), (AddSheet{"radio", ""}));
    const auto& add = std::get<AddSymbol>(transaction.ops[1].kind);
    EXPECT_EQ(add.refdesPrefix, "R");
    EXPECT_EQ(add.symbolLibId, "Device:R");
    EXPECT_EQ(add.sheet, "radio");
    EXPECT_EQ(add.fields.at("Value"), "10k");
    EXPECT_EQ(transaction.ops[1].rationale, "pull-up");
    ASSERT_EQ(transaction.ops[1].sources.size(), 1U);
    EXPECT_EQ(transaction.ops[1].sources[0].locator, "p.1");
    EXPECT_EQ(std::get<SetFields>(transaction.ops[2].kind).symbol, "@r");
    EXPECT_EQ(std::get<Connect>(transaction.ops[3].kind), (Connect{{{"@r", "2"}}, "GND"}));
    EXPECT_EQ(std::get<Disconnect>(transaction.ops[4].kind).pins, (std::vector<PinRef>{{"R1", "1"}}));
    EXPECT_EQ(std::get<NameNet>(transaction.ops[5].kind), (NameNet{"A", "B"}));
    EXPECT_EQ(std::get<MarkNoConnect>(transaction.ops[6].kind).pin, (PinRef{"U1", "3"}));
    EXPECT_EQ(std::get<RemoveSymbol>(transaction.ops[7].kind).symbol, "R9");
    EXPECT_EQ(std::get<AddBlock>(transaction.ops[8].kind).blockId, "ldo");
    EXPECT_EQ(std::get<AddSchTestPoint>(transaction.ops[9].kind).net, "GND");
}

TEST(TransactionJsonTest, RefusesWhatItDoesNotKnowWithAReason)
{
    EXPECT_NE(ReasonOf("not json").find("not JSON"), std::string::npos);
    EXPECT_NE(ReasonOf("[]").find("not a JSON object"), std::string::npos);
    EXPECT_NE(ReasonOf(R"({"intent":"x"})").find("no \"ops\""), std::string::npos);
    EXPECT_NE(ReasonOf(R"({"ops":[],"dry":true})").find("unknown key \"dry\""), std::string::npos);
    EXPECT_NE(ReasonOf(R"({"ops":[{"op_id":"a"}]})").find("no op kind"), std::string::npos);
    EXPECT_NE(ReasonOf(R"({"ops":[{"op_id":"a","remove_symbol":{"symbol":"R1"},"name_net":{}}]})")
                  .find("two kinds"),
              std::string::npos);
    EXPECT_NE(
        ReasonOf(R"({"ops":[{"op_id":"a","connect":{"net":"GND","pins":[{"ref":"R1"}]}}]})").find("\"pin\""),
        std::string::npos);
    EXPECT_NE(ReasonOf(R"({"ops":[{"op_id":"a","connect":{"net":3,"pins":[]}}]})").find("not a string"),
              std::string::npos);
    EXPECT_NE(ReasonOf(R"({"ops":[{"op_id":"a","add_symbol":{"refdes_prefix":"R","colour":"red"}}]})")
                  .find("unknown key \"colour\""),
              std::string::npos);
    EXPECT_NE(ReasonOf(R"({"expect_revision":-1,"ops":[]})").find("expect_revision"), std::string::npos);
    EXPECT_NE(ReasonOf(R"({"ops":[],"intent":"a","intent":"b"})").find(R"(the key "intent" is given twice)"),
              std::string::npos);
    EXPECT_NE(ReasonOf(R"({"ops":[{"op_id":"a","connect":{"net":"A","net":"B","pins":[]}}]})").find("twice"),
              std::string::npos);
    EXPECT_NE(
        ReasonOf(R"({"ops":[{"op_id":"a","add_block":{"params":{"r":3}}}]})").find(R"(params "r" is not)"),
        std::string::npos);
    EXPECT_EQ(ReasonOf(R"({"ops":[],"intent":"x","a":{"intent":"y"}})").find("twice"), std::string::npos);
    EXPECT_EQ(ReasonOf(R"({"ops":[]})"), "(read)"); // no ops is the planner's NO_OPS, not a reading error
}

TEST(TransactionJsonTest, WritesAReportAsOneSortedLine)
{
    TransactionReport report;
    report.isAccepted = false;
    report.revision = 4;
    report.results.push_back(
        SchOpResult{"r", SchOpResult::Status::k_Skipped, std::nullopt, "R2", {"a note"}, {}});
    report.refusal = SchErrorInfo{std::string(k_proofFailedCode), "the drawing differs", "report it"};
    NetlistFinding finding;
    finding.kind = NetlistFindingKind::k_SplitNet;
    finding.intended.push_back(NetPart{"SIG", {{"R1", "2"}, {"R2", "1"}}});
    finding.pins = {{"R1", "2"}, {"R2", "1"}};
    report.findings.push_back(finding);
    report.pwrFlags.push_back(PwrFlagNote{"+5V", {"J1", "1"}, "#FLG01", "fed through J1.1"});
    const std::string line = ToJsonLine(2, report);
    EXPECT_EQ(line.find('\n'), std::string::npos);
    EXPECT_EQ(line.rfind(R"({"accepted":false,"findings":[{"kind":"split_net","text":")", 0), 0U) << line;
    EXPECT_NE(line.find(R"("ops":[{"notes":["a note"],"op_id":"r","reference":"R2","status":"skipped"}])"),
              std::string::npos)
        << line;
    EXPECT_NE(
        line.find(
            R"("pwr_flags":[{"net":"+5V","pin":"J1.1","reference":"#FLG01","why":"fed through J1.1"}])"),
        std::string::npos)
        << line;
    EXPECT_NE(
        line.find(R"("refusal":{"code":"PROOF_FAILED","hint":"report it","message":"the drawing differs"})"),
        std::string::npos)
        << line;
    EXPECT_NE(line.find(R"("revision":4,"transaction":2})"), std::string::npos) << line;
}

// Q103 a: a sheet drawn on a page bigger than A3 is said in the report line; with none, the key is not there
// (an old report's line is as before).
TEST(TransactionJsonTest, AReportSaysWhichSheetsGrewToABiggerPage)
{
    TransactionReport report;
    report.isAccepted = true;
    report.revision = 1;
    EXPECT_EQ(ToJsonLine(1, report).find("page_notes"), std::string::npos);
    // B904: each note's kind beside its sentence.
    report.pageNotes = {
        {PageNoteKind::k_Grown, "sheet power is drawn on A2: it did not fit A3"},
        {PageNoteKind::k_Shrunk, "the root page shrank from A2 to A3: laid out again, it fits A3"}};
    EXPECT_NE(
        ToJsonLine(1, report).find(
            R"("page_notes":[{"kind":"grown","text":"sheet power is drawn on A2: it did not fit A3"},)"
            R"({"kind":"shrunk","text":"the root page shrank from A2 to A3: laid out again, it fits A3"}])"),
        std::string::npos)
        << ToJsonLine(1, report);
}

// M8b2-T8: a re-layout request, its sheets as given (each name once is the op's rule, not the reader's); no
// sheets, or none given, is every page; a request in any other form is refused with its reason.
TEST(TransactionJsonTest, ReadsALayoutRequest)
{
    auto layout = ReadRequestJson(R"({"layout":{"sheets":["/","power","power"]}})");
    ASSERT_TRUE(std::holds_alternative<SchematicRequest>(layout));
    EXPECT_EQ(std::get<SchematicRequest>(layout), SchematicRequest(LayoutRequest{{"/", "power", "power"}}));
    auto every = ReadRequestJson(R"({"layout":{}})");
    ASSERT_TRUE(std::holds_alternative<SchematicRequest>(every));
    EXPECT_EQ(std::get<SchematicRequest>(every), SchematicRequest(LayoutRequest{}));
    const auto reason = [](const std::string& line) {
        auto read = ReadRequestJson(line);
        const auto* text = std::get_if<std::string>(&read);
        return text == nullptr ? std::string("(read)") : *text;
    };
    EXPECT_EQ(reason(R"({"layout":{"sheets":"power"}})"),
              R"(the layout request's "sheets" is not a list of sheet names)");
    EXPECT_EQ(reason(R"({"layout":{"sheets":[1]}})"),
              R"(the layout request's "sheets" is not a list of sheet names)");
    EXPECT_NE(reason(R"({"layout":{"sheet":["/"]}})").find(R"(unknown key "sheet")"), std::string::npos)
        << reason(R"({"layout":{"sheet":["/"]}})");
    EXPECT_NE(reason(R"({"layout":{},"ops":[]})").find(R"(unknown key "ops")"), std::string::npos)
        << reason(R"({"layout":{},"ops":[]})");
}

// M8b-T7: `run`'s request lines are transactions or undos.
TEST(TransactionJsonTest, ReadsARequestAsATransactionOrAnUndo)
{
    auto undo = ReadRequestJson(R"({"undo_to":3})");
    ASSERT_TRUE(std::holds_alternative<SchematicRequest>(undo));
    EXPECT_EQ(std::get<SchematicRequest>(undo), SchematicRequest(UndoToRequest{3}));
    auto transaction = ReadRequestJson(R"({"intent":"x","ops":[]})");
    ASSERT_TRUE(std::holds_alternative<SchematicRequest>(transaction));
    EXPECT_TRUE(std::holds_alternative<SchematicTransaction>(std::get<SchematicRequest>(transaction)));
    const auto reason = [](const std::string& line) {
        auto read = ReadRequestJson(line);
        const auto* text = std::get_if<std::string>(&read);
        return text == nullptr ? std::string("(read)") : *text;
    };
    EXPECT_EQ(reason(R"({"undo_to":-1})"),
              R"(the undo request's "undo_to" is not a whole number of 0 or more)");
    EXPECT_EQ(reason(R"({"undo_to":"2"})"),
              R"(the undo request's "undo_to" is not a whole number of 0 or more)");
    EXPECT_EQ(reason(R"({"undo_to":2,"ops":[]})"), R"(the undo request has an unknown key "ops")");
    EXPECT_EQ(reason(R"({"undo_to":2,"undo_to":3})"), R"(the key "undo_to" is given twice in one object)");
    EXPECT_EQ(reason("[1]"), "the transaction is not a JSON object");
}

TEST(TransactionJsonTest, WritesAnUndoReportAsOneSortedLine)
{
    const UndoReport done{true, 2, 6, std::nullopt};
    EXPECT_EQ(ToJsonLine(7, done), R"({"done":true,"request":7,"revision":6,"undo_to":2})");
    const UndoReport refused{false, 9, 5, SchErrorInfo{"UNKNOWN_REVISION", "no 9", "lower"}};
    EXPECT_EQ(ToJsonLine(1, refused), R"({"done":false,"refusal":{"code":"UNKNOWN_REVISION","hint":"lower",)"
                                      R"("message":"no 9"},"request":1,"revision":5,"undo_to":9})");
}

} // namespace
} // namespace perfboard::schematic
