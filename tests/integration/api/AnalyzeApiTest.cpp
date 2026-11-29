// End-to-end tests of Analyze (M5-T18, M5 exit check 24): LOOP_AREA, RETURN_PATH and TOO_THIN with full,
// region and items scope on the core boards over gRPC; a scope keeps only findings the full answer has, and a
// region round the whole board keeps them all; the answers are the same bytes from two engine processes; the
// kinds not built and the scopes it can't take are refused with a hint; the answer reads only (the journal
// and the head stay as they were). One-Air-Max's time for each kind over gRPC is printed. That the full
// answer equals what `hello` prints is the AnalyzeHello suite (AnalyzeHelloTest.cpp).

#include "AnalyzeCalls.hpp"
#include "EngineProcess.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <gtest/gtest.h>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::e2e::AnalyzeCall;
using perfboard::e2e::AnalyzeSession;
using perfboard::e2e::BuiltKinds;
using perfboard::e2e::Bytes;
using perfboard::e2e::CorpusBoards;
using perfboard::e2e::EngineProcess;
using perfboard::e2e::RepoRoot;

std::filesystem::path OneAirMax()
{
    return RepoRoot() / "third_party/kicad/demos/openair-max/One-Air-Max.kicad_pcb";
}

std::filesystem::path OneAirMaxCurrents()
{
    return RepoRoot() / "tests/boards/too-thin/one-air-max-currents.json";
}

// Every kind, the slow return paths listed, and One-Air-Max's switch-node currents when it is the board.
pb::AnalyzeRequest Everything(const AnalyzeSession& session, const std::filesystem::path& board)
{
    pb::AnalyzeRequest request = session.Request(BuiltKinds());
    request.set_list_slow_findings(true);
    if (board == OneAirMax()) {
        for (const pb::NetCurrent& current : perfboard::e2e::ReadCurrentsFile(OneAirMaxCurrents())) {
            *request.add_currents() = current;
        }
    }
    return request;
}

// Each listed finding of every report, as bytes (the elements a scope keeps or leaves out).
std::set<std::string> Findings(const pb::AnalyzeResult& result)
{
    std::set<std::string> found;
    for (const pb::AnalysisReport& report : result.reports()) {
        for (const pb::HotLoop& loop : report.power_loops().hot_loops()) {
            found.insert("loop " + Bytes(loop));
        }
        for (const pb::PowerLoop& loop : report.power_loops().decoupling_loops()) {
            found.insert("decoupling " + Bytes(loop));
        }
        for (const pb::PlaneGap& gap : report.return_path().gaps()) {
            found.insert("gap " + Bytes(gap));
        }
        for (const pb::ReturnLayerChange& change : report.return_path().layer_changes()) {
            found.insert("change " + Bytes(change));
        }
        for (const pb::TrackWidthCheck& check : report.too_thin().checks()) {
            found.insert("check " + Bytes(check));
        }
        for (const pb::SwitchNodeRoute& node : report.too_thin().switch_nodes()) {
            found.insert("node " + Bytes(node));
        }
    }
    return found;
}

// The reports' details only (a scope's own fields, the summary and the counts left out aside).
std::string Details(const pb::AnalyzeResult& result)
{
    std::string bytes;
    for (const pb::AnalysisReport& report : result.reports()) {
        bytes += Bytes(report.power_loops()) + Bytes(report.return_path()) + Bytes(report.too_thin());
    }
    return bytes;
}

class AnalyzeApiTest : public ::testing::Test
{
protected:
    static void SetUpTestSuite() { s_engine = std::make_unique<EngineProcess>(RepoRoot()); }
    static void TearDownTestSuite() { s_engine.reset(); }
    static std::unique_ptr<EngineProcess> s_engine; // board root: the repository
};

std::unique_ptr<EngineProcess> AnalyzeApiTest::s_engine;

