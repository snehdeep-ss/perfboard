// End-to-end tests of RunDrc's scoped DRC (M5-T8b): items and region over gRPC, the report's "what was
// checked and what was NOT", one case for each reason a type can be left out (full DRC only, pending refill,
// a board edge, a fromTo() rule, a rules file that doesn't read, no schematic), the refusals, and the
// estimated-overlap warning. The exact comparison with a full DRC is the kernel's (ScopedDrcScopeTest.cpp,
// which knows the pours). Here a scoped finding must be one the full DRC has, and for misses only the full
// findings whose items ALL have a refdes (between parts) that name a part of the scope are looked for: a
// named part against a track, a via, a pour or the board edge is judged for misses by the kernel test only
// (over gRPC a pour's uuid and a track's look alike).

#include "EngineProcess.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib> // mkdtemp
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::api::ErrorInfoOf;
using perfboard::e2e::EngineProcess;
using perfboard::e2e::RepoRoot;
namespace code = perfboard::api::error_code;

constexpr double k_nmPerMm = 1e6;

std::filesystem::path DemosRoot()
{
    return RepoRoot() / "third_party/kicad/demos";
}

// The outcome of one call: its status and the ErrorInfo the server sent with it (if any).
struct CallResult
{
    grpc::StatusCode code = grpc::StatusCode::OK;
    std::string errorCode;
    std::string hint;
};

template <typename TCall> CallResult Call(const TCall& call)
{
    grpc::ClientContext context;
    const grpc::Status status = call(context);
    const std::optional<pb::ErrorInfo> error = ErrorInfoOf(context);
    return {status.error_code(), error ? error->code() : std::string(),
            error ? error->hint() : std::string()};
}

// One open session, closed with the object.
class OpenBoard
{
public:
    OpenBoard(pb::EngineService::Stub& stub, const std::filesystem::path& board) : m_stub(&stub)
    {
        pb::OpenSessionRequest request;
        request.set_kicad_project_path(board.string());
        pb::OpenSessionResponse response;
        const CallResult call = Call(
            [&](grpc::ClientContext& context) { return stub.OpenSession(&context, request, &response); });
        EXPECT_EQ(call.code, grpc::StatusCode::OK) << call.errorCode << " " << board;
        m_id = response.session_info().session_id();
    }
    ~OpenBoard()
    {
        pb::CloseSessionRequest request;
        request.mutable_session_ref()->set_session_id(m_id);
        pb::CloseSessionResponse response;
        static_cast<void>(Call([&](grpc::ClientContext& context) {
            return m_stub->CloseSession(&context, request, &response);
        }));
    }
    OpenBoard(const OpenBoard&) = delete;
    OpenBoard& operator=(const OpenBoard&) = delete;
    OpenBoard(OpenBoard&&) = delete;
    OpenBoard& operator=(OpenBoard&&) = delete;

    [[nodiscard]] pb::RunDrcRequest Full() const
    {
        pb::RunDrcRequest request;
        request.mutable_branch()->set_session_id(m_id);
        request.set_full(true);
        return request;
    }

    [[nodiscard]] pb::RunDrcRequest Items(const std::vector<std::string>& refdes) const
    {
        pb::RunDrcRequest request;
        request.mutable_branch()->set_session_id(m_id);
        for (const std::string& name : refdes) {
            request.mutable_items()->add_items()->set_refdes(name);
        }
        return request;
    }

    CallResult Drc(const pb::RunDrcRequest& request, pb::CheckReport* report = nullptr) const
    {
        pb::RunDrcResponse response;
        const CallResult call =
            Call([&](grpc::ClientContext& context) { return m_stub->RunDrc(&context, request, &response); });
        if (report != nullptr) {
            *report = response.check_report();
        }
        return call;
    }

