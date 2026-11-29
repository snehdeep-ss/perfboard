// End-to-end (M5-T18): Analyze's full answer over gRPC equals what `perfboard-engine hello --no-drc` prints
// for the same board (the power_loops, return_path and too_thin blocks), on the core boards (One-Air-Max with
// its switch-node currents) and the planted too-thin board with its currents: the same findings in the same
// order where `hello` prints them. `hello` lists the return path's gaps and changes worst first and prints
// the first 20; Analyze lists the likely fast first, so the order is compared as that: Analyze's list, kept
// to the ones `hello` printed, is `hello`'s list with the likely fast moved to the front (in their order).
// Lengths: `hello` prints mm as nm / 1e6, worked the same here, so they compare exactly.

#include "AnalyzeCalls.hpp"
#include "EngineProcess.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::e2e::AnalyzeSession;
using perfboard::e2e::BuiltKinds;
using perfboard::e2e::EngineBinary;
using perfboard::e2e::EngineProcess;
using perfboard::e2e::RepoRoot;

double Mm(const std::int64_t nm)
{
    return static_cast<double>(nm) / 1e6; // as `hello` prints it
}

nlohmann::json Hello(const std::filesystem::path& board, const std::filesystem::path& currents)
{
    std::string command = EngineBinary().string() + " hello '" + board.string() + "' --no-drc";
    if (!currents.empty()) {
        command += " --currents '" + currents.string() + "'";
    }
    command += " 2>/dev/null";
    // NOLINTNEXTLINE(cert-env33-c): runs our own engine binary on our own paths (no outside input)
    const std::unique_ptr<FILE, int (*)(FILE*)> pipe(popen(command.c_str(), "r"), pclose);
    std::string output;
    std::array<char, 4096> buffer{};
    while (pipe && fgets(buffer.data(), static_cast<int>(buffer.size()), pipe.get()) != nullptr) {
        output += buffer.data();
    }
    return nlohmann::json::parse(output);
}

void ExpectLoop(const nlohmann::json& hello, const pb::PowerLoop& loop)
{
    EXPECT_EQ(hello.at("capacitor"), loop.capacitor());
    EXPECT_EQ(hello.at("capacitor_value"), loop.capacitor_value());
    EXPECT_EQ(hello.at("ic_pin"), loop.ic_pin());
    EXPECT_EQ(hello.at("ic_ground"), loop.ic_ground());
    EXPECT_EQ(hello.at("length_mm").get<double>(), Mm(loop.length_nm()));
    EXPECT_EQ(hello.at("to_pin_mm").get<double>(), Mm(loop.to_pin_nm()));
    EXPECT_EQ(hello.at("from_ground_mm").get<double>(), Mm(loop.from_ground_nm()));
    EXPECT_EQ(hello.at("pad_gap_mm").get<double>(), Mm(loop.pad_gap_nm()));
    EXPECT_EQ(hello.at("area_no_plane_mm2").get<double>(), loop.area_no_plane_mm2());
}

void ExpectPowerLoops(const nlohmann::json& hello, const pb::PowerLoopsReport& loops)
{
    ASSERT_EQ(hello.at("hot_loops").size(), static_cast<std::size_t>(loops.hot_loops_size()));
    for (int k = 0; k < loops.hot_loops_size(); ++k) {
        const nlohmann::json& one = hello.at("hot_loops").at(static_cast<std::size_t>(k));
        const pb::HotLoop& hot = loops.hot_loops(k);
        EXPECT_EQ(one.at("ic"), hot.ic());
        EXPECT_EQ(one.at("switch_net"), hot.switch_net());
        EXPECT_EQ(one.at("kind"), hot.kind());
        EXPECT_EQ(one.at("switch_node_mm").get<double>(), Mm(hot.switch_node_nm()));
        EXPECT_EQ(one.at("candidates").get<int>(), hot.candidates());
        EXPECT_EQ(one.at("why"), hot.why());
        EXPECT_EQ(one.contains("loop"), hot.has_loop());
        if (hot.has_loop()) {
            ExpectLoop(one.at("loop"), hot.loop());
        }
    }
    ASSERT_EQ(hello.at("decoupling_loops").size(), static_cast<std::size_t>(loops.decoupling_loops_size()));
    for (int k = 0; k < loops.decoupling_loops_size(); ++k) {
        ExpectLoop(hello.at("decoupling_loops").at(static_cast<std::size_t>(k)), loops.decoupling_loops(k));
    }
    EXPECT_EQ(hello.at("hot_loop_total_mm").get<double>(), Mm(loops.hot_loop_total_nm()));
    EXPECT_EQ(hello.at("switch_node_total_mm").get<double>(), Mm(loops.switch_node_total_nm()));
    EXPECT_EQ(hello.at("decoupling_total_mm").get<double>(), Mm(loops.decoupling_total_nm()));
}