TEST_F(AnalyzeApiTest, KindsNotBuiltAndScopesItCantTakeAreRefusedWithAHint)
{
    const AnalyzeSession session(s_engine->Stub(), CorpusBoards("core").front());
    for (const pb::AnalysisKind kind : {pb::ANALYSIS_KIND_IR_DROP, pb::ANALYSIS_KIND_EMC_RISK,
                                        pb::ANALYSIS_KIND_THERMAL, pb::ANALYSIS_KIND_UNSPECIFIED}) {
        const AnalyzeCall call = session.Analyze(session.Request({pb::ANALYSIS_KIND_LOOP_AREA, kind}));
        EXPECT_EQ(call.code, grpc::StatusCode::UNIMPLEMENTED) << kind;
        EXPECT_EQ(call.errorCode, "UNSUPPORTED_ANALYSIS") << kind;
        EXPECT_NE(call.hint.find("RETURN_PATH, LOOP_AREA or TOO_THIN"), std::string::npos) << call.hint;
        EXPECT_EQ(call.result.reports_size(), 0);
    }
    const AnalyzeCall none = session.Analyze(session.Request({}));
    EXPECT_EQ(none.code, grpc::StatusCode::INVALID_ARGUMENT);
    EXPECT_EQ(none.errorCode, "NO_ANALYSIS");
    pb::AnalyzeRequest heatmaps = session.Request(BuiltKinds());
    heatmaps.set_include_heatmaps(true);
    EXPECT_EQ(session.Analyze(heatmaps).errorCode, "UNSUPPORTED_FIELD");
    pb::AnalyzeRequest group = session.Request(BuiltKinds());
    group.mutable_items()->add_items()->set_group("buck");
    EXPECT_EQ(session.Analyze(group).errorCode, "REF_KIND_NOT_ALLOWED");
    pb::AnalyzeRequest unknown = session.Request(BuiltKinds());
    unknown.mutable_items()->add_items()->set_refdes("NOPE99");
    const AnalyzeCall notFound = session.Analyze(unknown);
    EXPECT_EQ(notFound.code, grpc::StatusCode::NOT_FOUND);
    EXPECT_EQ(notFound.errorCode, "UNKNOWN_REF");
    pb::AnalyzeRequest backwards = session.Request(BuiltKinds());
    backwards.mutable_region()->mutable_min()->set_x_nm(10);
    EXPECT_EQ(session.Analyze(backwards).errorCode, "BAD_REGION");
    // A kind named twice is answered once.
    const AnalyzeCall twice = session.Analyze(session.Request(
        {pb::ANALYSIS_KIND_TOO_THIN, pb::ANALYSIS_KIND_LOOP_AREA, pb::ANALYSIS_KIND_TOO_THIN}));
    ASSERT_EQ(twice.code, grpc::StatusCode::OK);
    ASSERT_EQ(twice.result.reports_size(), 2);
    EXPECT_EQ(twice.result.reports(0).kind(), pb::ANALYSIS_KIND_LOOP_AREA);
    EXPECT_EQ(twice.result.reports(1).kind(), pb::ANALYSIS_KIND_TOO_THIN);
}