    // A part's anchor (mm) and angle (degrees), from the items view.
    [[nodiscard]] std::pair<std::array<double, 2>, double> Where(const std::string& refdes) const
    {
        pb::QueryRequest request;
        request.mutable_branch()->set_session_id(m_id);
        request.mutable_items()->add_items()->set_refdes(refdes);
        pb::QueryResponse response;
        EXPECT_EQ(Call([&](grpc::ClientContext& context) {
                      return m_stub->Query(&context, request, &response);
                  }).code,
                  grpc::StatusCode::OK);
        const nlohmann::json part = nlohmann::json::parse(response.items_json()).at("footprints").at(0);
        return {{part.at("at").at(0).get<double>(), part.at("at").at(1).get<double>()},
                part.value("rot", 0.0)};
    }

    // Puts `refdes`'s anchor on `onto`'s, keeping its angle.
    void PutOn(const std::string& refdes, const std::string& onto) const
    {
        const std::array<double, 2> at = Where(onto).first;
        pb::ApplyRequest request;
        pb::Transaction& transaction = *request.mutable_transaction();
        transaction.mutable_branch()->set_session_id(m_id);
        transaction.set_intent("test: put " + refdes + " on " + onto);
        pb::Op& op = *transaction.add_ops();
        op.set_op_id("put");
        pb::PlaceAt& place = *op.mutable_place_at();
        place.mutable_item()->set_refdes(refdes);
        place.mutable_position()->set_x_nm(std::llround(at[0] * k_nmPerMm));
        place.mutable_position()->set_y_nm(std::llround(at[1] * k_nmPerMm));
        place.set_rotation_ddeg(static_cast<std::int32_t>(std::lround(Where(refdes).second * 10.0)));
        pb::ApplyResponse response;
        EXPECT_EQ(Call([&](grpc::ClientContext& context) {
                      return m_stub->Apply(&context, request, &response);
                  }).code,
                  grpc::StatusCode::OK);
        EXPECT_TRUE(response.apply_result().committed()) << refdes;
    }

    [[nodiscard]] const std::string& GetIdConst() const noexcept { return m_id; }

private:
    pb::EngineService::Stub* m_stub;
    std::string m_id;
};

// A finding as bytes with its id left out (a scoped report numbers its own), and the place of the two silk
// types too (KiCad reports one point of many there: the M5 plan's Q2 a).
std::string Key(const pb::Finding& finding)
{
    pb::Finding copy = finding;
    copy.clear_id();
    if (copy.type() == "silk_overlap" || copy.type() == "silk_over_copper") {
        copy.clear_location();
    }
    return copy.SerializeAsString();
}

bool NamesOneOf(const pb::Finding& finding, const std::set<std::string>& parts)
{
    return std::ranges::any_of(finding.items(),
                               [&parts](const pb::ItemRef& item) { return parts.contains(item.refdes()); });
}

std::set<std::string> Strings(const google::protobuf::RepeatedPtrField<std::string>& list)
{
    return {list.begin(), list.end()};
}

bool ListsNotChecked(const pb::CheckReport& report, const std::string_view type,
                     const pb::NotCheckedReason reason)
{
    return std::ranges::any_of(report.types_not_checked(), [&](const pb::TypeNotChecked& listed) {
        return listed.type() == type && listed.reason() == reason;
    });
}

