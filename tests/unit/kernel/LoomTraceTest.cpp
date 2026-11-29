// Tests for Loom's trace (M7b-T2; perfboard/kernel/LoomTrace.hpp): a line's JSON text, the file it writes,
// and what it says stands round a pad, on a small model board; since M7c (BACKLOG B438) the lines that name
// each via's maker and what stands at the end, on a small store. No KiCad.

#include "perfboard/kernel/LoomTrace.hpp"

#include "perfboard/model/BoardBuilder.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <tuple>
#include <unistd.h>
#include <vector>

namespace {

using namespace perfboard;
using core::Nm;
using kernel::LoomTrace;
using kernel::TraceLine;

model::Point Mm(const double x, const double y)
{
    return {Nm(static_cast<std::int64_t>(x * 1e6)), Nm(static_cast<std::int64_t>(y * 1e6))};
}

// A file of its own for one test, removed when the test ends.
class TraceFile
{
public:
    explicit TraceFile(const std::string& name)
        : m_path(std::filesystem::temp_directory_path() /
                 ("perfboard-trace-" + std::to_string(::getpid()) + "-" + name + ".jsonl"))
    {
        std::filesystem::remove(m_path);
    }
    ~TraceFile() { std::filesystem::remove(m_path); }
    TraceFile(const TraceFile&) = delete;
    TraceFile& operator=(const TraceFile&) = delete;
    TraceFile(TraceFile&&) = delete;
    TraceFile& operator=(TraceFile&&) = delete;

    [[nodiscard]] const std::filesystem::path& GetPathConst() const { return m_path; }

    [[nodiscard]] std::vector<std::string> Lines() const
    {
        std::ifstream in(m_path);
        std::vector<std::string> lines;
        for (std::string line; std::getline(in, line);) {
            lines.push_back(line);
        }
        return lines;
    }

private:
    std::filesystem::path m_path;
};

} // namespace

TEST(LoomTraceTest, ALineKeepsItsKeysInOrder)
{
    const std::vector<std::uint32_t> left{3, 7};
    const std::vector<std::string> nets{"GND", "+5V"};
    TraceLine inner;
    inner.AddText("pad", "U5.17").AddInt("gap_nm", -2);
    TraceLine line("try");
    line.AddInt("c", 12)
        .AddFlag("found", true)
        .AddMs("ms", 1.23456)
        .AddInts("left", left)
        .AddTexts("nets", nets)
        .AddObject("pad", inner)
        .AddObjects("near", std::vector<TraceLine>{inner, TraceLine()});
    EXPECT_EQ(line.GetText(), "{\"ev\":\"try\",\"c\":12,\"found\":true,\"ms\":1.235,\"left\":[3,7],"
                              "\"nets\":[\"GND\",\"+5V\"],\"pad\":{\"pad\":\"U5.17\",\"gap_nm\":-2},"
                              "\"near\":[{\"pad\":\"U5.17\",\"gap_nm\":-2},{}]}");
    EXPECT_EQ(TraceLine().GetText(), "{}");
    EXPECT_EQ(TraceLine().AddInts("none", {}).GetText(), "{\"none\":[]}");
}

TEST(LoomTraceTest, TextIsEscapedAsJsonAsks)
{
    EXPECT_EQ(kernel::JsonQuoted("Net-(LED2-A)"), "\"Net-(LED2-A)\"");
    EXPECT_EQ(kernel::JsonQuoted("a\"b\\c"), "\"a\\\"b\\\\c\"");
    EXPECT_EQ(kernel::JsonQuoted("x\ny\tz\r"), "\"x\\ny\\tz\\r\"");
    EXPECT_EQ(kernel::JsonQuoted(std::string("\x01", 1)), "\"\\u0001\"");
    EXPECT_EQ(kernel::JsonQuoted("µ"), "\"µ\""); // UTF-8 passes as it is
}

