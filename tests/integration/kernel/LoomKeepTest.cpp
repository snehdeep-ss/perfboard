// Loom keeps the board's own tracks (M7b-T11; the M7b plan's T11 rule, point 9: exit check 8's `keep` line),
// long tier. On multichannel's shipped board the tracks of five nets are taken out (revision
// 1: one routing edit that takes the board's own track list back in less those nets' items), then Loom routes
// with `keep` (revision 2). The five nets: of the nets with unlocked tracks and no copper pour of their own,
// the five with the most pads, ties by name; a net with locked copper is passed over. The marks:
// (a) per net, no more unrouted connections after the route than on the shipped board;
// (b) every item on the board before the route is on it after, unchanged;
// (c) a full DRC (zones refilled, no rule off) finds none of exit check 4's types on an item Loom drew;
// (d) a second session gives the same journal;
// (e) undo of the route gives back the fingerprint and the model digest from before it.
// Quick tests beside them, in every run: arcs as chords, copper the store can't hold, and the job's refusal.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/LoomTracks.hpp"
#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/RoutingReader.hpp"
#include "perfboard/kicad/SpecctraRouter.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/Digest.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <numbers>
#include <set>
#include <string>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

using namespace perfboard;
using namespace perfboard::kernel;

// Exit check 4's copper types (bartable.py's COPPER_TYPES, SessionRouteTest.cpp's CopperTypes()).
const std::vector<std::string>& CopperTypes()
{
    static const std::vector<std::string> types = {
        "clearance",    "shorting_items",        "tracks_crossing", "hole_clearance",    "track_dangling",
        "via_dangling", "copper_edge_clearance", "track_width",     "holes_co_located",  "starved_thermal",
        "hole_to_hole", "via_diameter",          "annular_width",   "drill_out_of_range"};
    return types;
}

std::filesystem::path Demo(const std::string& path)
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) / "third_party/kicad/demos" / path;
}

SessionOptions Options()
{
    SessionOptions options{"test", "test", /* shouldFingerprintEntries */ true};
    options.routerLauncher =
        std::filesystem::path(PERFBOARD_REPO_ROOT) / "build/tools/no-such-router/bin/freerouting";
    return options;
}

std::vector<kicad::TrackData> TracksOf(Session& session)
{
    const kicad::BoardEditor editor(session.GetBoardForTests());
    return editor.ListTracks();
}

// The rule's five nets (the header).
std::vector<std::string> FiveNets(Session& session, const std::vector<kicad::TrackData>& tracks)
{
    std::set<std::string> withUnlocked;
    std::set<std::string> withLocked;
    for (const kicad::TrackData& track : tracks) {
        (track.isLocked ? withLocked : withUnlocked).insert(track.net);
    }
    std::vector<std::pair<std::int64_t, std::string>> candidates; // (-pads, name): most pads first, then name
    const kicad::BoardInspector inspector(session.GetBoardForTests());
    for (const kicad::BoardInspector::NetCopper& net : inspector.ListNetCopper()) {
        if (!net.name.empty() && net.zones == 0 && withUnlocked.contains(net.name) &&
            !withLocked.contains(net.name)) {
            candidates.emplace_back(-net.pads, net.name);
        }
    }
    std::ranges::sort(candidates);
    std::vector<std::string> five;
    for (std::size_t i = 0; i < candidates.size() && i < 5; ++i) {
        five.push_back(candidates[i].second);
    }
    return five;
}

std::map<std::string, std::int64_t> UnroutedByNet(const Session& session)
{
    std::map<std::string, std::int64_t> count;
    for (const kicad::UnroutedConnection& open : session.ViewUnrouted()) {
        ++count[open.net];
    }
    return count;
}

// Revision 1: the board's own unlocked tracks taken back in, less the five nets' items.
void TakeOut(Session& session, const std::vector<kicad::TrackData>& tracks,
             const std::vector<std::string>& five)
{
    std::vector<kicad::TrackData> rest;
    for (const kicad::TrackData& track : tracks) {
        if (!track.isLocked && std::ranges::find(five, track.net) == five.end()) {
            rest.push_back(track);
        }
    }
    kicad::RouterRun run;
    run.router = k_loomName;
    run.version = k_loomVersion;
    run.existing = kicad::ExistingTracks::k_Clear;
    run.outputSha256 = kicad::Sha256Hex(TracksText(rest));
    const RouteResult taken = session.ImportTracksRoute(run, rest, "take five nets out", 0);
    ASSERT_TRUE(taken.apply.isCommitted) << taken.apply.transactionError.value_or(ErrorInfo{}).message;
}