// What a scoped report says about itself, against a full DRC of the same board: its scope and parts, every
// type the full DRC checked is checked or listed not checked (each with a reason in words), each finding is
// the full DRC's, and every full finding between parts that names a part of the scope is in it.
void ExpectHonestScopedReport(const pb::CheckReport& scoped, const pb::CheckReport& full,
                              const std::set<std::string>& parts)
{
    EXPECT_EQ(Strings(scoped.scope_parts()), parts);
    EXPECT_TRUE(scoped.pour_findings_not_checked());
    EXPECT_EQ(full.scope(), pb::CHECK_SCOPE_FULL);
    EXPECT_FALSE(full.pour_findings_not_checked());
    // A full report: only the schematic parity types not checked, never as checked; every type in one place.
    std::multiset<std::string> places(full.checked_types().begin(), full.checked_types().end());
    places.insert(full.disabled_rules().begin(), full.disabled_rules().end());
    for (const pb::TypeNotChecked& type : full.types_not_checked()) {
        EXPECT_EQ(type.reason(), pb::NOT_CHECKED_REASON_NEEDS_SCHEMATIC) << type.type();
        places.insert(type.type());
    }
    EXPECT_FALSE(Strings(full.checked_types()).contains("net_conflict"));
    EXPECT_TRUE(ListsNotChecked(full, "net_conflict", pb::NOT_CHECKED_REASON_NEEDS_SCHEMATIC));
    for (const std::string& type : places) {
        EXPECT_EQ(places.count(type), 1U) << type << " is in more than one place";
    }
    std::set<std::string> notChecked;
    for (const pb::TypeNotChecked& type : scoped.types_not_checked()) {
        EXPECT_NE(type.reason(), pb::NOT_CHECKED_REASON_UNSPECIFIED) << type.type();
        EXPECT_FALSE(type.why().empty()) << type.type();
        notChecked.insert(type.type());
    }
    EXPECT_FALSE(notChecked.empty()) << "a scoped report always leaves types to the full DRC";
    const std::set<std::string> checked = Strings(scoped.checked_types());
    for (const std::string& type : full.checked_types()) {
        EXPECT_TRUE(checked.contains(type) || notChecked.contains(type)) << type << " is in neither list";
    }
    std::multiset<std::string> fullKeys;
    for (const pb::Finding& finding : full.findings()) {
        fullKeys.insert(Key(finding));
    }
    std::multiset<std::string> scopedKeys;
    for (const pb::Finding& finding : scoped.findings()) {
        EXPECT_TRUE(checked.contains(finding.type())) << finding.type();
        if (finding.type() != "unconnected_items") { // KiCad picks which pairs it names: per net (B284)
            EXPECT_TRUE(fullKeys.contains(Key(finding))) << "not in the full DRC: " << finding.message();
            EXPECT_TRUE(NamesOneOf(finding, parts)) << finding.message();
        }
        scopedKeys.insert(Key(finding));
    }
    for (const pb::Finding& finding : full.findings()) {
        const bool isBetweenParts = std::ranges::all_of(
            finding.items(), [](const pb::ItemRef& item) { return !item.refdes().empty(); });
        if (checked.contains(finding.type()) && finding.type() != "unconnected_items" && isBetweenParts &&
            NamesOneOf(finding, parts)) {
            EXPECT_TRUE(scopedKeys.contains(Key(finding))) << "missed: " << finding.message();
        }
    }
}

// A folder of board copies for one engine's root: custom-rules with another rules file each.
class RulesCopies
{
public:
    RulesCopies()
    {
        std::string folder =
            (std::filesystem::temp_directory_path() / "perfboard-scoped-api-XXXXXX").string();
        if (mkdtemp(folder.data()) == nullptr) {
            throw std::runtime_error("mkdtemp failed");
        }
        m_root = folder;
        // fromTo() setting a clearance: the scoped check can't promise anything on this board.
        Copy("fromto", "(version 1)\n(rule \"fromto_gap\" (condition \"A.fromTo('R1-1', 'R3-1')\")\n"
                       "    (constraint clearance (min 0.5mm)))\n");
        // A rules file that doesn't read: the board opens, the scoped check checks nothing.
        Copy("broken", "(version 1)\n(rule \"broken\" (condition \"A.NetName ==\") (constraint clearance\n");
    }
    ~RulesCopies()
    {
        std::error_code ignored; // a destructor never throws; a left-over folder in /tmp is harmless
        std::filesystem::remove_all(m_root, ignored);
    }
    RulesCopies(const RulesCopies&) = delete;
    RulesCopies& operator=(const RulesCopies&) = delete;
    RulesCopies(RulesCopies&&) = delete;
    RulesCopies& operator=(RulesCopies&&) = delete;