TEST(LoomTraceTest, LinesAreAddedAtTheFileEnd)
{
    const TraceFile file("lines");
    {
        LoomTrace trace(file.GetPathConst());
        trace.Write(TraceLine("route").AddInt("connections", 2));
    }
    {
        LoomTrace trace(file.GetPathConst()); // a second route in the same run adds its lines
        trace.Write(TraceLine("route").AddInt("connections", 3));
    }
    EXPECT_EQ(file.Lines(), (std::vector<std::string>{"{\"ev\":\"route\",\"connections\":2}",
                                                      "{\"ev\":\"route\",\"connections\":3}"}));
}

// The trace never costs a route: a file it can't open stops the trace (said once on stderr), nothing throws,
// and later lines are dropped.
TEST(LoomTraceTest, AFileThatCantBeWrittenStopsOnlyTheTrace)
{
    LoomTrace trace(std::filesystem::path("/nonexistent-folder-perfboard/trace.jsonl"));
    EXPECT_TRUE(trace.HasFailed());
    trace.Write(TraceLine("route"));
    trace.Flush();
    EXPECT_TRUE(trace.HasFailed());
}

// A failure the caller catches (Fail) ends the trace with one last line, and nothing after it.
TEST(LoomTraceTest, AFailureEndsTheTraceWithItsReason)
{
    const TraceFile file("fail");
    {
        LoomTrace trace(file.GetPathConst());
        trace.Write(TraceLine("route"));
        trace.Fail("the look failed");
        trace.Fail("again");
        trace.Write(TraceLine("kicad_left"));
        EXPECT_TRUE(trace.HasFailed());
    }
    EXPECT_EQ(file.Lines(), (std::vector<std::string>{R"({"ev":"route"})",
                                                      R"({"ev":"trace_failed","why":"the look failed"})"}));
}

// `--loom-trace` empties its file: never the board or the request file, nor a file with other text in it.
TEST(LoomTraceTest, OnlyATraceOrANewFileMayBeEmptied)
{
    const TraceFile board("board");
    const TraceFile requests("requests");
    const TraceFile old("old");
    const TraceFile empty("empty");
    const TraceFile missing("missing");
    std::ofstream(board.GetPathConst()) << "(kicad_pcb (version 1))\n";
    std::ofstream(requests.GetPathConst()) << R"({"route": {}})" << "\n";
    std::ofstream(old.GetPathConst()) << R"({"ev":"route","connections":2})" << "\n";
    std::ofstream(empty.GetPathConst()) << "";
    const std::vector<std::filesystem::path> inputs{board.GetPathConst(), requests.GetPathConst()};
    EXPECT_TRUE(kernel::TraceFileProblem(board.GetPathConst(), inputs).has_value());
    EXPECT_TRUE(kernel::TraceFileProblem(requests.GetPathConst(), inputs).has_value());
    const TraceFile other("other");
    std::ofstream(other.GetPathConst()) << "some notes\n";
    EXPECT_TRUE(kernel::TraceFileProblem(other.GetPathConst(), inputs).has_value());
    EXPECT_FALSE(kernel::TraceFileProblem(old.GetPathConst(), inputs).has_value());
    EXPECT_FALSE(kernel::TraceFileProblem(empty.GetPathConst(), inputs).has_value());
    EXPECT_FALSE(kernel::TraceFileProblem(missing.GetPathConst(), inputs).has_value());
}