// A gap or a layer change by what `hello` prints of it.
std::string GapKey(const std::string& net, const std::string& layer, const double x, const double y,
                   const double length)
{
    return net + "|" + layer + "|" + std::to_string(x) + "|" + std::to_string(y) + "|" +
           std::to_string(length);
}

void ExpectReturnPath(const nlohmann::json& hello, const pb::ReturnPathReport& path)
{
    EXPECT_EQ(hello.at("gap_count").get<int>(), path.gap_count());
    EXPECT_EQ(hello.at("likely_fast_gaps").get<int>(), path.likely_fast_gaps());
    EXPECT_EQ(hello.at("gaps_with_far_plane").get<int>(), path.gaps_with_far_plane());
    EXPECT_EQ(hello.at("layer_change_count").get<int>(), path.layer_change_count());
    EXPECT_EQ(hello.at("likely_fast_changes").get<int>(), path.likely_fast_changes());
    EXPECT_EQ(hello.at("signal_pieces").get<int>(), path.signal_pieces());
    EXPECT_EQ(hello.at("pieces_with_no_plane").get<int>(), path.pieces_with_no_plane());
    EXPECT_EQ(hello.at("signal_vias_changing").get<int>(), path.signal_vias_changing());
    EXPECT_EQ(hello.at("vias_with_no_plane_near").get<int>(), path.vias_with_no_plane_near());
    EXPECT_EQ(hello.at("plane_zones_unfilled").get<int>(), path.plane_zones_unfilled());
    EXPECT_EQ(hello.at("unknown_nets").size(), static_cast<std::size_t>(path.unknown_nets_size()));
    // The gaps `hello` printed, likely fast moved to the front, against Analyze's list kept to them.
    std::vector<std::string> expected;
    std::vector<std::string> printedSlow;
    for (const nlohmann::json& gap : hello.at("gaps")) {
        const std::string key =
            GapKey(gap.at("net"), gap.at("layer"), gap.at("start_mm").at(0).get<double>(),
                   gap.at("start_mm").at(1).get<double>(), gap.at("length_mm").get<double>()) +
            "|" + gap.at("why").get<std::string>();
        (gap.at("likely_fast").get<std::string>().empty() ? printedSlow : expected).push_back(key);
    }
    expected.insert(expected.end(), printedSlow.begin(), printedSlow.end());
    std::vector<std::string> listed;
    for (const pb::PlaneGap& gap : path.gaps()) {
        const std::string key = GapKey(gap.net(), gap.layer(), Mm(gap.start().x_nm()), Mm(gap.start().y_nm()),
                                       Mm(gap.length_nm())) +
                                "|" + gap.why();
        if (std::ranges::find(expected, key) != expected.end()) {
            listed.push_back(key);
        }
    }
    EXPECT_EQ(listed, expected);
    // The layer changes the same way, by net, place and the nearest return.
    std::vector<std::string> changesExpected;
    std::vector<std::string> changesSlow;
    for (const nlohmann::json& change : hello.at("layer_changes")) {
        const std::string key =
            GapKey(change.at("net"), change.at("from"), change.at("at_mm").at(0).get<double>(),
                   change.at("at_mm").at(1).get<double>(), 0.0) +
            "|" + change.at("why").get<std::string>();
        (change.at("likely_fast").get<std::string>().empty() ? changesSlow : changesExpected).push_back(key);
    }
    changesExpected.insert(changesExpected.end(), changesSlow.begin(), changesSlow.end());
    std::vector<std::string> changesListed;
    for (const pb::ReturnLayerChange& change : path.layer_changes()) {
        const std::string key =
            GapKey(change.net(), change.from_layer(), Mm(change.at().x_nm()), Mm(change.at().y_nm()), 0.0) +
            "|" + change.why();
        if (std::ranges::find(changesExpected, key) != changesExpected.end()) {
            changesListed.push_back(key);
        }
    }
    EXPECT_EQ(changesListed, changesExpected);
}