    [[nodiscard]] const std::filesystem::path& GetRootConst() const noexcept { return m_root; }
    [[nodiscard]] std::filesystem::path Board(const std::string_view name) const
    {
        return m_root / name / "custom-rules.kicad_pcb";
    }

private:
    void Copy(const std::string_view name, const std::string& rules) const
    {
        const std::filesystem::path from = RepoRoot() / "tests/boards/custom-rules";
        const std::filesystem::path to = m_root / name;
        std::filesystem::create_directories(to);
        for (const std::string_view extension : {".kicad_pcb", ".kicad_pro"}) {
            std::filesystem::copy_file(from / ("custom-rules" + std::string(extension)),
                                       to / ("custom-rules" + std::string(extension)));
        }
        std::ofstream(to / "custom-rules.kicad_dru") << rules;
    }

    std::filesystem::path m_root;
};

class ScopedDrcApiTest : public ::testing::Test
{
protected:
    static void SetUpTestSuite()
    {
        s_demos = std::make_unique<EngineProcess>(DemosRoot());
        s_copies = std::make_unique<RulesCopies>();
        s_rules = std::make_unique<EngineProcess>(s_copies->GetRootConst());
    }
    static void TearDownTestSuite()
    {
        s_rules.reset();
        s_copies.reset();
        s_demos.reset();
    }

    static std::unique_ptr<EngineProcess> s_demos; // board root: KiCad's demos
    static std::unique_ptr<RulesCopies> s_copies;
    static std::unique_ptr<EngineProcess> s_rules; // board root: the custom-rules copies
};

std::unique_ptr<EngineProcess> ScopedDrcApiTest::s_demos;
std::unique_ptr<RulesCopies> ScopedDrcApiTest::s_copies;
std::unique_ptr<EngineProcess> ScopedDrcApiTest::s_rules;

// The done-when's first part: items [U5] on One-Air-Max, at load and with U5 on U2. Also the reasons "full
// DRC only" and "pending refill", and that a scoped check leaves the metrics' DRC counts unset.
TEST_F(ScopedDrcApiTest, ItemsU5OnOneAirMaxGiveTheFullDrcsFindingsThatNameIt)
{
    const OpenBoard board(s_demos->Stub(), DemosRoot() / "openair-max/One-Air-Max.kicad_pcb");
    for (const bool isPut : {false, true}) {
        SCOPED_TRACE(isPut ? "U5 on U2" : "at load");
        if (isPut) {
            board.PutOn("U5", "U2");
        }
        pb::CheckReport scoped;
        const CallResult call = board.Drc(board.Items({"U5"}), &scoped);
        ASSERT_EQ(call.code, grpc::StatusCode::OK) << call.errorCode;
        EXPECT_EQ(scoped.scope(), pb::CHECK_SCOPE_ITEMS);
        EXPECT_TRUE(ListsNotChecked(scoped, "solder_mask_bridge", pb::NOT_CHECKED_REASON_FULL_DRC_ONLY));
        EXPECT_TRUE(ListsNotChecked(scoped, "isolated_copper", pb::NOT_CHECKED_REASON_PENDING_REFILL));
        EXPECT_FALSE(ListsNotChecked(scoped, "copper_edge_clearance", pb::NOT_CHECKED_REASON_BOARD_EDGE));
        EXPECT_TRUE(ListsNotChecked(scoped, "net_conflict", pb::NOT_CHECKED_REASON_NEEDS_SCHEMATIC));

        pb::GetMetricsRequest metricsRequest;
        metricsRequest.mutable_branch_ref()->set_session_id(board.GetIdConst());
        pb::GetMetricsResponse metrics;
        ASSERT_EQ(Call([&](grpc::ClientContext& context) {
                      return s_demos->Stub().GetMetrics(&context, metricsRequest, &metrics);
                  }).code,
                  grpc::StatusCode::OK);
        EXPECT_FALSE(metrics.design_metrics().has_drc_errors()) << "only a full DRC sets the counts";

        pb::CheckReport full;
        ASSERT_EQ(board.Drc(board.Full(), &full).code, grpc::StatusCode::OK);
        ExpectHonestScopedReport(scoped, full, {"U5"});
        if (isPut) {
            EXPECT_GT(scoped.findings_size(), 0) << "U5 on U2 must find something";
        }
        std::cout << std::format("[ scoped api ] One-Air-Max U5 ({}): {} findings, {} types checked, {} not, "
                                 "{:.1f} ms; full DRC {} findings\n",
                                 isPut ? "on U2" : "at load", scoped.findings_size(),
                                 scoped.checked_types_size(), scoped.types_not_checked_size(),
                                 static_cast<double>(scoped.duration_us()) / 1000.0, full.findings_size());
    }
}