// A part U1 at (10, 10) mm with pads 1 (net A) at its centre and 2 (net B) 1 mm right of it; a part R1 with
// pad 1 (net A) 0.6 mm left of U1's pad 1 and pad 2 (net C) on the back only, right on top of it. Every pad's
// copper is 0.4 x 0.4 mm.
TEST(LoomTraceTest, PadsNearAreOtherNetsOnTheSameLayersNearestFirst)
{
    model::BoardBuilder builder({"A", "B", "C"});
    const auto addPart = [&builder](const std::string& refdes, const model::Point at) {
        model::PartInput part;
        part.id = "id-" + refdes;
        part.refdes = refdes;
        part.pose = {at, 0.0, 1.0, 1.0};
        part.courtyard = model::Box{Mm(-2, -2), Mm(2, 2)};
        return builder.AddPart(part);
    };
    const auto addPad = [&builder](const model::PartIndex part, const model::Point lib,
                                   const std::uint32_t net, const std::string& number) {
        model::PadInput pad{part, lib, model::NetIndex{net}, std::nullopt};
        pad.number = number;
        return builder.AddPad(pad);
    };
    const model::PartIndex u1 = addPart("U1", Mm(10, 10)); // each part's pads right after it
    const model::PadIndex u1p1 = addPad(u1, Mm(0, 0), 0, "1");
    const model::PadIndex u1p2 = addPad(u1, Mm(1, 0), 1, "2");
    const model::PartIndex r1 = addPart("R1", Mm(9.4, 10));
    const model::PadIndex r1p1 = addPad(r1, Mm(0, 0), 0, "1");
    const model::PadIndex r1p2 = addPad(r1, Mm(0.6, 0), 2, "2");
    const model::Board board = builder.Build();
    model::RoutingFacts facts;
    // Each pad's copper in its part's own frame.
    facts.padLibCopper = {model::Box{Mm(-0.2, -0.2), Mm(0.2, 0.2)}, model::Box{Mm(0.8, -0.2), Mm(1.2, 0.2)},
                          model::Box{Mm(-0.2, -0.2), Mm(0.2, 0.2)}, model::Box{Mm(0.4, -0.2), Mm(0.8, 0.2)}};
    facts.padCopperLayers = {1U, 1U, 1U, 4U}; // R1's pad 2 on another layer

    EXPECT_EQ(kernel::TracePadName(board, u1p2), "U1.2");
    EXPECT_EQ(kernel::TracePadName(board, r1p2), "R1.2");
    // From U1's pad 1: U1's pad 2 (0.6 mm apart); R1's pad 1 is the same net, R1's pad 2 on another layer.
    EXPECT_EQ(kernel::PadsNear(board, facts, u1p1, 1'000'000),
              (std::vector<kernel::NearPad>{{u1p2, 600'000}}));
    EXPECT_TRUE(kernel::PadsNear(board, facts, u1p1, 500'000).empty());
    // From R1's pad 1: U1's pad 2 (0.6 + 0.6 mm between the boxes' edges).
    EXPECT_EQ(kernel::PadsNear(board, facts, r1p1, 2'000'000),
              (std::vector<kernel::NearPad>{{u1p2, 1'200'000}}));
    static_cast<void>(r1p2);
}

// M7c (BACKLOG B438): the lines that name each via's maker, on a 20 x 10 mm board with net A's pads at (2, 5)
// and (18, 5) mm and net B's at (10, 1) and (10, 9), each a 0.4 mm square on F.Cu. Net A's copper goes down
// to B.Cu at x 8 and back up at x 12; B's is not drawn.
namespace {

struct ViaBoard
{
    ViaBoard() : board(Build()), facts(Facts(board)) {}

    model::Board board;
    model::RoutingFacts facts;

    static model::Board Build()
    {
        model::BoardBuilder builder({"A", "B"});
        const std::vector<std::tuple<std::string, double, double, std::uint32_t>> pads = {
            {"P1", 2.0, 5.0, 0}, {"P2", 18.0, 5.0, 0}, {"Q1", 10.0, 1.0, 1}, {"Q2", 10.0, 9.0, 1}};
        for (const auto& [refdes, x, y, net] : pads) {
            model::PartInput part;
            part.id = "id-" + refdes;
            part.refdes = refdes;
            part.pose = {Mm(x, y), 0.0, 1.0, 1.0};
            part.courtyard = model::Box{Mm(-1, -1), Mm(1, 1)};
            model::PadInput pad{builder.AddPart(part), Mm(0, 0), model::NetIndex{net}, std::nullopt};
            pad.number = "1";
            builder.AddPad(pad);
        }
        return builder.Build();
    }

    static model::RoutingFacts Facts(const model::Board& board)
    {
        model::RoutingFacts facts;
        facts.padLibCopper.assign(board.PadCount(), model::Box{Mm(-0.2, -0.2), Mm(0.2, 0.2)});
        facts.padCopperLayers.assign(board.PadCount(), 1U); // F.Cu
        facts.copperLayers = {{0, "F.Cu", false}, {2, "B.Cu", false}};
        return facts;
    }
};

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the net, the layer, then the two ends
solvers::SearchCopper TrackOf(const std::uint32_t net, const std::size_t layer, const model::Point a,
                              const model::Point b)
{
    solvers::SearchCopper track;
    track.net = model::NetIndex{net};
    track.layer = layer;
    track.a = a;
    track.b = b;
    track.widthNm = Nm(200'000);
    return track;
}

solvers::SearchCopper ViaOf(const std::uint32_t net, const model::Point at, const bool isLocked = false)
{
    solvers::SearchCopper via;
    via.kind = solvers::CopperKind::k_Via;
    via.net = model::NetIndex{net};
    via.a = at;
    via.b = at;
    via.widthNm = Nm(600'000);
    via.drillNm = Nm(300'000);
    via.isLocked = isLocked;
    return via;
}

} // namespace

TEST(LoomTraceTest, ATrysNewViasAreTheViasAmongWhatItWrote)
{
    const ViaBoard hand;
    solvers::RouteCopper store(hand.board, hand.facts);
    const std::vector<solvers::PieceId> written = {
        store.Add(TrackOf(0, 0, Mm(2, 5), Mm(8, 5)), 0), store.Add(ViaOf(0, Mm(8, 5)), 0),
        store.Add(TrackOf(0, 1, Mm(8, 5), Mm(12, 5)), 0), store.Add(ViaOf(0, Mm(12, 5)), 0),
        store.Add(TrackOf(0, 0, Mm(12, 5), Mm(18, 5)), 0)};

    EXPECT_EQ(kernel::TraceViaIds(store, written), (std::vector<std::uint32_t>{1, 3}));
    EXPECT_TRUE(kernel::TraceViaIds(store, {}).empty());
}

TEST(LoomTraceTest, AViaTheFallbackPutsBackOnItsOwnSpotIsTheOldOne)
{
    const ViaBoard hand;
    solvers::RouteCopper store(hand.board, hand.facts);
    const solvers::PieceId track = store.Add(TrackOf(0, 0, Mm(2, 5), Mm(8, 5)), 0);
    const solvers::PieceId oldVia = store.Add(ViaOf(0, Mm(8, 5)), 0);
    const solvers::PieceId movedVia = store.Add(ViaOf(0, Mm(12, 5)), 0);
    const std::vector<solvers::PieceId> out = {track, oldVia, movedVia};
    for (const solvers::PieceId piece : out) {
        store.Remove(piece);
    }
    // KiCad's router's copy of the net, in: the same track and the via at (8, 5); the other via moved.
    const std::vector<solvers::PieceId> in = {store.Add(TrackOf(0, 0, Mm(2, 5), Mm(8, 5))),
                                              store.Add(ViaOf(0, Mm(8, 5))), store.Add(ViaOf(0, Mm(13, 5)))};

    const kernel::SwappedVias vias = kernel::TraceSwappedVias(store, out, in);

    EXPECT_EQ(vias.same, (std::vector<std::uint32_t>{oldVia.value, in[1].value}));
    EXPECT_EQ(vias.fresh, (std::vector<std::uint32_t>{in[2].value}));
}

TEST(LoomTraceTest, TheFinalLinesNameEveryViaThatStandsAndEachConnectionsChain)
{
    const ViaBoard hand;
    solvers::RouteCopper store(hand.board, hand.facts);
    static_cast<void>(store.Add(ViaOf(1, Mm(5, 8), true))); // the board's own: left out
    static_cast<void>(store.Add(TrackOf(0, 0, Mm(2, 5), Mm(8, 5)), 0));
    const solvers::PieceId down = store.Add(ViaOf(0, Mm(8, 5)), 0);
    static_cast<void>(store.Add(TrackOf(0, 1, Mm(8, 5), Mm(12, 5)), 0));
    const solvers::PieceId up = store.Add(ViaOf(0, Mm(12, 5))); // made for no connection (the fallback)
    static_cast<void>(store.Add(TrackOf(0, 0, Mm(12, 5), Mm(18, 5)), 0));
    const std::vector<std::string> nets = {"A", "B"};

    std::vector<std::string> texts;
    for (const TraceLine& line : kernel::TraceFinalVias(store, nets)) {
        texts.push_back(line.GetText());
    }
    EXPECT_EQ(texts,
              (std::vector<std::string>{
                  R"({"ev":"final_via","id":2,"net":"A","x_nm":8000000,"y_nm":5000000,"made_for":0})",
                  R"({"ev":"final_via","id":4,"net":"A","x_nm":12000000,"y_nm":5000000,"made_for":-1})"}));

    const solvers::Connection joined{model::NetIndex{0}, model::PadIndex{0}, model::PadIndex{1}};
    const solvers::Connection open{model::NetIndex{1}, model::PadIndex{2}, model::PadIndex{3}};
    const std::string chain = std::string(R"("chain_vias":[)") + std::to_string(down.value) + "," +
                              std::to_string(up.value) + R"(],"chain_came_on":["F.Cu","B.Cu"])";
    TraceLine first("final");
    EXPECT_EQ(kernel::AddFinal(first, store, hand.facts, joined, true, 3).GetText(),
              R"({"ev":"final","state":"joined",)" + chain + R"(,"planned_vias":3})");
    TraceLine second("final");
    EXPECT_EQ(kernel::AddFinal(second, store, hand.facts, open, true, 0).GetText(),
              R"({"ev":"final","state":"left","chain_vias":[],"chain_came_on":[],"planned_vias":0})");
    TraceLine third("final");
    EXPECT_EQ(kernel::AddFinal(third, store, hand.facts, open, false, 0).GetText(),
              R"({"ev":"final","state":"not_tried","chain_vias":[],"chain_came_on":[],"planned_vias":0})");
    TraceLine fourth("final"); // not tried, but other copper joins its pads
    EXPECT_EQ(kernel::AddFinal(fourth, store, hand.facts, joined, false, 0).GetText(),
              R"({"ev":"final","state":"joined",)" + chain + R"(,"planned_vias":0})");
}

// A via of the board's own (locked) on a connection's chain: left out of the chain's vias, as it is left out
// of the `final_via` lines and the tracks, so the reader never meets a number with no `final_via` line. The
// Loom via after it came along B.Cu.
TEST(LoomTraceTest, ABoardsOwnViaOnAChainIsLeftOutOfItsVias)
{
    const ViaBoard hand;
    solvers::RouteCopper store(hand.board, hand.facts);
    static_cast<void>(store.Add(TrackOf(0, 0, Mm(2, 5), Mm(6, 5)), 0));
    static_cast<void>(store.Add(ViaOf(0, Mm(6, 5), true)));
    static_cast<void>(store.Add(TrackOf(0, 1, Mm(6, 5), Mm(9, 5)), 0));
    const solvers::PieceId ours = store.Add(ViaOf(0, Mm(9, 5)), 0);
    static_cast<void>(store.Add(TrackOf(0, 0, Mm(9, 5), Mm(18, 5)), 0));
    const std::vector<std::string> nets = {"A", "B"};

    const std::vector<TraceLine> vias = kernel::TraceFinalVias(store, nets);
    ASSERT_EQ(vias.size(), 1U);
    EXPECT_EQ(vias[0].GetText(), R"({"ev":"final_via","id":)" + std::to_string(ours.value) +
                                     R"(,"net":"A","x_nm":9000000,"y_nm":5000000,"made_for":0})");
    const solvers::Connection joined{model::NetIndex{0}, model::PadIndex{0}, model::PadIndex{1}};
    TraceLine line("final");
    EXPECT_EQ(kernel::AddFinal(line, store, hand.facts, joined, true, 0).GetText(),
              R"({"ev":"final","state":"joined","chain_vias":[)" + std::to_string(ours.value) +
                  R"(],"chain_came_on":["B.Cu"],"planned_vias":0})");
}

// L1-V2, step 0: the plan of the power and ground joins as lines. P1 (net A, with a pour on B.Cu) is walled
// in and gets a stub and a via; Q1 (net B, no pour) is a signal pad, named only on the stage line.
TEST(LoomTraceTest, ThePourJoinPlanIsOneLinePerPadAndAStageLineWithTheCounts)
{
    const ViaBoard hand;
    model::RoutingWalls walls;
    model::Wall wall;
    wall.kind = model::WallKind::k_PadCopper;
    wall.pad = model::PadIndex{2};
    walls.walls.push_back(wall);
    model::PourFacts pours;
    model::Pour pour;
    pour.net = model::NetIndex{0};
    pour.layer = 1;
    pours.pours.push_back(pour);
    const std::vector<solvers::WalledInPad> walled = {
        {model::PadIndex{0}, model::NetIndex{0}, true, 0b01, {solvers::WalledWhy::k_Closed, 0}},
        {model::PadIndex{2}, model::NetIndex{1}, false, 0b01, {solvers::WalledWhy::k_NoAccess, 0}}};
    solvers::PourJoin join;
    join.pad = model::PadIndex{0};
    join.net = model::NetIndex{0};
    join.end = solvers::PourJoinEnd::k_Via;
    join.neckNm = Nm(300'000);
    join.stubNm = Nm(1'300'000);
    join.pieces = {TrackOf(0, 0, Mm(2, 5), Mm(2, 6.3)), ViaOf(0, Mm(2, 6.3))};
    join.pour = 0;
    join.dir = 2;
    join.firstSteps = 26;
    join.isTowardCentre = true;
    const std::vector<solvers::PourJoin> joins = {join};

    const std::vector<TraceLine> lines =
        kernel::TracePourJoins(hand.board, hand.facts, walls, pours, {walled, joins, {}, "", 1.5});
    ASSERT_EQ(lines.size(), 2U);
    EXPECT_EQ(
        lines[0].GetText(),
        R"({"ev":"pour_join","pad":"P1.1","net":"A","walled_on":["F.Cu"],"why":"closed","wall_kind":"pad",)"
        R"("wall_pad":"Q1.1","end":"via","no_site_why":"","layer":"F.Cu","neck_nm":300000,"stub_nm":1300000,)"
        R"("via_x_nm":2000000,"via_y_nm":6300000,"pour_layer":"B.Cu","dir":2,"first_steps":26,"turn":"",)"
        R"("second_steps":0,"toward_centre":true,"placed":false,"new_vias":[]})");
    EXPECT_EQ(lines[1].GetText(),
              R"({"ev":"stage","name":"pour_joins","ms":1.500,"left":[],"walled_in":1,"via":1,)"
              R"("no_site":0,"signal_walled_in":1,"signal_pads":["Q1.1"],"placed":false,"failed":""})");
    // Placed: each line names its via's number in the store, and the stage line says so.
    const std::vector<std::vector<std::uint32_t>> laid = {{7}};
    const std::vector<TraceLine> placed =
        kernel::TracePourJoins(hand.board, hand.facts, walls, pours, {walled, joins, laid, "", 1.5});
    ASSERT_EQ(placed.size(), 2U);
    EXPECT_NE(placed[0].GetText().find(R"("placed":true,"new_vias":[7]})"), std::string::npos);
    EXPECT_NE(placed[1].GetText().find(R"("placed":true,"failed":""})"), std::string::npos);
}
