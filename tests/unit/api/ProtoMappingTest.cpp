// api::ProtoMapping (M3-T4): one test per rule, the result mapping, and the promise M2 made: protobuf's JSON
// parser + ProtoMapping and the command line's JsonCodec turn every request line of every request file into
// the same kernel request. Links no KiCad.

#include "perfboard/api/ProtoMapping.hpp"

#include "perfboard/kernel/JsonCodec.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <google/protobuf/util/json_util.h>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::api::ToKernel;
using perfboard::api::ToProto;
using perfboard::api::UndoCall;
namespace code = perfboard::api::error_code;
namespace kernel = perfboard::kernel;

pb::Op FlipOp(const std::string& refdes)
{
    pb::Op op;
    op.set_op_id("a");
    op.mutable_flip()->mutable_item()->set_refdes(refdes);
    return op;
}

std::string ErrorCodeOf(const pb::Transaction& transaction)
{
    const auto result = ToKernel(transaction);
    const auto* error = std::get_if<kernel::ErrorInfo>(&result);
    return error == nullptr ? std::string("no error") : error->code;
}

kernel::Transaction Converted(const pb::Transaction& transaction)
{
    auto result = ToKernel(transaction);
    EXPECT_TRUE(std::holds_alternative<kernel::Transaction>(result));
    return std::holds_alternative<kernel::Transaction>(result)
               ? std::get<kernel::Transaction>(std::move(result))
               : kernel::Transaction{};
}

// ── The rules ──

TEST(ProtoMappingTest, AnUndefinedSideNumberIsBadEnum)
{
    pb::Transaction transaction;
    pb::Op* op = transaction.add_ops();
    op->set_op_id("a");
    op->mutable_place_at()->mutable_item()->set_refdes("R1");
    op->mutable_place_at()->set_side(static_cast<pb::Side>(7)); // proto3 keeps unknown enum numbers
    EXPECT_EQ(ErrorCodeOf(transaction), code::k_badEnum);
}

TEST(ProtoMappingTest, AnOpWithNoKindIsEmptyOpKind)
{
    pb::Transaction transaction;
    transaction.add_ops()->set_op_id("a");
    EXPECT_EQ(ErrorCodeOf(transaction), code::k_emptyOpKind);
}

TEST(ProtoMappingTest, AnItemRefWithNoKindIsEmptyRef)
{
    pb::Transaction transaction;
    pb::Op* op = transaction.add_ops();
    op->set_op_id("a");
    op->mutable_rotate()->set_rotation_ddeg(900); // item left empty
    EXPECT_EQ(ErrorCodeOf(transaction), code::k_emptyRef);
}

TEST(ProtoMappingTest, AnOpKindM3DoesNotDoBecomesUnsupportedOp)
{
    pb::Transaction transaction;
    pb::Op* op = transaction.add_ops();
    op->set_op_id("a");
    op->mutable_add_via(); // the planner answers UNSUPPORTED_OP, as for the JSON reader
    const kernel::Transaction converted = Converted(transaction);
    ASSERT_EQ(converted.ops.size(), 1U);
    EXPECT_EQ(std::get<kernel::UnsupportedOp>(converted.ops[0].kind).kind, "add_via");
}

TEST(ProtoMappingTest, DefaultsAreTheSafeOnes)
{
    pb::Transaction transaction;
    *transaction.add_ops() = FlipOp("R1");
    const kernel::Transaction plain = Converted(transaction);
    EXPECT_TRUE(plain.isAtomic);                    // allow_partial unset: all-or-nothing
    EXPECT_FALSE(plain.expectRevision.has_value()); // unset: don't check
    EXPECT_TRUE(plain.checks.ratsnest);             // always updated, even though the proto bool is false
    EXPECT_FALSE(plain.isDryRun);

    transaction.set_allow_partial(true);
    transaction.set_expect_revision(0);
    transaction.mutable_branch()->set_branch_id("main");
    const kernel::Transaction set = Converted(transaction);
    EXPECT_FALSE(set.isAtomic);
    EXPECT_EQ(set.expectRevision, 0U); // 0 is revision 0, not "unset"
    EXPECT_EQ(set.branchId, "main");
}