RouteRequest KeepJob()
{
    RouteRequest request;
    request.expectRevision = 1;
    request.intent = "join the five nets again, keeping the rest";
    request.timeBudgetMs = 600'000;
    request.router = k_loomName;
    return request;
}

// (b) Every item on the board before the route is on it after, unchanged.
void ExpectKeptUnchanged(Session& session, const std::vector<kicad::TrackData>& before)
{
    std::multiset<std::string> after;
    for (const kicad::TrackData& track : TracksOf(session)) {
        after.insert(TracksText({track}));
    }
    for (const kicad::TrackData& track : before) {
        const auto found = after.find(TracksText({track}));
        EXPECT_NE(found, after.end()) << "a kept item changed or went: " << TracksText({track});
        if (found != after.end()) {
            after.erase(found);
        }
    }
}

// (c) By item: no copper finding on an item Loom drew (the route's created ones, kicad::EngineItemId at
// revision 2). The board's other copper findings are counted (and listed if `shouldReport`).
std::int64_t ExpectNoneOnDrawn(Session& session, const RouteReport& report, const bool shouldReport)
{
    std::set<std::string> drawn;
    const std::uint64_t loadHash = session.GetHeaderConst().loadFingerprint.hash;
    for (std::int64_t n = 0; n < report.createdItems; ++n) {
        drawn.insert(kicad::EngineItemId(loadHash, 2, static_cast<std::uint64_t>(n)));
    }
    const kicad::BoardInspector::DrcResult drc = session.RunDrc();
    EXPECT_TRUE(drc.failure.empty()) << drc.failure;
    std::int64_t others = 0;
    for (const kicad::BoardInspector::DrcViolation& found : drc.violations) {
        if (std::ranges::find(CopperTypes(), found.type) == CopperTypes().end()) {
            continue;
        }
        // Every item KiCad names (B441): for these types the two the test read before (its "main" and "aux").
        const bool isOnDrawn =
            std::ranges::any_of(found.items, [&drawn](const kicad::BoardInspector::ViolationItem& item) {
                return drawn.contains(item.id);
            });
        EXPECT_FALSE(isOnDrawn) << found.type << " on Loom's copper: " << found.message;
        others += isOnDrawn ? 0 : 1;
        if (!isOnDrawn && shouldReport) {
            std::cout << "[ keep ]   the board's own: " << found.type;
            for (const kicad::BoardInspector::ViolationItem& item : found.items) {
                std::cout << " " << item.refdes;
            }
            std::cout << " " << found.message << "\n";
        }
    }
    return others;
}

// One line for the test's output: the board, the five nets, what the route did.
void Report(const std::filesystem::path& board, const std::vector<std::string>& five,
            const RouteReport& report, const std::int64_t others, const double routeMs)
{
    std::cout << "[ keep ] " << board.filename().string() << ": nets";
    for (const std::string& net : five) {
        std::cout << " " << net;
    }
    std::cout << "; " << report.createdItems << " items drawn, " << report.unroutedAfter << " of "
              << report.connections << " unrouted (" << report.unroutedBefore << " before the route), "
              << others << " other copper findings, route " << routeMs << " ms\n";
}