// The done-when's region part: a 2 mm box round U5's anchor checks every part whose box meets it.
TEST_F(ScopedDrcApiTest, ARegionChecksThePartsThatMeetIt)
{
    const OpenBoard board(s_demos->Stub(), DemosRoot() / "openair-max/One-Air-Max.kicad_pcb");
    board.PutOn("U5", "U2");
    const std::array<double, 2> at = board.Where("U5").first;
    pb::RunDrcRequest request = board.Full();
    pb::Box2& region = *request.mutable_region();
    region.mutable_min()->set_x_nm(std::llround((at[0] - 1.0) * k_nmPerMm));
    region.mutable_min()->set_y_nm(std::llround((at[1] - 1.0) * k_nmPerMm));
    region.mutable_max()->set_x_nm(std::llround((at[0] + 1.0) * k_nmPerMm));
    region.mutable_max()->set_y_nm(std::llround((at[1] + 1.0) * k_nmPerMm));
    pb::CheckReport scoped;
    ASSERT_EQ(board.Drc(request, &scoped).code, grpc::StatusCode::OK);
    EXPECT_EQ(scoped.scope(), pb::CHECK_SCOPE_REGION);
    const std::set<std::string> parts = Strings(scoped.scope_parts());
    EXPECT_TRUE(parts.contains("U5"));
    EXPECT_TRUE(parts.contains("U2"));
    pb::CheckReport full;
    ASSERT_EQ(board.Drc(board.Full(), &full).code, grpc::StatusCode::OK);
    ExpectHonestScopedReport(scoped, full, parts);
}

// The reason "a board edge": tinytapeout's J15 carries Edge.Cuts shapes.
TEST_F(ScopedDrcApiTest, APartWithABoardEdgeLeavesTheOutlineTypesNotChecked)
{
    const OpenBoard board(s_demos->Stub(), DemosRoot() / "tiny_tapeout/tinytapeout-demo.kicad_pcb");
    pb::CheckReport edge;
    ASSERT_EQ(board.Drc(board.Items({"J15"}), &edge).code, grpc::StatusCode::OK);
    for (const std::string_view type :
         {"copper_edge_clearance", "copper_outside_board", "silk_edge_clearance", "invalid_outline",
          "silk_overlap", "silk_over_copper"}) {
        EXPECT_TRUE(ListsNotChecked(edge, type, pb::NOT_CHECKED_REASON_BOARD_EDGE)) << type;
        EXPECT_TRUE(std::ranges::none_of(
            edge.findings(), [type](const pb::Finding& finding) { return finding.type() == type; }));
    }
    pb::CheckReport plain;
    ASSERT_EQ(board.Drc(board.Items({"R11"}), &plain).code, grpc::StatusCode::OK);
    EXPECT_FALSE(ListsNotChecked(plain, "copper_edge_clearance", pb::NOT_CHECKED_REASON_BOARD_EDGE));
}