TEST(ProtoMappingTest, UndoKeepsRevisionAndIntent)
{
    pb::UndoRequest undo;
    undo.set_to_revision(3);
    undo.set_intent("back to the first move");
    EXPECT_EQ(ToKernel(undo), (UndoCall{3, "back to the first move", {}}));
    undo.mutable_checks()->set_scoped_drc(true); // M5-T9
    EXPECT_TRUE(ToKernel(undo).checks.scopedDrc);
}

TEST(ProtoMappingTest, ItemRefsRoundTrip)
{
    using Kind = kernel::ItemRef::Kind;
    for (const Kind kind : {Kind::k_Uuid, Kind::k_Refdes, Kind::k_Net, Kind::k_Group, Kind::k_Region}) {
        const kernel::ItemRef ref{kind, "x1"};
        pb::Transaction transaction;
        pb::Op* op = transaction.add_ops();
        op->set_op_id("a");
        *op->mutable_flip()->mutable_item() = ToProto(ref);
        EXPECT_EQ(std::get<kernel::Flip>(Converted(transaction).ops[0].kind).item, ref);
    }
}

TEST(ProtoMappingTest, ApplyResultCarriesEverything)
{
    kernel::ApplyResult result;
    result.newRevision = 4;
    result.isCommitted = false;
    result.transactionError = kernel::ErrorInfo{"STALE_REVISION", "at 4, not 3", {}, "read the head"};
    result.results.push_back({"a", kernel::OpResult::Status::k_Skipped, std::nullopt});
    result.results.push_back(
        {"b", kernel::OpResult::Status::k_Rejected,
         kernel::ErrorInfo{
             "UNKNOWN_REF", "no part R9", {{kernel::ItemRef::Kind::k_Refdes, "R9"}}, "check the refdes"}});
    result.modifiedRefdes = {"C1", "U3"};
    result.metrics = {5, perfboard::core::Nm(1'000)};
    result.metricsDelta = {-2, perfboard::core::Nm(-300)};
    result.staleZoneIds = {"zone-1"};
    result.netsNotRestored = 1;
    result.durationMs = 3.2506;

    const pb::ApplyResult out = ToProto(result);
    EXPECT_EQ(out.new_revision(), 4U);
    EXPECT_FALSE(out.committed());
    EXPECT_EQ(out.transaction_error().code(), "STALE_REVISION");
    ASSERT_EQ(out.results_size(), 2);
    EXPECT_EQ(out.results(0).status(), pb::OpResult::STATUS_SKIPPED);
    EXPECT_FALSE(out.results(0).has_error());
    EXPECT_EQ(out.results(1).status(), pb::OpResult::STATUS_REJECTED);
    EXPECT_EQ(out.results(1).error().involved(0).refdes(), "R9");
    EXPECT_EQ(out.diff().modified_size(), 2);
    EXPECT_EQ(out.metrics().unrouted_connections(), 5);
    EXPECT_EQ(out.metrics().ratsnest_length_nm(), 1'000);
    EXPECT_FALSE(out.metrics().has_drc_errors()); // no DRC with an edit
    EXPECT_EQ(out.metrics_delta().at("unrouted_connections"), -2.0);
    EXPECT_EQ(out.metrics_delta().at("ratsnest_length_nm"), -300.0);
    EXPECT_EQ(out.stale_zone_ids(0), "zone-1");
    EXPECT_EQ(out.nets_not_restored(), 1);
    EXPECT_EQ(out.duration_us(), 3251);

    EXPECT_FALSE(ToProto(kernel::ApplyResult{}).has_transaction_error());
    EXPECT_FALSE(ToProto(kernel::ApplyResult{}).has_refill());
}

// M5-T10: a refill's report, with the pours' age and the board's metrics before it, and its time.
TEST(ProtoMappingTest, ApplyResultCarriesItsRefill)
{
    kernel::ApplyResult result;
    result.newRevision = 6;
    result.isCommitted = true;
    result.pours = {.hasPours = true, .filledAtRevision = 6, .staleSince = std::nullopt};
    kernel::RefillReport refill;
    refill.revision = 6;
    refill.zones = 37;
    refill.zoneLayers = 40;
    refill.zoneLayersChanged = 12;
    refill.poursBefore = {.hasPours = true, .filledAtRevision = 0, .staleSince = 2};
    refill.metricsBefore = {40, perfboard::core::Nm(2'000)};
    refill.refillMs = 812.5;
    result.refill = refill;

    const pb::ApplyResult out = ToProto(result);
    ASSERT_TRUE(out.has_refill());
    EXPECT_EQ(out.refill().revision(), 6U);
    EXPECT_EQ(out.refill().zones(), 37);
    EXPECT_EQ(out.refill().zone_layers(), 40);
    EXPECT_EQ(out.refill().zone_layers_changed(), 12);
    EXPECT_TRUE(out.refill().pours_before().stale());
    EXPECT_EQ(out.refill().pours_before().stale_since_revision(), 2U);
    EXPECT_EQ(out.refill().metrics_before().unrouted_connections(), 40);
    EXPECT_EQ(out.refill().duration_us(), 812'500);
    EXPECT_FALSE(out.pours().stale());
    EXPECT_EQ(out.pours().filled_at_revision(), 6U);
}

// ── Both JSON readers agree (the promise M2 made) ──

// The JSON object after `"<key>": ` in a request line, as text (braces matched, strings skipped). Request
// lines are one object each with the request kind first ({"apply": {...}}), which is all this needs.
std::string ObjectAfter(const std::string& line, const std::string& key)
{
    std::size_t at = line.find("\"" + key + "\"");
    at = line.find('{', at);
    int depth = 0;
    bool isInString = false;
    for (std::size_t i = at; i < line.size(); ++i) {
        const char c = line[i];
        if (isInString) {
            if (c == '\\') {
                ++i;
            } else if (c == '"') {
                isInString = false;
            }
        } else if (c == '"') {
            isInString = true;
        } else if (c == '{') {
            ++depth;
        } else if (c == '}' && --depth == 0) {
            return line.substr(at, i - at + 1);
        }
    }
    return {};
}

// Runs one request line ({"apply": ...} or {"undo": ...}) through both readers and expects the same
// kernel request.
void ExpectSameRequest(const std::string& line)
{
    const kernel::ParsedRequest fromCodec = kernel::ParseRequestLine(line);
    if (!fromCodec.request) {
        FAIL() << "JsonCodec: " << fromCodec.error;
    }
    const kernel::Request& request = *fromCodec.request;
    if (line.starts_with(R"({"apply")")) {
        pb::Transaction message;
        ASSERT_TRUE(google::protobuf::util::JsonStringToMessage(ObjectAfter(line, "apply"), &message).ok());
        const auto fromProto = ToKernel(message);
        ASSERT_TRUE(std::holds_alternative<kernel::Transaction>(fromProto));
        EXPECT_EQ(std::get<kernel::Transaction>(fromProto), std::get<kernel::Transaction>(request));
    } else {
        pb::UndoRequest message;
        ASSERT_TRUE(google::protobuf::util::JsonStringToMessage(ObjectAfter(line, "undo"), &message).ok());
        const auto& undo = std::get<kernel::UndoRequest>(request);
        EXPECT_EQ(ToKernel(message), (UndoCall{undo.toRevision, undo.intent, undo.checks}));
    }
}

std::vector<std::filesystem::path> RequestFiles()
{
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(PERFBOARD_REQUESTS_DIR)) {
        if (entry.path().extension() == ".jsonl") {
            files.push_back(entry.path());
        }
    }
    std::ranges::sort(files);
    return files;
}

TEST(ProtoMappingTest, BothJsonReadersGiveTheSameRequestOnEveryRequestFile)
{
    int applies = 0;
    int undos = 0;
    for (const std::filesystem::path& file : RequestFiles()) {
        std::ifstream in(file);
        std::string line;
        for (int number = 1; std::getline(in, line); ++number) {
            const bool isApply = line.starts_with(R"({"apply")");
            if (!isApply && !line.starts_with(R"({"undo")")) {
                continue;
            }
            SCOPED_TRACE(file.filename().string() + ":" + std::to_string(number));
            ExpectSameRequest(line);
            ++(isApply ? applies : undos);
        }
    }
    // 8 files x 8 apply lines, tinytapeout's J15 move (B60), the starts of 5 placement jobs (D1-T7:
    // heaps and scrambles, and kit-dev-coldfire's heap, M7b-T4; their optimize_placement
    // lines come with the proto in D1-T8), the B173 case's 5 (D1-T17c), the B241 case's 2 (SK-T10) and the
    // B447 case's 1 (M5-T6), M5-T9's checked edit 1, M5-T10's refills 3: a request file that went missing
    // would show here
    EXPECT_EQ(applies, 82);
    EXPECT_GT(undos, 0);
}

// The request files use only part of the format, so every field is also checked once here: branch,
// expect_revision 0, allow_partial, dry_run, every check, sources, both sides, all five reference kinds,
// every supported op kind and an unsupported one.
TEST(ProtoMappingTest, BothJsonReadersAgreeOnEveryField)
{
    ExpectSameRequest(
        R"({"apply": {"branch": {"session_id": "s", "branch_id": "main"}, "expect_revision": 0,
            "allow_partial": true, "dry_run": true,
            "checks": {"ratsnest": false, "scoped_drc": true, "refill_zones": true, "render_thumbnail": true},
            "intent": "every field", "ops": [
              {"op_id": "a", "rationale": "close to the pin",
               "sources": [{"kind": "datasheet", "title": "TPS62", "locator": "p.12", "quote": "keep it short"}],
               "place_at": {"item": {"refdes": "C1"}, "position": {"x_nm": 1000000, "y_nm": -2000000},
                            "rotation_ddeg": 900, "side": "SIDE_BOTTOM"}},
              {"op_id": "b", "place_at": {"item": {"uuid": "id-u1"}, "position": {"x_nm": 5}, "rotation_ddeg": -450,
                                          "side": "SIDE_TOP"}},
              {"op_id": "c", "rotate": {"item": {"net": "GND"}, "rotation_ddeg": 1800}},
              {"op_id": "d", "flip": {"item": {"group": "buck_3v3"}}},
              {"op_id": "e", "lock": {"item": {"region": "north"}, "locked": true}},
              {"op_id": "f", "add_via": {}}]}})");
    ExpectSameRequest(R"({"apply": {"ops": [{"op_id": "a", "place_at": {"item": {"refdes": "R1"}}}]}})");
    ExpectSameRequest(
        R"({"apply": {"checks": {"refill_zones": true}, "ops": [], "intent": "refill"}})"); // M5-T10
    ExpectSameRequest(R"({"undo": {"to_revision": 0, "intent": ""}})");
    ExpectSameRequest(R"({"undo": {"to_revision": 2, "intent": "back", "checks": {"scoped_drc": true}}})");
}

// Every op kind of the proto that M3 doesn't do becomes the same UnsupportedOp in both readers, so the JSON
// codec's list of kind names can't drift from the proto.
TEST(ProtoMappingTest, BothJsonReadersNameEveryUnsupportedOpKindAlike)
{
    const google::protobuf::OneofDescriptor* kinds = pb::Op::descriptor()->FindOneofByName("kind");
    ASSERT_NE(kinds, nullptr);
    int unsupported = 0;
    for (int i = 0; i < kinds->field_count(); ++i) {
        const std::string name = kinds->field(i)->name();
        if (name == "place_at" || name == "rotate" || name == "flip" || name == "lock") {
            continue;
        }
        SCOPED_TRACE(name);
        ExpectSameRequest(R"({"apply": {"ops": [{"op_id": "a", ")" + name + R"(": {}}]}})");
        ++unsupported;
    }
    EXPECT_EQ(unsupported, 23); // the proto's other op kinds today
}

// ── The DRC report (M3-T7) ──

perfboard::kicad::BoardInspector::DrcViolation Violation(const std::string& type, std::int64_t xNm,
                                                         bool isError)
{
    perfboard::kicad::BoardInspector::DrcViolation violation;
    violation.type = type;
    violation.isError = isError;
    violation.message = type + " here";
    violation.items = {{.id = "uuid-main", .refdes = "", .net = ""}};
    violation.xNm = xNm;
    violation.layer = 31;
    return violation;
}

TEST(ProtoMappingTest, TheDrcReportIsSortedAndLeavesOutPartsNotChecked)
{
    perfboard::kicad::BoardInspector::DrcResult result;
    result.violations = {Violation("silk_edge_clearance", 20, false),
                         Violation("lib_footprint_issues", 0, false), Violation("clearance", 5, true),
                         Violation("silk_edge_clearance", 10, false),
                         Violation("lib_footprint_mismatch", 40, false)};
    result.violations[1].uncheckedLibrary = "easyeda2kicad"; // M5-T6: its library can't be used
    result.violations[2].items[0].refdes = "R1";             // a refdes wins over the UUID
    result.violations[2].items[0].net = "GND";
    result.violations[2].items.push_back({.id = "uuid-other", .refdes = "", .net = ""}); // in ID order
    result.librariesNotChecked = {
        {.library = "easyeda2kicad", .reason = "not in the project's library table", .parts = 1}};
    result.cappedTypes = {"clearance"};
    result.ignoredTypes = {"track_dangling", "lib_footprint_mismatch"};
    result.durationMs = 1.5;
    // Counts by KiCad (errors, warnings) are not used: the report counts what it keeps.
    result.errors = 99;

    const pb::CheckReport report = ToProto(result, 0, /* areFillsStale */ false);
    ASSERT_EQ(report.findings_size(), 4);
    EXPECT_EQ(report.findings(0).type(), "clearance");
    EXPECT_EQ(report.findings(0).severity(), pb::Finding::SEVERITY_ERROR);
    ASSERT_EQ(report.findings(0).items_size(), 2);
    EXPECT_EQ(report.findings(0).items(0).refdes(), "R1");
    EXPECT_EQ(report.findings(0).items(1).uuid(), "uuid-other");
    EXPECT_EQ(std::vector<std::string>(report.findings(0).nets().begin(), report.findings(0).nets().end()),
              (std::vector<std::string>{"GND", ""}));               // one per item, "" for no net (M5-T5)
    EXPECT_EQ(report.findings(1).type(), "lib_footprint_mismatch"); // a part that was checked: a real finding
    EXPECT_EQ(report.findings(2).location().x_nm(), 10);            // same type: sorted by place
    EXPECT_EQ(report.findings(3).location().x_nm(), 20);
    EXPECT_EQ(report.findings(2).items(0).uuid(), "uuid-main");
    EXPECT_EQ(report.findings(2).layer(), 31);
    EXPECT_EQ(report.findings(3).id(), "drc-4");
    EXPECT_EQ(report.findings(3).checker(), "drc");
    EXPECT_EQ(report.errors(), 1);
    EXPECT_EQ(report.warnings(), 3);
    EXPECT_EQ(std::vector<std::string>(report.disabled_rules().begin(), report.disabled_rules().end()),
              (std::vector<std::string>{"lib_footprint_issues", "lib_footprint_mismatch", "track_dangling"}));
    // D1-T17d: who turned each off (the board here also turns off a library check the engine skipped too)
    EXPECT_EQ(
        std::vector<std::string>(report.board_disabled_rules().begin(), report.board_disabled_rules().end()),
        (std::vector<std::string>{"track_dangling", "lib_footprint_mismatch"}));
    EXPECT_EQ(
        std::vector<std::string>(report.engine_skipped_rules().begin(), report.engine_skipped_rules().end()),
        (std::vector<std::string>{"lib_footprint_issues", "lib_footprint_mismatch"}));
    EXPECT_EQ(std::vector<std::string>(report.capped_types().begin(), report.capped_types().end()),
              std::vector<std::string>{"clearance"});
    EXPECT_EQ(report.duration_us(), 1500);
    ASSERT_EQ(report.counts_size(), 3); // the part not checked isn't counted
    EXPECT_EQ(report.counts(0).type(), "clearance");
    EXPECT_EQ(report.counts(0).errors(), 1);
    EXPECT_EQ(report.counts(1).type(), "lib_footprint_mismatch");
    EXPECT_EQ(report.counts(2).type(), "silk_edge_clearance");
    EXPECT_EQ(report.counts(2).warnings(), 2);
    ASSERT_EQ(report.libraries_not_checked_size(), 1);
    EXPECT_EQ(report.libraries_not_checked(0).library(), "easyeda2kicad");
    EXPECT_EQ(report.libraries_not_checked(0).reason(), "not in the project's library table");
    EXPECT_EQ(report.libraries_not_checked(0).parts(), 1);
}

// M5-T6: when every part was checked, the library checks are skipped by nobody.
TEST(ProtoMappingDrc, EveryPartCheckedSkipsNoRule)
{
    perfboard::kicad::BoardInspector::DrcResult result;
    result.violations = {Violation("lib_footprint_mismatch", 40, false)};
    result.ignoredTypes = {"track_dangling"};

    const pb::CheckReport report = ToProto(result, 0, /* areFillsStale */ false);

    EXPECT_EQ(report.findings_size(), 1);
    EXPECT_EQ(report.engine_skipped_rules_size(), 0);
    EXPECT_EQ(report.libraries_not_checked_size(), 0);
    EXPECT_EQ(std::vector<std::string>(report.disabled_rules().begin(), report.disabled_rules().end()),
              std::vector<std::string>{"track_dangling"});
}

TEST(ProtoMappingDrc, AShortReportKeepsTheFirstOfEachTypeAndExactCounts)
{
    perfboard::kicad::BoardInspector::DrcResult result;
    result.violations = {Violation("silk_edge_clearance", 30, false), Violation("clearance", 5, true),
                         Violation("silk_edge_clearance", 10, false),
                         Violation("silk_edge_clearance", 20, false)};

    const pb::CheckReport report = ToProto(result, 1, /* areFillsStale */ false);

    ASSERT_EQ(report.findings_size(), 2);
    EXPECT_EQ(report.findings(0).type(), "clearance");
    EXPECT_EQ(report.findings(0).id(), "drc-1");
    EXPECT_EQ(report.findings(1).location().x_nm(), 10);
    EXPECT_EQ(report.findings(1).id(), "drc-2");
    EXPECT_EQ(report.errors(), 1);
    EXPECT_EQ(report.warnings(), 3);
    ASSERT_EQ(report.counts_size(), 2);
    EXPECT_EQ(report.counts(1).warnings(), 3);

    EXPECT_EQ(ToProto(result, 0, /* areFillsStale */ false).findings_size(), 4);
}

// M5-T5: a solder mask bridge's three items all come back, each with its net, and the order takes every ID.
TEST(ProtoMappingDrc, AFindingKeepsEveryItemAndSortsByAllOfThem)
{
    perfboard::kicad::BoardInspector::DrcResult result;
    result.violations = {Violation("solder_mask_bridge", 10, true),
                         Violation("solder_mask_bridge", 10, true)};
    result.violations[0].items = {{.id = "a", .refdes = "", .net = ""},
                                  {.id = "b", .refdes = "U5", .net = "VBUS"},
                                  {.id = "d", .refdes = "", .net = "GND"}};
    result.violations[1].items = {{.id = "a", .refdes = "", .net = ""},
                                  {.id = "b", .refdes = "U5", .net = "VBUS"},
                                  {.id = "c", .refdes = "", .net = "GND"}};

    const pb::CheckReport report = ToProto(result, 0, /* areFillsStale */ false);

    ASSERT_EQ(report.findings_size(), 2);
    const pb::Finding& first = report.findings(0);
    ASSERT_EQ(first.items_size(), 3);
    EXPECT_EQ(first.items(0).uuid(), "a");
    EXPECT_EQ(first.items(1).refdes(), "U5");
    EXPECT_EQ(first.items(2).uuid(), "c"); // the third ID decides the order
    EXPECT_EQ(std::vector<std::string>(first.nets().begin(), first.nets().end()),
              (std::vector<std::string>{"", "VBUS", "GND"}));
    EXPECT_EQ(report.findings(1).items(2).uuid(), "d");
}

// M5-T5 (B2): excluded findings come back apart, with their comment, and aren't counted as errors.
TEST(ProtoMappingDrc, ExcludedFindingsAreKeptApartAndNotCounted)
{
    perfboard::kicad::BoardInspector::DrcResult result;
    result.violations = {Violation("courtyards_overlap", 30, true), Violation("courtyards_overlap", 10, true),
                         Violation("via_dangling", 20, false), Violation("courtyards_overlap", 20, true)};
    result.violations[1].isExcluded = true;
    result.violations[1].exclusionComment = "Intentional Overlap";
    result.violations[2].isExcluded = true;

    const pb::CheckReport report = ToProto(result, 1, /* areFillsStale */ false);

    ASSERT_EQ(report.findings_size(), 1);
    EXPECT_EQ(report.findings(0).location().x_nm(), 20);
    EXPECT_EQ(report.findings(0).exclusion_comment(), "");
    EXPECT_EQ(report.errors(), 2);
    EXPECT_EQ(report.warnings(), 0);
    ASSERT_EQ(report.counts_size(), 1);
    EXPECT_EQ(report.counts(0).errors(), 2);

    ASSERT_EQ(report.excluded_findings_size(), 2); // one of each type, as max_findings_per_type says
    EXPECT_EQ(report.excluded_findings(0).id(), "drc-excluded-1");
    EXPECT_EQ(report.excluded_findings(0).type(), "courtyards_overlap");
    EXPECT_EQ(report.excluded_findings(0).severity(), pb::Finding::SEVERITY_ERROR);
    EXPECT_EQ(report.excluded_findings(0).exclusion_comment(), "Intentional Overlap");
    EXPECT_EQ(report.excluded_findings(1).type(), "via_dangling");
    ASSERT_EQ(report.excluded_counts_size(), 2);
    EXPECT_EQ(report.excluded_counts(0).type(), "courtyards_overlap");
    EXPECT_EQ(report.excluded_counts(0).errors(), 1);
    EXPECT_EQ(report.excluded_counts(1).warnings(), 1);
}

// B723: each item's kind, KiCad's words and lock, in the items' order; fill_pending only for a pour, and only
// when the fills are stale.
TEST(ProtoMappingDrc, EachItemSaysItsKindItsWordsItsLockAndAPoursPendingFill)
{
    using ItemKind = perfboard::kicad::BoardInspector::ItemKind;
    perfboard::kicad::BoardInspector::DrcResult result;
    result.violations = {Violation("unconnected_items", 10, true)};
    result.violations[0].items = {{.id = "a",
                                   .refdes = "IC3",
                                   .net = "GND",
                                   .partId = "p3",
                                   .kind = ItemKind::k_Pad,
                                   .description = "Pad 4 [GND] of IC3 on B.Cu",
                                   .isLocked = false,
                                   .isPour = false},
                                  {.id = "b",
                                   .refdes = "",
                                   .net = "GND",
                                   .partId = "",
                                   .kind = ItemKind::k_Zone,
                                   .description = "Zone [GND] on F.Cu and B.Cu, priority 1",
                                   .isLocked = false,
                                   .isPour = true},
                                  {.id = "c",
                                   .refdes = "",
                                   .net = "+12V",
                                   .partId = "",
                                   .kind = ItemKind::k_Track,
                                   .description = "Track [+12V] on F.Cu, length 19.0000 mm",
                                   .isLocked = true,
                                   .isPour = false},
                                  {.id = "d",
                                   .refdes = "",
                                   .net = "",
                                   .partId = "",
                                   .kind = ItemKind::k_RuleArea,
                                   .description = "Rule Area",
                                   .isLocked = false,
                                   .isPour = false},
                                  {.id = "e",
                                   .refdes = "",
                                   .net = "",
                                   .partId = "",
                                   .kind = ItemKind::k_Unknown,
                                   .description = "",
                                   .isLocked = false,
                                   .isPour = false}};

    for (const bool areFillsStale : {false, true}) {
        const pb::CheckReport report = ToProto(result, 0, areFillsStale);
        ASSERT_EQ(report.findings_size(), 1);
        const pb::Finding& finding = report.findings(0);
        ASSERT_EQ(finding.drc_items_size(), finding.items_size());
        EXPECT_EQ(finding.drc_items(0).kind(), pb::DrcItem::KIND_PAD);
        EXPECT_EQ(finding.drc_items(0).description(), "Pad 4 [GND] of IC3 on B.Cu");
        EXPECT_EQ(finding.drc_items(1).kind(), pb::DrcItem::KIND_ZONE);
        EXPECT_EQ(finding.drc_items(1).fill_pending(), areFillsStale);
        EXPECT_EQ(finding.drc_items(2).kind(), pb::DrcItem::KIND_TRACK);
        EXPECT_TRUE(finding.drc_items(2).locked());
        EXPECT_FALSE(finding.drc_items(2).fill_pending());
        EXPECT_EQ(finding.drc_items(3).kind(), pb::DrcItem::KIND_RULE_AREA);
        EXPECT_FALSE(finding.drc_items(3).fill_pending());                     // a rule area has no fill
        EXPECT_EQ(finding.drc_items(4).kind(), pb::DrcItem::KIND_UNSPECIFIED); // the board no longer has it
        EXPECT_FALSE(finding.drc_items(0).locked());
    }
    // The finding's other fields are as before B723: only drc_items is new.
    pb::Finding withoutItems = ToProto(result.violations[0], "drc-1", /* areFillsStale */ true);
    withoutItems.clear_drc_items();
    pb::Finding plain = ToProto(result, 0, /* areFillsStale */ false).findings(0);
    plain.clear_drc_items();
    EXPECT_EQ(withoutItems.SerializeAsString(), plain.SerializeAsString());
}

} // namespace