// What one session does: the take-out, Loom with keep, the marks (a) to (c) and (e). Its journal line, taken
// after the route (before the undo).
std::string RouteAndCheck(const std::filesystem::path& board, const bool shouldReport)
{
    Session session(board, Options());
    const std::vector<kicad::TrackData> shipped = TracksOf(session);
    const std::map<std::string, std::int64_t> shippedOpen = UnroutedByNet(session);
    const std::vector<std::string> five = FiveNets(session, shipped);
    EXPECT_EQ(five.size(), 5U) << "fewer than five nets qualify: T11 is blocked on this board (the rule)";
    TakeOut(session, shipped, five);
    const std::vector<kicad::TrackData> before = TracksOf(session);
    const kicad::BoardFingerprint printBefore = session.ComputeFingerprint();
    const std::uint64_t digestBefore = model::Digest(session.GetModelConst());

    const RouteResult routed = session.Route(KeepJob());
    EXPECT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
    if (!routed.apply.isCommitted) {
        return {};
    }
    const RouteReport report = routed.report.value_or(RouteReport{});
    EXPECT_EQ(report.run.existing, kicad::ExistingTracks::k_Keep);
    EXPECT_EQ(report.removedItems, 0) << "keep took copper out";

    // (a) per net.
    const std::map<std::string, std::int64_t> openAfter = UnroutedByNet(session);
    for (const auto& [net, count] : openAfter) {
        const auto shippedCount = shippedOpen.find(net);
        EXPECT_LE(count, shippedCount == shippedOpen.end() ? 0 : shippedCount->second) << "net " << net;
    }
    ExpectKeptUnchanged(session, before);                                         // (b)
    const std::int64_t others = ExpectNoneOnDrawn(session, report, shouldReport); // (c)
    if (shouldReport) {
        Report(board, five, report, others, routed.apply.durationMs);
    }
    std::string line =
        JournalLine(session.GetHeaderConst(), session.GetJournalConst(), session.ComputeFingerprint());
    // (e) undo.
    EXPECT_TRUE(session.Undo(1, "back to before the route").isCommitted);
    EXPECT_EQ(session.ComputeFingerprint(), printBefore);
    EXPECT_EQ(model::Digest(session.GetModelConst()), digestBefore);
    return line;
}

void CheckBoard(const std::filesystem::path& board)
{
    const std::string first = RouteAndCheck(board, true);
    ASSERT_FALSE(first.empty());
    EXPECT_EQ(RouteAndCheck(board, false), first) << "(d) a second session gave another journal";
}

TEST(LoomKeepLong, MultichannelJoinsFiveNetsAgain)
{
    CheckBoard(Demo("multichannel/multichannel_mixer.kicad_pcb"));
}

// --- ToFixedCopper (the T11 rule, point 2), on ecc83's model and facts: quick, in every run.