// The reasons "a fromTo() rule" and "the rules file didn't read": every type the plain board checks is listed
// not checked, with that reason, and no finding is given.
TEST_F(ScopedDrcApiTest, AFromToRuleOrAnUnreadableRulesFileLeavesEveryTypeToTheFullDrc)
{
    for (const auto& [name, reason] : {std::pair{"fromto", pb::NOT_CHECKED_REASON_FROM_TO_RULE},
                                       std::pair{"broken", pb::NOT_CHECKED_REASON_RULES_UNREADABLE}}) {
        SCOPED_TRACE(name);
        const OpenBoard board(s_rules->Stub(), s_copies->Board(name));
        pb::CheckReport report;
        ASSERT_EQ(board.Drc(board.Items({"R1"}), &report).code, grpc::StatusCode::OK);
        EXPECT_EQ(report.checked_types_size(), 0);
        EXPECT_EQ(report.findings_size(), 0);
        pb::CheckReport full;
        ASSERT_EQ(board.Drc(board.Full(), &full).code, grpc::StatusCode::OK);
        for (const std::string& type : full.checked_types()) {
            const bool isListed = std::ranges::any_of(
                report.types_not_checked(), [&](const pb::TypeNotChecked& t) { return t.type() == type; });
            EXPECT_TRUE(isListed) << type;
        }
        EXPECT_TRUE(ListsNotChecked(report, "clearance", reason));
    }
}

TEST_F(ScopedDrcApiTest, ScopesItCantCheckAreRefused)
{
    const OpenBoard board(s_demos->Stub(), DemosRoot() / "openair-max/One-Air-Max.kicad_pcb");
    pb::CheckReport full;
    ASSERT_EQ(board.Drc(board.Full(), &full).code, grpc::StatusCode::OK);
    std::string via; // a drill finding with no part: One-Air-Max's vias are below its smallest drill
    for (const pb::Finding& finding : full.findings()) {
        if (finding.type() == "drill_out_of_range" && finding.items_size() == 1 &&
            finding.items(0).ref_case() == pb::ItemRef::kUuid) {
            via = finding.items(0).uuid();
            break;
        }
    }
    ASSERT_FALSE(via.empty());
    // NOLINTBEGIN(bugprone-easily-swappable-parameters): the code, then a word its hint must hold
    const auto expect = [&board](const pb::RunDrcRequest& request, const grpc::StatusCode status,
                                 const std::string_view errorCode, const std::string_view inHint = {}) {
        // NOLINTEND(bugprone-easily-swappable-parameters)
        const CallResult call = board.Drc(request);
        EXPECT_EQ(call.code, status) << errorCode;
        EXPECT_EQ(call.errorCode, errorCode);
        EXPECT_NE(call.hint.find(inHint), std::string::npos) << call.hint;
    };
    pb::RunDrcRequest onVia = board.Items({});
    onVia.mutable_items()->add_items()->set_uuid(via);
    expect(onVia, grpc::StatusCode::UNIMPLEMENTED, code::k_unsupportedScope, "later");
    pb::RunDrcRequest onNet = board.Items({});
    onNet.mutable_items()->add_items()->set_net("GND");
    expect(onNet, grpc::StatusCode::UNIMPLEMENTED, code::k_unsupportedScope, "later");
    pb::RunDrcRequest onGroup = board.Items({});
    onGroup.mutable_items()->add_items()->set_group("power");
    expect(onGroup, grpc::StatusCode::INVALID_ARGUMENT, "REF_KIND_NOT_ALLOWED", "name the parts");
    pb::RunDrcRequest everything = board.Full(); // One-Air-Max's 210 parts: past the cap of 64
    everything.mutable_region()->mutable_min()->set_x_nm(-900'000'000);
    everything.mutable_region()->mutable_min()->set_y_nm(-900'000'000);
    everything.mutable_region()->mutable_max()->set_x_nm(900'000'000);
    everything.mutable_region()->mutable_max()->set_y_nm(900'000'000);
    expect(everything, grpc::StatusCode::INVALID_ARGUMENT, code::k_scopeTooBig, "name fewer parts");
    expect(board.Items({"U999"}), grpc::StatusCode::NOT_FOUND, "UNKNOWN_REF");
    pb::RunDrcRequest none = board.Items({});
    none.mutable_items();
    expect(none, grpc::StatusCode::INVALID_ARGUMENT, code::k_emptyQuery);
    pb::RunDrcRequest unset = board.Items({});
    unset.mutable_items()->add_items();
    expect(unset, grpc::StatusCode::INVALID_ARGUMENT, perfboard::api::error_code::k_emptyRef);
    pb::RunDrcRequest upsideDown = board.Full();
    upsideDown.mutable_region()->mutable_min()->set_x_nm(1);
    expect(upsideDown, grpc::StatusCode::INVALID_ARGUMENT, code::k_badRegion);
    pb::RunDrcRequest farAway = board.Full();
    farAway.mutable_region()->mutable_min()->set_x_nm(-900'000'000);
    farAway.mutable_region()->mutable_max()->set_x_nm(-899'000'000);
    expect(farAway, grpc::StatusCode::NOT_FOUND, code::k_emptyScope);
    pb::RunDrcRequest strict = board.Items({"U5"});
    strict.set_fail_on_disabled_rules(true);
    expect(strict, grpc::StatusCode::INVALID_ARGUMENT, code::k_unsupportedField);
}