// Exit check 24: every kind with full, region and items scope on each core board. A scope keeps only what the
// full answer has; a region round the whole board keeps everything; the items scope keeps what names the
// first finding's part or net. Each report carries its estimate's words. The head and journal don't move.
TEST_F(AnalyzeApiTest, EveryKindWithEveryScopeOnTheCoreBoards)
{
    for (const std::filesystem::path& board : CorpusBoards("core")) {
        SCOPED_TRACE(board.filename().string());
        const AnalyzeSession session(s_engine->Stub(), board);
        const AnalyzeCall full = session.Analyze(Everything(session, board));
        ASSERT_EQ(full.code, grpc::StatusCode::OK) << full.errorCode;
        ASSERT_EQ(full.result.reports_size(), 3);
        EXPECT_EQ(full.result.scope(), pb::CHECK_SCOPE_FULL);
        EXPECT_EQ(full.result.by_kind_size(), 0); // no map on the wire (B37)
        for (const pb::AnalysisReport& report : full.result.reports()) {
            EXPECT_FALSE(report.estimate().empty());
            EXPECT_FALSE(report.cant_know().empty());
            EXPECT_FALSE(report.heuristics().empty());
            EXPECT_FALSE(report.summary().empty());
            EXPECT_EQ(report.left_out_by_scope(), 0);
        }
        const std::set<std::string> all = Findings(full.result);

        pb::AnalyzeRequest whole = Everything(session, board);
        whole.mutable_region()->mutable_min()->set_x_nm(-10'000'000'000);
        whole.mutable_region()->mutable_min()->set_y_nm(-10'000'000'000);
        whole.mutable_region()->mutable_max()->set_x_nm(10'000'000'000);
        whole.mutable_region()->mutable_max()->set_y_nm(10'000'000'000);
        const AnalyzeCall wholeCall = session.Analyze(whole);
        ASSERT_EQ(wholeCall.code, grpc::StatusCode::OK);
        EXPECT_EQ(wholeCall.result.scope(), pb::CHECK_SCOPE_REGION);
        EXPECT_EQ(Details(wholeCall.result), Details(full.result));

        // A small region round the first gap's middle, or the board's top-left corner if it has none.
        pb::AnalyzeRequest small = Everything(session, board);
        pb::Vec2 at = small.region().min();
        const pb::ReturnPathReport& path = full.result.reports(0).return_path();
        if (path.gaps_size() > 0) {
            at = path.gaps(0).middle();
        }
        small.mutable_region()->mutable_min()->set_x_nm(at.x_nm() - 100'000);
        small.mutable_region()->mutable_min()->set_y_nm(at.y_nm() - 100'000);
        small.mutable_region()->mutable_max()->set_x_nm(at.x_nm() + 100'000);
        small.mutable_region()->mutable_max()->set_y_nm(at.y_nm() + 100'000);
        const AnalyzeCall smallCall = session.Analyze(small);
        ASSERT_EQ(smallCall.code, grpc::StatusCode::OK);
        const std::set<std::string> inSmall = Findings(smallCall.result);
        EXPECT_TRUE(std::ranges::includes(all, inSmall));
        if (path.gaps_size() > 0) {
            EXPECT_TRUE(inSmall.contains("gap " + Bytes(path.gaps(0))));
        }

        // Items: the first hot loop's chip (else the first decoupling capacitor) and the first gap's net.
        pb::AnalyzeRequest items = Everything(session, board);
        const pb::PowerLoopsReport& loops = full.result.reports(1).power_loops();
        if (loops.hot_loops_size() > 0) {
            items.mutable_items()->add_items()->set_refdes(loops.hot_loops(0).ic());
        } else if (loops.decoupling_loops_size() > 0) {
            items.mutable_items()->add_items()->set_refdes(loops.decoupling_loops(0).capacitor());
        }
        if (path.gaps_size() > 0) {
            items.mutable_items()->add_items()->set_net(path.gaps(0).net());
        }
        if (items.items().items_size() == 0) {
            continue; // nothing to name on this board
        }
        const AnalyzeCall itemsCall = session.Analyze(items);
        ASSERT_EQ(itemsCall.code, grpc::StatusCode::OK) << itemsCall.errorCode;
        EXPECT_EQ(itemsCall.result.scope(), pb::CHECK_SCOPE_ITEMS);
        const std::set<std::string> named = Findings(itemsCall.result);
        EXPECT_TRUE(std::ranges::includes(all, named));
        if (loops.hot_loops_size() > 0) {
            EXPECT_TRUE(named.contains("loop " + Bytes(loops.hot_loops(0))));
        }
        if (path.gaps_size() > 0) {
            EXPECT_TRUE(named.contains("gap " + Bytes(path.gaps(0))));
        }
        EXPECT_EQ(itemsCall.result.revision(), full.result.revision()); // it reads only
    }
}

// The slow return-path findings are counted and summed in one line unless asked for; the likely fast come
// first either way.
TEST_F(AnalyzeApiTest, LikelyFastFirstAndTheOthersSummedUnlessAsked)
{
    const AnalyzeSession session(s_engine->Stub(), OneAirMax());
    const AnalyzeCall summed = session.Analyze(session.Request({pb::ANALYSIS_KIND_RETURN_PATH}));
    ASSERT_EQ(summed.code, grpc::StatusCode::OK);
    const pb::ReturnPathReport& path = summed.result.reports(0).return_path();
    EXPECT_EQ(path.gaps_size(), path.likely_fast_gaps());
    EXPECT_EQ(path.gap_count(), path.likely_fast_gaps() + path.slow_gaps_not_listed());
    EXPECT_GT(path.slow_gaps_not_listed(), 0);
    EXPECT_FALSE(path.slow_summary().empty());
    std::cout << "One-Air-Max return path as the caller sees it: " << summed.result.summary() << "\n"
              << summed.result.reports(0).return_path().ShortDebugString() << "\n";
    pb::AnalyzeRequest asked = session.Request({pb::ANALYSIS_KIND_RETURN_PATH});
    asked.set_list_slow_findings(true);
    const pb::ReturnPathReport listed = session.Analyze(asked).result.reports(0).return_path();
    EXPECT_EQ(listed.gaps_size(), path.gap_count());
    EXPECT_EQ(listed.slow_gaps_not_listed(), 0);
    EXPECT_TRUE(listed.slow_summary().empty());
    const auto isFast = [](const pb::PlaneGap& gap) { return !gap.likely_fast().empty(); };
    EXPECT_TRUE(std::ranges::is_partitioned(listed.gaps(), isFast));
    for (int k = 0; k < path.gaps_size(); ++k) {
        EXPECT_EQ(Bytes(listed.gaps(k)), Bytes(path.gaps(k)));
    }
}

// The same answer, byte for byte, from a second engine process; and One-Air-Max's time for each kind.
TEST_F(AnalyzeApiTest, TwoProcessesGiveTheSameBytes)
{
    EngineProcess second(RepoRoot());
    for (const std::filesystem::path& board : CorpusBoards("core")) {
        SCOPED_TRACE(board.filename().string());
        const AnalyzeSession here(s_engine->Stub(), board);
        const AnalyzeSession there(second.Stub(), board);
        const AnalyzeCall one = here.Analyze(Everything(here, board)); // the session's first: copper read
        const AnalyzeCall two = there.Analyze(Everything(there, board));
        ASSERT_EQ(one.code, grpc::StatusCode::OK);
        ASSERT_EQ(two.code, grpc::StatusCode::OK);
        EXPECT_EQ(Bytes(one.result), Bytes(two.result));
        EXPECT_EQ(one.result.SerializeAsString(), two.result.SerializeAsString());
        if (board != OneAirMax()) {
            continue;
        }
        std::cout
            << "One-Air-Max, every kind, the session's first Analyze (its copper and pads read) over gRPC: "
            << one.ms << " ms\n";
        for (const pb::AnalysisKind kind : BuiltKinds()) {
            pb::AnalyzeRequest request = Everything(here, board);
            request.clear_kinds();
            request.add_kinds(kind);
            const double first = here.Analyze(request).ms;
            constexpr int k_rounds = 5;
            std::vector<double> times;
            times.reserve(k_rounds);
            for (int k = 0; k < k_rounds; ++k) {
                times.push_back(here.Analyze(request).ms);
            }
            std::ranges::sort(times);
            std::cout << "One-Air-Max " << pb::AnalysisKind_Name(kind) << " over gRPC: first " << first
                      << " ms, median of 5 more " << times[2] << " ms\n";
        }
    }
}

} // namespace