void ExpectTooThin(const nlohmann::json& hello, const pb::TooThinReport& thin)
{
    EXPECT_EQ(hello.at("too_thin_count").get<int>(), thin.too_thin_count());
    EXPECT_EQ(hello.at("covered_count").get<int>(), thin.covered_count());
    EXPECT_EQ(hello.at("wide_enough_count").get<int>(), thin.wide_enough_count());
    EXPECT_EQ(hello.at("not_checked_count").get<int>(), thin.not_checked_count());
    EXPECT_EQ(hello.at("nets_with_no_current_count").get<int>(), thin.nets_with_no_current_size());
    for (std::size_t k = 0; k < hello.at("nets_with_no_current").size(); ++k) {
        EXPECT_EQ(hello.at("nets_with_no_current").at(k), thin.nets_with_no_current(static_cast<int>(k)));
    }
    EXPECT_EQ(hello.at("given_not_on_board").size(),
              static_cast<std::size_t>(thin.given_not_on_board_size()));
    ASSERT_EQ(hello.at("checks").size(), static_cast<std::size_t>(thin.checks_size()));
    for (int k = 0; k < thin.checks_size(); ++k) {
        const nlohmann::json& one = hello.at("checks").at(static_cast<std::size_t>(k));
        const pb::TrackWidthCheck& check = thin.checks(k);
        EXPECT_EQ(one.at("net"), check.net());
        EXPECT_EQ(one.at("layer"), check.layer());
        EXPECT_EQ(one.at("verdict"), check.verdict());
        EXPECT_EQ(one.at("needed_width_nm").is_null(), !check.has_needed_width_nm());
        if (check.has_needed_width_nm()) {
            EXPECT_EQ(one.at("needed_width_nm").get<std::int64_t>(), check.needed_width_nm());
        }
        EXPECT_EQ(one.at("thin_tracks_count").get<int>(), check.thin_tracks_size());
        EXPECT_EQ(one.at("narrowest").at("width_mm").get<double>(), Mm(check.narrowest().width_nm()));
        EXPECT_EQ(one.at("why"), check.why());
    }
    ASSERT_EQ(hello.at("switch_nodes").size(), static_cast<std::size_t>(thin.switch_nodes_size()));
    for (int k = 0; k < thin.switch_nodes_size(); ++k) {
        const nlohmann::json& one = hello.at("switch_nodes").at(static_cast<std::size_t>(k));
        EXPECT_EQ(one.at("ic"), thin.switch_nodes(k).ic());
        EXPECT_EQ(one.at("routed_mm").get<double>(), Mm(thin.switch_nodes(k).routed_nm()));
        EXPECT_EQ(one.at("tracks").get<int>(), thin.switch_nodes(k).tracks());
        EXPECT_EQ(one.at("vias").get<int>(), thin.switch_nodes(k).vias());
    }
}

TEST(AnalyzeHelloTest, TheFullAnswerIsWhatHelloPrints)
{
    EngineProcess engine(RepoRoot());
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> boards; // a board and its currents
    for (const std::filesystem::path& board : perfboard::e2e::CorpusBoards("core")) {
        boards.emplace_back(board, board.filename() == "One-Air-Max.kicad_pcb"
                                       ? RepoRoot() / "tests/boards/too-thin/one-air-max-currents.json"
                                       : std::filesystem::path());
    }
    boards.emplace_back(RepoRoot() / "tests/boards/too-thin/too-thin.kicad_pcb",
                        RepoRoot() / "tests/boards/too-thin/currents.json");
    for (const auto& [board, currents] : boards) {
        SCOPED_TRACE(board.filename().string());
        const nlohmann::json hello = Hello(board, currents);
        const AnalyzeSession session(engine.Stub(), board);
        pb::AnalyzeRequest request = session.Request(BuiltKinds());
        request.set_list_slow_findings(true);
        if (!currents.empty()) {
            for (const pb::NetCurrent& current : perfboard::e2e::ReadCurrentsFile(currents)) {
                *request.add_currents() = current;
            }
        }
        const perfboard::e2e::AnalyzeCall call = session.Analyze(request);
        ASSERT_EQ(call.code, grpc::StatusCode::OK) << call.errorCode;
        ASSERT_EQ(call.result.reports_size(), 3);
        ExpectReturnPath(hello.at("return_path"), call.result.reports(0).return_path());
        ExpectPowerLoops(hello.at("power_loops"), call.result.reports(1).power_loops());
        ExpectTooThin(hello.at("too_thin"), call.result.reports(2).too_thin());
    }
}

} // namespace