// Parts with no courtyard of their own: multichannel's C1 put on C2 gives one estimated-overlap warning, in
// estimated_findings only (never in findings, errors, warnings or counts); a scoped check of C1 gives it too.
TEST_F(ScopedDrcApiTest, PartsWithNoCourtyardOnEachOtherGiveOneEstimatedWarning)
{
    const OpenBoard board(s_demos->Stub(),
                          DemosRoot() / "multichannel/multichannel_mixer-unrouted.kicad_pcb");
    const auto pairsOfC1AndC2 = [](const pb::CheckReport& report) {
        return std::ranges::count_if(report.estimated_findings(), [](const pb::Finding& finding) {
            return NamesOneOf(finding, {"C1"}) && NamesOneOf(finding, {"C2"});
        });
    };
    pb::CheckReport before;
    ASSERT_EQ(board.Drc(board.Full(), &before).code, grpc::StatusCode::OK);
    EXPECT_EQ(pairsOfC1AndC2(before), 0);
    board.PutOn("C1", "C2");
    for (const bool isScoped : {false, true}) {
        SCOPED_TRACE(isScoped ? "scoped" : "full");
        pb::CheckReport report;
        ASSERT_EQ(board.Drc(isScoped ? board.Items({"C1"}) : board.Full(), &report).code,
                  grpc::StatusCode::OK);
        EXPECT_EQ(pairsOfC1AndC2(report), 1);
        EXPECT_EQ(report.estimated_count(), report.estimated_findings_size());
        for (const pb::Finding& finding : report.estimated_findings()) {
            EXPECT_EQ(finding.checker(), "model");
            EXPECT_EQ(finding.type(), "estimated_courtyards_overlap");
            EXPECT_EQ(finding.severity(), pb::Finding::SEVERITY_WARNING);
            EXPECT_NE(finding.message().find("not a KiCad rule"), std::string::npos) << finding.message();
        }
        EXPECT_TRUE(std::ranges::none_of(report.findings(), [](const pb::Finding& finding) {
            return finding.type() == "estimated_courtyards_overlap";
        }));
        std::int32_t errors = 0;
        for (const pb::FindingCount& count : report.counts()) {
            EXPECT_NE(count.type(), "estimated_courtyards_overlap");
            errors += count.errors();
        }
        EXPECT_EQ(errors, report.errors());
    }
}

} // namespace
