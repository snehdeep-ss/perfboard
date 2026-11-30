// SchematicMapping (M8b-T8): the proto ↔ the schematic worker's JSON forms. The worker's side of each form is
// made here by the worker's own KiCad-free writers and readers (perfboard_schematic), so a form that drifts
// on either side fails here, not only in the end-to-end tests.

#include "perfboard/api/SchematicMapping.hpp"

#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/kernel/SchematicWorker.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/schematic/ErcJson.hpp"
#include "perfboard/schematic/PipeProtocol.hpp"
#include "perfboard/schematic/SheetView.hpp"
#include "perfboard/schematic/TransactionJson.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::api {
namespace {

namespace pb = engine::v2;

pb::SchOp* AddOp(pb::SchematicTransaction& transaction, const std::string& opId)
{
    pb::SchOp* op = transaction.add_ops();
    op->set_op_id(opId);
    return op;
}

// One transaction with every op kind the worker builds.
pb::SchematicTransaction EveryOp()
{
    pb::SchematicTransaction transaction;
    transaction.mutable_branch()->set_session_id("s");
    transaction.set_expect_revision(0);
    transaction.set_intent("a regulator");
    pb::SchOp* sheet = AddOp(transaction, "sheet");
    sheet->mutable_add_sheet()->set_name("power");
    pb::SchOp* symbol = AddOp(transaction, "u");
    symbol->set_rationale("the LDO");
    pb::Source* source = symbol->add_sources();
    source->set_kind("datasheet");
    source->set_locator("p.3");
    symbol->mutable_add_symbol()->set_refdes_prefix("U");
    symbol->mutable_add_symbol()->set_symbol_text("(symbol \"Reg:LDO\")");
    symbol->mutable_add_symbol()->set_sheet("power");
    (*symbol->mutable_add_symbol()->mutable_fields())["Value"] = "LDO";
    pb::SchOp* fields = AddOp(transaction, "f");
    fields->mutable_set_fields()->mutable_symbol()->set_refdes("@u");
    (*fields->mutable_set_fields()->mutable_fields())["MPN"] = "X1";
    pb::SchOp* connect = AddOp(transaction, "c");
    connect->mutable_connect()->set_net("GND");
    pb::PinRef* pin = connect->mutable_connect()->add_pins();
    pin->set_refdes("@u");
    pin->set_pin("2");
    AddOp(transaction, "d")->mutable_disconnect()->add_pins()->set_refdes("R1");
    pb::SchOp* rename = AddOp(transaction, "n");
    rename->mutable_name_net()->set_old_name("A");
    rename->mutable_name_net()->set_new_name("B");
    AddOp(transaction, "m")->mutable_mark_no_connect()->mutable_pin()->set_refdes("R1");
    AddOp(transaction, "r")->mutable_remove_symbol()->mutable_symbol()->set_refdes("R9");
    return transaction;
}

TEST(SchematicMappingTest, ATransactionIsOneTheWorkersReaderTakes)
{
    auto converted = ToWorkerTransaction(EveryOp());
    ASSERT_TRUE(std::holds_alternative<std::string>(converted))
        << std::get<kernel::ErrorInfo>(converted).message;
    auto read = schematic::ReadTransactionJson(std::get<std::string>(converted));
    ASSERT_TRUE(std::holds_alternative<schematic::SchematicTransaction>(read)) << std::get<std::string>(read);
    const auto& transaction = std::get<schematic::SchematicTransaction>(read);
    EXPECT_EQ(transaction.intent, "a regulator");
    EXPECT_EQ(transaction.expectRevision, 0U);
    ASSERT_EQ(transaction.ops.size(), 8U);
    const auto& symbol = std::get<schematic::AddSymbol>(transaction.ops[1].kind);
    EXPECT_EQ(symbol.symbolText, "(symbol \"Reg:LDO\")");
    EXPECT_EQ(symbol.sheet, "power");
    EXPECT_EQ(symbol.fields.at("Value"), "LDO");
    EXPECT_EQ(transaction.ops[1].rationale, "the LDO");
    EXPECT_EQ(transaction.ops[1].sources.at(0).locator, "p.3");
    EXPECT_EQ(std::get<schematic::SetFields>(transaction.ops[2].kind).symbol, "@u");
    EXPECT_EQ(std::get<schematic::Connect>(transaction.ops[3].kind).pins.at(0),
              (schematic::PinRef{"@u", "2"}));
    EXPECT_EQ(std::get<schematic::RemoveSymbol>(transaction.ops[7].kind).symbol, "R9");
}

TEST(SchematicMappingTest, WhatTheWorkerCantTakeIsRefusedWithACode)
{
    pb::SchematicTransaction dryRun = EveryOp();
    dryRun.set_dry_run(true);
    EXPECT_EQ(std::get<kernel::ErrorInfo>(ToWorkerTransaction(dryRun)).code, error_code::k_unsupportedField);
    pb::SchematicTransaction erc = EveryOp();
    erc.set_run_erc(true);
    EXPECT_EQ(std::get<kernel::ErrorInfo>(ToWorkerTransaction(erc)).code, error_code::k_unsupportedField);
    pb::SchematicTransaction noKind;
    AddOp(noKind, "x");
    EXPECT_EQ(std::get<kernel::ErrorInfo>(ToWorkerTransaction(noKind)).code, error_code::k_emptyOpKind);
    pb::SchematicTransaction byUuid;
    AddOp(byUuid, "x")->mutable_remove_symbol()->mutable_symbol()->set_uuid("1234");
    const auto refused = std::get<kernel::ErrorInfo>(ToWorkerTransaction(byUuid));
    EXPECT_EQ(refused.code, kernel::error_code::k_refKindNotAllowed);
    EXPECT_FALSE(refused.hint.empty());
}

TEST(SchematicMappingTest, AReportBecomesAnApplyResult)
{
    schematic::TransactionReport report;
    report.isAccepted = false;
    report.revision = 3;
    schematic::SchOpResult added;
    added.opId = "r";
    added.reference = "R4";
    added.notes = {"a note"};
    report.results.push_back(added);
    schematic::SchOpResult rejected;
    rejected.opId = "c";
    rejected.status = schematic::SchOpResult::Status::k_Rejected;
    rejected.error = schematic::SchErrorInfo{"UNKNOWN_PIN", "no pin 9", "use a pin the symbol has"};
    report.results.push_back(rejected);
    report.refusal = rejected.error;
    report.pwrFlags.push_back(schematic::PwrFlagNote{"+5V", {"J1", "1"}, "#FLG01", "fed by a connector"});
    const pb::ApplyResult result = ToApplyResult(schematic::ToJsonLine(1, report), "s");
    EXPECT_EQ(result.branch().session_id(), "s");
    EXPECT_EQ(result.new_revision(), 3U);
    EXPECT_FALSE(result.committed());
    ASSERT_EQ(result.results_size(), 2);
    EXPECT_EQ(result.results(0).status(), pb::OpResult::STATUS_OK);
    EXPECT_EQ(result.results(0).reference(), "R4");
    EXPECT_EQ(result.results(0).notes(0), "a note");
    EXPECT_EQ(result.results(1).status(), pb::OpResult::STATUS_REJECTED);
    EXPECT_EQ(result.results(1).error().code(), "UNKNOWN_PIN");
    EXPECT_EQ(result.transaction_error().hint(), "use a pin the symbol has");
    ASSERT_EQ(result.pwr_flags_size(), 1);
    EXPECT_EQ(result.pwr_flags(0).pin().refdes(), "J1");
    EXPECT_EQ(result.pwr_flags(0).pin().pin(), "1");
    EXPECT_EQ(result.pwr_flags(0).reference(), "#FLG01");
    EXPECT_EQ(result.new_findings_size(), 0); // no page grew: no finding

    // Q103 a: a sheet on a bigger page is an INFO finding with the sentence.
    report.pageNotes = {{schematic::PageNoteKind::k_Grown, "sheet power is drawn on A2: it did not fit A3"}};
    const pb::ApplyResult grown = ToApplyResult(schematic::ToJsonLine(1, report), "s");
    ASSERT_EQ(grown.new_findings_size(), 1);
    EXPECT_EQ(grown.new_findings(0).checker(), "schematic_layout");
    EXPECT_EQ(grown.new_findings(0).type(), "page_grown");
    EXPECT_EQ(grown.new_findings(0).severity(), pb::Finding::SEVERITY_INFO);
    EXPECT_EQ(grown.new_findings(0).message(), "sheet power is drawn on A2: it did not fit A3");

    const pb::ApplyResult undo = ToUndoResult(
        schematic::ToJsonLine(
            2, schematic::UndoReport{false, 9, 3, schematic::SchErrorInfo{"UNKNOWN_REVISION", "m", "h"}}),
        "s");
    EXPECT_FALSE(undo.committed());
    EXPECT_EQ(undo.new_revision(), 3U);
    EXPECT_EQ(undo.transaction_error().code(), "UNKNOWN_REVISION");
}

// B904: a page note's type comes from its kind, never from its words: a sheet whose name holds " shrank from
// " that grows is page_grown, and a shrunk one page_shrunk whatever it says (and, since M8b2-T8c, a part's
// side drawn again labels_redrawn). A kind this engine does not know is refused.
TEST(SchematicMappingTest, APageNotesTypeComesFromItsKindNotItsWords)
{
    schematic::TransactionReport report;
    report.isAccepted = true;
    report.revision = 2;
    report.pageNotes = {
        {schematic::PageNoteKind::k_Grown,
         "sheet a shrank from b grew from A3 to A2: laid out again, it did not fit A3"},
        {schematic::PageNoteKind::k_Shrunk, "the root page grew smaller"},
        {schematic::PageNoteKind::k_LabelsRedrawn, "the page grew from A3 to A2"},
    };
    const pb::ApplyResult result = ToApplyResult(schematic::ToJsonLine(1, report), "s");
    ASSERT_EQ(result.new_findings_size(), 3);
    EXPECT_EQ(result.new_findings(0).type(), "page_grown");
    EXPECT_EQ(result.new_findings(0).message(),
              "sheet a shrank from b grew from A3 to A2: laid out again, it did not fit A3");
    EXPECT_EQ(result.new_findings(1).type(), "page_shrunk");
    // M8b2-T8c: a part's side whose labels the step drew again (T2.11 rule 5c), whatever its words say.
    EXPECT_EQ(result.new_findings(2).type(), "labels_redrawn");
    EXPECT_EQ(result.new_findings(2).checker(), "schematic_layout");
    EXPECT_EQ(result.new_findings(2).severity(), pb::Finding::SEVERITY_INFO);

    const std::string unknownKind =
        R"({"accepted":true,"ops":[],"page_notes":[{"kind":"turned","text":"t"}],)"
        R"("revision":2,"transaction":1})";
    EXPECT_THROW(static_cast<void>(ToApplyResult(unknownKind, "s")), std::exception);
    const std::string noKind =
        R"({"accepted":true,"ops":[],"page_notes":[{"text":"t"}],"revision":2,"transaction":1})";
    EXPECT_THROW(static_cast<void>(ToApplyResult(noKind, "s")), std::exception);
    const std::string bareSentence =
        R"({"accepted":true,"ops":[],"page_notes":["t"],"revision":2,"transaction":1})";
    EXPECT_THROW(static_cast<void>(ToApplyResult(bareSentence, "s")), std::exception);
}

TEST(SchematicMappingTest, AnErcReportBecomesACheckReport)
{
    schematic::ErcFinding open;
    open.type = "pin_not_connected";
    open.severity = schematic::ErcSeverity::k_Error;
    open.message = "Pin not connected";
    open.sheetPath = "/";
    open.xNm = 1'270'000;
    schematic::ErcItem pin;
    pin.kind = schematic::ErcItemKind::k_Pin;
    pin.ref = "R1";
    pin.pin = "2";
    open.items.push_back(pin);
    schematic::ErcFinding label = open;
    label.type = "label_dangling";
    label.severity = schematic::ErcSeverity::k_Warning;
    label.items = {
        schematic::ErcItem{schematic::ErcItemKind::k_Label, "", "", "SIG", "", 0, 0, "Label", "u-1"}};
    schematic::ErcFinding excluded = open;
    excluded.isExcluded = true;
    excluded.exclusionComment = "on purpose";
    const schematic::ErcReport erc =
        schematic::MakeErcReport({open, label, excluded}, {"lib_symbol_mismatch"},
                                 {{"footprint_link_issues", "needs the footprints", "needs_footprints"}});
    const pb::CheckReport report = ToCheckReport(schematic::ToErcJsonLine(erc));
    EXPECT_EQ(report.errors(), 1);
    EXPECT_EQ(report.warnings(), 1);
    ASSERT_EQ(report.findings_size(), 2);
    const pb::Finding& first = report.findings(0);
    EXPECT_EQ(first.checker(), "erc");
    EXPECT_EQ(first.layer(), -1);
    EXPECT_EQ(first.sheet_path(), "/");
    ASSERT_EQ(first.sch_items_size(), 1);
    const auto labelFinding = std::ranges::find(report.findings(), "label_dangling", &pb::Finding::type);
    ASSERT_NE(labelFinding, report.findings().end());
    EXPECT_EQ(labelFinding->items(0).uuid(), "u-1"); // a label: by its ID
    EXPECT_EQ(report.excluded_findings(0).exclusion_comment(), "on purpose");
    EXPECT_EQ(report.excluded_counts(0).errors(), 1);
    EXPECT_EQ(report.board_disabled_rules(0), "lib_symbol_mismatch");
    EXPECT_EQ(report.engine_skipped_rules(0), "footprint_link_issues");
    EXPECT_EQ(report.types_not_checked(0).reason(), pb::NOT_CHECKED_REASON_NEEDS_FOOTPRINTS);
    EXPECT_EQ(report.types_not_checked(0).why(), "needs the footprints");
    EXPECT_EQ(report.disabled_rules_size(), 2);
    // A reason key this engine doesn't know: an answer it can't read (the session is then lost).
    const schematic::ErcReport unknownKey =
        schematic::MakeErcReport({}, {}, {{"footprint_link_issues", "why", "needs_a_new_thing"}});
    EXPECT_THROW(static_cast<void>(ToCheckReport(schematic::ToErcJsonLine(unknownKey))), std::exception);
}

TEST(SchematicMappingTest, SheetPictureFilesAndJournalAnswersAreTakenOver)
{
    const schematic::SheetView view = schematic::MakeSheetView(schematic::Design{}, "/", {"/"},
                                                               {schematic::SheetLabel{"global", "A", 1, 2}});
    const SheetAnswer sheet = ToSheetAnswer(schematic::ToSheetResultJson(view, 200));
    EXPECT_EQ(sheet.itemsJson, schematic::ToSheetJson(view, 200)); // the worker's bytes, key order kept
    EXPECT_EQ(sheet.summary, schematic::SheetSummary(view, 200));

    schematic::RenderedSheet picture;
    picture.sheetPath = "/power/";
    picture.bytes = std::string("\x89PNG\r\n\x1a\n", 8);
    picture.widthPx = 1600;
    picture.heightPx = 1131;
    picture.dpi = 137;
    picture.pageWidthNm = 297'000'000;
    picture.pageHeightNm = 210'000'000;
    const pb::RenderResponse rendered = ToRenderResponse(schematic::ToRenderResultJson(picture));
    EXPECT_EQ(rendered.image(), picture.bytes);
    EXPECT_EQ(rendered.width_px(), 1600);
    EXPECT_EQ(rendered.region().max().x_nm(), 297'000'000);
    EXPECT_EQ(rendered.summary(), "PNG 1600 x 1131 px, 137 dpi, schematic sheet /power/, the whole page");

    const std::string saved = schematic::ToSavedFilesJson(
        {{"perfboard.kicad_sch", "root"}, {"perfboard.kicad_pro", "{}"}, {"power.kicad_sch", "p"}},
        {"a note"});
    std::vector<std::string> warnings;
    const auto files = ToExportFiles(saved, "beacon", true, warnings);
    EXPECT_EQ(files.at("beacon.kicad_sch"), "root");
    EXPECT_EQ(files.at("beacon.kicad_pro"), "{}");
    EXPECT_EQ(files.at("power.kicad_sch"), "p");
    EXPECT_EQ(warnings, (std::vector<std::string>{"a note"}));
    warnings.clear();
    const auto kept = ToExportFiles(saved, "power", true, warnings);
    EXPECT_TRUE(kept.contains("perfboard.kicad_sch")); // a sheet has the name: the files keep theirs
    EXPECT_EQ(warnings.size(), 2U);
    warnings.clear();
    EXPECT_TRUE(
        ToExportFiles(saved, "beacon", false, warnings).contains("perfboard.kicad_sch")); // opened: as is

    EXPECT_EQ(ToJournalText(schematic::ToJournalResultJson("h\ne\n", 1)), "h\ne\n");
    EXPECT_EQ(ToOpenedSchematic(schematic::ToOpenResultJson(0, true, "/x")).isReadOnly, true);
}

// M8b3-T6: the copy for an older KiCad, out of save_copy's answer into Export's KicadDowngrade, its files
// renamed as the newest ones.
TEST(SchematicMappingTest, TheCopyForAnOlderKicad)
{
    EXPECT_EQ(SaveCopyParams("", false), "{}");
    EXPECT_EQ(SaveCopyParams("10.0", true), R"({"accept_loss":true,"kicad_target":"10.0"})");

    schematic::SchDowngrade downgrade;
    downgrade.target = "KiCad 10.0";
    downgrade.fileVersion = 20260306;
    downgrade.outcome = schematic::SchDowngradeOutcome::k_Written;
    downgrade.files = {
        {"perfboard.kicad_sch", "root"}, {"perfboard.kicad_pro", "{}"}, {"sub/power.kicad_sch", "p"}};
    downgrade.changes.push_back({schematic::SchDowngradeKind::k_Approximate, "Text boxes", "as text", 3});
    const std::string saved = schematic::ToSavedFilesJson(
        {{"perfboard.kicad_sch", "newest"}, {"perfboard.kicad_pro", "{}"}}, {}, downgrade);
    const std::optional<pb::KicadDowngrade> found = ToKicadDowngrade(saved, "beacon", true);
    ASSERT_TRUE(found.has_value());
    const pb::KicadDowngrade out = found.value_or(pb::KicadDowngrade{});
    EXPECT_EQ(out.target(), "KiCad 10.0");
    EXPECT_EQ(out.file_version(), 20260306);
    EXPECT_EQ(out.outcome(), pb::KicadDowngrade::OUTCOME_WRITTEN);
    EXPECT_EQ(out.files().at("beacon.kicad_sch"), "root");
    EXPECT_EQ(out.files().at("beacon.kicad_pro"), "{}");
    EXPECT_EQ(out.files().at("sub/power.kicad_sch"), "p");
    ASSERT_EQ(out.changes_size(), 1);
    EXPECT_EQ(out.changes(0).kind(), pb::DowngradeChange::KIND_APPROXIMATE);
    EXPECT_EQ(out.changes(0).feature(), "Text boxes");
    EXPECT_EQ(out.changes(0).count(), 3);
    EXPECT_TRUE(out.reason().empty());

    downgrade.outcome = schematic::SchDowngradeOutcome::k_RefusedNoRule;
    downgrade.files.clear();
    downgrade.reason = "Cannot export: the result still uses 'x'";
    const auto refusal = ToKicadDowngrade(schematic::ToSavedFilesJson({}, {}, downgrade), "beacon", true);
    ASSERT_TRUE(refusal.has_value());
    const pb::KicadDowngrade refused = refusal.value_or(pb::KicadDowngrade{});
    EXPECT_EQ(refused.outcome(), pb::KicadDowngrade::OUTCOME_REFUSED_NO_RULE);
    EXPECT_TRUE(refused.files().empty());
    EXPECT_EQ(refused.reason(), downgrade.reason);

    EXPECT_FALSE(ToKicadDowngrade(schematic::ToSavedFilesJson({}, {}), "beacon", true).has_value());
}

// A named new schematic: the project file names its renamed root sheet and itself, so a released KiCad (which
// does not mend a root sheet it can't find) opens the copy; the rest of the text is KiCad's, byte for byte.
TEST(SchematicMappingTest, ARenamedProjectFileNamesItsRenamedRootSheet)
{
    const std::string project =
        "{\n  \"meta\": {\n    \"filename\": \"perfboard.kicad_pro\",\n    \"version\": 3\n  },\n"
        "  \"schematic\": {\n    \"top_level_sheets\": [\n      {\n        \"filename\": "
        "\"perfboard.kicad_sch\",\n        \"name\": \"perfboard\",\n        \"uuid\": \"u\"\n"
        "      }\n    ],\n    \"z\": 0.15\n  },\n  \"text_variables\": {}\n}\n";
    std::string expected = project;
    for (const auto& [from, to] :
         {std::pair<std::string, std::string>{"\"perfboard.kicad_pro\"", "\"beacon.kicad_pro\""},
          {"\"perfboard.kicad_sch\"", "\"beacon.kicad_sch\""}}) {
        expected.replace(expected.find(from), from.size(), to);
    }
    const std::map<std::string, std::string> newest{{"perfboard.kicad_sch", "root"},
                                                    {"perfboard.kicad_pro", project}};
    std::vector<std::string> warnings;
    EXPECT_EQ(ToExportFiles(schematic::ToSavedFilesJson(newest, {}), "beacon", true, warnings)
                  .at("beacon.kicad_pro"),
              expected);
    EXPECT_EQ(ToExportFiles(schematic::ToSavedFilesJson(newest, {}), "beacon", false, warnings)
                  .at("perfboard.kicad_pro"),
              project); // an opened project's files keep their names, and so does its project file
    schematic::SchDowngrade downgrade;
    downgrade.target = "KiCad 10.0";
    downgrade.outcome = schematic::SchDowngradeOutcome::k_Written;
    downgrade.files = newest;
    const auto written = ToKicadDowngrade(schematic::ToSavedFilesJson(newest, {}, downgrade), "beacon", true)
                             .value_or(pb::KicadDowngrade{});
    ASSERT_TRUE(written.files().contains("beacon.kicad_pro"));
    EXPECT_EQ(written.files().at("beacon.kicad_pro"), expected);
}

TEST(SchematicMappingTest, NamesAndStatuses)
{
    EXPECT_FALSE(CheckSchematicName("").has_value());
    EXPECT_FALSE(CheckSchematicName("beacon-1.2_a").has_value());
    EXPECT_EQ(CheckSchematicName("../x").value_or(kernel::ErrorInfo{}).code, error_code::k_badSchematicName);
    EXPECT_TRUE(CheckSchematicName(".hidden").has_value());
    EXPECT_TRUE(CheckSchematicName(std::string(65, 'a')).has_value());
    EXPECT_EQ(StatusOfWorkerError(kernel::error_code::k_workerDied), grpc::StatusCode::FAILED_PRECONDITION);
    EXPECT_EQ(StatusOfWorkerError(kernel::error_code::k_workerTimeout), grpc::StatusCode::DEADLINE_EXCEEDED);
    EXPECT_EQ(StatusOfWorkerError(error_code::k_unknownSheet), grpc::StatusCode::NOT_FOUND);
    EXPECT_EQ(StatusOfWorkerError("BAD_RENDER"), grpc::StatusCode::INVALID_ARGUMENT);
    EXPECT_THROW(static_cast<void>(ToApplyResult("not json", "s")), std::exception);
}

} // namespace
} // namespace perfboard::api