kicad::TrackData Arc(const std::string& net, const double fromDeg, const double midDeg, const double toDeg)
{
    const auto at = [](const double deg) {
        const double rad = deg * std::numbers::pi / 180.0;
        return kicad::PointNm{core::Nm(std::llround(100'000'000.0 + (5'000'000.0 * std::cos(rad)))),
                              core::Nm(std::llround(100'000'000.0 + (5'000'000.0 * std::sin(rad))))};
    };
    kicad::TrackData arc;
    arc.kind = kicad::TrackKind::k_Arc;
    arc.net = net;
    arc.layer = 0;
    arc.endLayer = 0;
    arc.start = at(fromDeg);
    arc.mid = at(midDeg);
    arc.end = at(toDeg);
    arc.width = core::Nm(250'000);
    return arc;
}

// Arcs of radius 5 mm round (100, 100) mm, either way round and past 180 degrees: chords from the start to
// the end exactly, each chord's middle within 1 µm of the circle, each piece 2 µm wider and fixed.
TEST(LoomKeepTest, ArcsBecomeChordsWithinAMicrometre)
{
    Session session(Demo("ecc83/ecc83-pp.kicad_pcb"), Options());
    const model::Board& model = session.GetModelConst();
    const model::RoutingFacts facts = kicad::ReadRouting(session.GetBoardForTests(), model);
    const std::string net = model.GetDesignConst().netNames.at(1);
    for (const auto& [from, mid, to] : {std::tuple{0.0, 45.0, 90.0}, std::tuple{90.0, 45.0, 0.0},
                                        std::tuple{0.0, 135.0, 270.0}, std::tuple{0.0, -90.0, -200.0}}) {
        const kicad::TrackData arc = Arc(net, from, mid, to);
        const FixedCopper fixed = ToFixedCopper({arc}, model, facts);
        ASSERT_TRUE(fixed.problem.empty()) << fixed.problem;
        ASSERT_GE(fixed.pieces.size(), 2U);
        EXPECT_EQ(fixed.pieces.front().a, (model::Point{arc.start.x, arc.start.y}));
        EXPECT_EQ(fixed.pieces.back().b, (model::Point{arc.end.x, arc.end.y}));
        double sweepRad = 0.0;
        for (const solvers::SearchCopper& piece : fixed.pieces) {
            EXPECT_TRUE(piece.isLocked);
            EXPECT_EQ(piece.widthNm, arc.width + core::Nm(k_arcWidenNm));
            const double mx = (static_cast<double>(piece.a.x.GetValue() + piece.b.x.GetValue()) / 2.0) - 1e8;
            const double my = (static_cast<double>(piece.a.y.GetValue() + piece.b.y.GetValue()) / 2.0) - 1e8;
            EXPECT_LE(5'000'000.0 - std::hypot(mx, my), 1'000.0); // the chord's middle: its farthest point
            sweepRad += std::hypot(static_cast<double>((piece.b.x - piece.a.x).GetValue()),
                                   static_cast<double>((piece.b.y - piece.a.y).GetValue())) /
                        5'000'000.0;
        }
        const double expected = std::abs(to - from) * std::numbers::pi / 180.0;
        EXPECT_NEAR(sweepRad, expected, 0.01)
            << from << " " << mid << " " << to << ": the arc through its mid";
    }
}

// What the store can't hold names the item and empties the pieces.
TEST(LoomKeepTest, CopperTheStoreCantHoldIsNamed)
{
    Session session(Demo("ecc83/ecc83-pp.kicad_pcb"), Options());
    const model::Board& model = session.GetModelConst();
    const model::RoutingFacts facts = kicad::ReadRouting(session.GetBoardForTests(), model);
    const std::string net = model.GetDesignConst().netNames.at(1);
    kicad::TrackData track;
    track.net = net;
    track.end = {core::Nm(1'000'000), core::Nm(0)};
    track.width = core::Nm(250'000);
    kicad::TrackData noNet = track;
    noNet.net.clear();
    kicad::TrackData inner = track;
    inner.layer = 4; // In1.Cu: ecc83 has two copper layers
    inner.endLayer = 4;
    kicad::TrackData blind = track;
    blind.kind = kicad::TrackKind::k_Via;
    blind.end = blind.start;
    blind.endLayer = 0; // F.Cu to F.Cu: not through
    blind.drill = core::Nm(300'000);
    const std::vector<std::pair<kicad::TrackData, std::string>> cases = {
        {noNet, "a track with no net"},
        {inner, "on a layer Loom can't route"},
        {blind, "isn't a through via"}};
    for (const auto& [bad, words] : cases) {
        const FixedCopper fixed = ToFixedCopper({track, bad}, model, facts);
        EXPECT_TRUE(fixed.pieces.empty());
        EXPECT_NE(fixed.problem.find(words), std::string::npos) << fixed.problem;
    }
    EXPECT_EQ(ToFixedCopper({track}, model, facts).pieces.size(), 1U);
}

// The job-level refusal: ecc83 with a short no-net track added in the file's text; `keep` is refused
// with INVALID_JOB and a hint, and nothing changes.
TEST(LoomKeepTest, AKeepJobWithCopperLoomCantHoldIsRefused)
{
    std::ifstream in(Demo("ecc83/ecc83-pp.kicad_pcb"));
    std::string text;
    for (std::string line; std::getline(in, line);) {
        text += line + "\n";
    }
    // A short track with no net (net 0), touching nothing: KiCad gives a no-net track that touches a pad that
    // pad's net when it loads the board.
    const std::size_t segment = text.find("\t(segment\n");
    ASSERT_NE(segment, std::string::npos);
    text.insert(segment, "\t(segment\n\t\t(start 100 60)\n\t\t(end 102 60)\n\t\t(width 0.25)\n"
                         "\t\t(layer \"B.Cu\")\n\t\t(net 0)\n"
                         "\t\t(uuid \"0e7c5a52-1b1f-4b47-9a51-3c0d7f3b1111\")\n\t)\n");
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / ("perfboard-keep-" + std::to_string(getpid()));
    std::filesystem::create_directories(folder);
    const std::filesystem::path board = folder / "ecc83-no-net.kicad_pcb";
    std::ofstream(board) << text;
    {
        Session session(board, Options());
        const kicad::BoardFingerprint atLoad = session.ComputeFingerprint();
        RouteRequest job = KeepJob();
        job.expectRevision = 0;
        const RouteResult refused = session.Route(job);
        EXPECT_FALSE(refused.apply.isCommitted);
        const ErrorInfo error = refused.apply.transactionError.value_or(ErrorInfo{});
        EXPECT_EQ(error.code, error_code::k_invalidJob);
        EXPECT_NE(error.message.find("with no net"), std::string::npos) << error.message;
        EXPECT_NE(error.hint.find("clear_existing"), std::string::npos) << error.hint;
        EXPECT_EQ(session.ComputeFingerprint(), atLoad);
        EXPECT_EQ(session.GetHeadRevision(), 0U);
    }
    std::filesystem::remove_all(folder);
}

} // namespace
