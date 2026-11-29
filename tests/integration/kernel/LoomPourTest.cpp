// L1-V2 (the M7c plan's "T6a's rule and design", points 4 to 10; kernel/LoomPour.hpp): the power and ground
// joins on tests/boards/pour-joins, whose README works the right answer out by hand: 3 pins walled in, 2 vias
// down to a pour (U1.3 into the GND plane, U1.11 into the +3V3 pour), each stub's ends exactly; U1.6 (VBUS)
// has no pour on another layer, so nothing is placed for it and it stays open (KiCad's count 1); no copper
// finding of check 4's types on Loom's copper. Also: the same route twice; undo, redo and replay give the
// right fingerprints; with the joins off U1.3, U1.6 and U1.11
// stay open; a plan that fails leaves the route as without joins; with the fallback on the joins are drawn
// once; and the README's variants, each from a copy: a plane set to "pads not connected", a keepout that
// forbids the pour where U1.3's via lands (the via goes; a GND path ends at its old place, so the stub stays
// whole, with no free end), a rule that joins vias by thermal spokes (still joined), an island of the plane
// that holds only U1.3's via (not joined), two pads of a signal net on B.Cu either side of U1.11's via (the
// path between them keeps out of the via's ring), and a pour's smallest width below 0. The pour check's own
// steps (a cancel, a time stop, a refused import) are LoomPourCheckTest.cpp's.
//
// (Longer than 400 lines: one small board and its variants, which read best together.)
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

using namespace perfboard;
using namespace perfboard::kernel;

constexpr std::int32_t k_bCu = 2; // KiCad's layer number

const std::filesystem::path& BoardFolder()
{
    static const std::filesystem::path folder =
        std::filesystem::path(PERFBOARD_REPO_ROOT) / "tests/boards/pour-joins";
    return folder;
}

std::filesystem::path TheBoard()
{
    return BoardFolder() / "pour-joins.kicad_pcb";
}

SessionOptions Options(const bool isJoining, const bool isFailing = false)
{
    SessionOptions options{"test", "test", /* shouldFingerprintEntries */ true};
    options.isJoiningPours = isJoining;
    options.isFailingPourJoinsForTests = isFailing;
    return options;
}

RouteRequest Loom()
{
    RouteRequest request;
    request.router = k_loomName;
    request.clearExisting = true;
    request.timeBudgetMs = 120'000;
    request.intent = "route the joins' board";
    return request;
}

std::string ReadText(const std::filesystem::path& path)
{
    const std::ifstream in(path);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// A copy of the board and its project in a folder of its own, the board's text changed by `edit`, and with
// `rules` as its custom DRC rules file when not empty.
std::filesystem::path CopyWith(const std::string& name, const std::function<std::string(std::string)>& edit,
                               const std::string& rules = {})
{
    const std::filesystem::path folder = std::filesystem::temp_directory_path() /
                                         ("perfboard-pour-joins-" + std::to_string(::getpid()) + "-" + name);
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    std::filesystem::copy_file(BoardFolder() / "pour-joins.kicad_pro", folder / "pour-joins.kicad_pro");
    std::ofstream(folder / "pour-joins.kicad_pcb") << edit(ReadText(TheBoard()));
    if (!rules.empty()) {
        std::ofstream(folder / "pour-joins.kicad_dru") << rules;
    }
    return folder / "pour-joins.kicad_pcb";
}

std::string Replaced(std::string text, const std::string& from, const std::string& to)
{
    const std::size_t at = text.find(from);
    EXPECT_NE(at, std::string::npos) << "the board has no `" << from << "`";
    if (at != std::string::npos) {
        text.replace(at, from.size(), to);
    }
    return text;
}

// A keepout on In1.Cu that forbids pours in the box from (x0, y0) to (x1, y1) mm, before the board's outline.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a corner, then the other, as KiCad's polygons
std::string WithPourKeepout(std::string text, const std::string& id, const double x0, const double y0,
                            const double x1, const double y1)
{
    std::ostringstream zone;
    zone << "\t(zone\n\t\t(net 0) (net_name \"\")\n\t\t(layer \"In1.Cu\")\n"
         << "\t\t(uuid \"b7020000-0000-4000-8000-0000000000" << id << "\")\n\t\t(hatch edge 0.5)\n"
         << "\t\t(connect_pads (clearance 0))\n\t\t(min_thickness 0.25)\n"
         << "\t\t(filled_areas_thickness no)\n\t\t(keepout (tracks allowed) (vias allowed) "
         << "(pads allowed) (copperpour not_allowed) (footprints allowed))\n"
         << "\t\t(placement (enabled no) (sheetname \"\"))\n"
         << "\t\t(fill (thermal_gap 0.5) (thermal_bridge_width 0.5))\n"
         << "\t\t(polygon (pts (xy " << x0 << " " << y0 << ") (xy " << x1 << " " << y0 << ") (xy " << x1
         << " " << y1 << ") (xy " << x0 << " " << y1 << ")))\n\t)\n";
    return Replaced(std::move(text), "\t(gr_rect", zone.str() + "\t(gr_rect");
}

// Exit check 4's copper types (LoomKeepTest.cpp's CopperTypes()).
bool IsCopperType(const std::string& type)
{
    static const std::set<std::string> types = {
        "clearance",    "shorting_items",        "tracks_crossing", "hole_clearance",    "track_dangling",
        "via_dangling", "copper_edge_clearance", "track_width",     "holes_co_located",  "starved_thermal",
        "hole_to_hole", "via_diameter",          "annular_width",   "drill_out_of_range"};
    return types.contains(type);
}

// The copper findings of a full DRC on the items the route at revision 1 created. Also prints the whole
// board's count of the three types the via fix could cause (`name` says which test).
std::int64_t FindingsOnDrawn(Session& session, const RouteReport& report, const std::string& name)
{
    std::set<std::string> drawn;
    for (std::int64_t n = 0; n < report.createdItems; ++n) {
        drawn.insert(kicad::EngineItemId(session.GetHeaderConst().loadFingerprint.hash, 1,
                                         static_cast<std::uint64_t>(n)));
    }
    const kicad::BoardInspector::DrcResult drc = session.RunDrc();
    EXPECT_TRUE(drc.failure.empty()) << drc.failure;
    std::map<std::string, std::int64_t> watched = {
        {"track_dangling", 0}, {"via_dangling", 0}, {"starved_thermal", 0}};
    std::int64_t found = 0;
    for (const kicad::BoardInspector::DrcViolation& violation : drc.violations) {
        if (watched.contains(violation.type)) {
            ++watched[violation.type];
        }
        const bool isOnDrawn = std::ranges::any_of(
            violation.items, [&drawn](const auto& item) { return drawn.contains(item.id); });
        if (IsCopperType(violation.type) && isOnDrawn) {
            ADD_FAILURE() << violation.type << " on Loom's copper: " << violation.message;
            ++found;
        }
    }
    std::cout << "[ pour-joins ] " << name;
    for (const auto& [type, count] : watched) {
        std::cout << ", " << type << " " << count;
    }
    std::cout << " (full DRC)\n";
    return found;
}

std::vector<kicad::TrackData> TracksOf(Session& session)
{
    return kicad::BoardEditor(session.GetBoardForTests()).ListTracks();
}

std::vector<kicad::TrackData> ViasOf(Session& session)
{
    std::vector<kicad::TrackData> vias;
    std::ranges::copy_if(TracksOf(session), std::back_inserter(vias),
                         [](const kicad::TrackData& track) { return track.kind == kicad::TrackKind::k_Via; });
    return vias;
}

kicad::PointNm Mm(const double x, const double y)
{
    return {core::Nm(std::llround(x * 1e6)), core::Nm(std::llround(y * 1e6))};
}

std::int64_t ViasAt(const std::vector<kicad::TrackData>& vias, const std::string& net, const double xMm,
                    const double yMm)
{
    return std::ranges::count_if(
        vias, [&](const kicad::TrackData& via) { return via.net == net && via.start == Mm(xMm, yMm); });
}

bool HasViaAt(const std::vector<kicad::TrackData>& vias, const std::string& net, const double xMm,
              const double yMm)
{
    return ViasAt(vias, net, xMm, yMm) > 0;
}

// Whether the board has one track of `net` on F.Cu, `widthMm` wide, between the two places (either way).
bool HasStub(const std::vector<kicad::TrackData>& tracks, const std::string& net, const kicad::PointNm a,
             const kicad::PointNm b, const double widthMm)
{
    return std::ranges::count_if(tracks, [&](const kicad::TrackData& track) {
               return track.kind == kicad::TrackKind::k_Segment && track.net == net && track.layer == 0 &&
                      track.width == core::Nm(std::llround(widthMm * 1e6)) &&
                      ((track.start == a && track.end == b) || (track.start == b && track.end == a));
           }) == 1;
}

// Whether KiCad's list of what is left names pad `number` of U1.
bool IsOpen(const Session& session, const std::string& number)
{
    return std::ranges::any_of(session.ViewUnrouted(), [&number](const kicad::UnroutedConnection& left) {
        const auto isPin = [&number](const kicad::ConnectionEnd& end) {
            return end.pad.refdes == "U1" && end.pad.number == number;
        };
        return isPin(left.a) || isPin(left.b);
    });
}

// How near (nm) the copper of `track` comes to the point `at`.
double CopperGap(const kicad::TrackData& track, const kicad::PointNm at)
{
    const auto d = [](const core::Nm v) { return static_cast<double>(v.GetValue()); };
    const double dx = d(track.end.x) - d(track.start.x);
    const double dy = d(track.end.y) - d(track.start.y);
    const double lengthSq = (dx * dx) + (dy * dy);
    const double t =
        lengthSq > 0.0
            ? std::clamp(((d(at.x) - d(track.start.x)) * dx + (d(at.y) - d(track.start.y)) * dy) / lengthSq,
                         0.0, 1.0)
            : 0.0;
    const double px = d(track.start.x) + (t * dx) - d(at.x);
    const double py = d(track.start.y) + (t * dy) - d(at.y);
    return std::hypot(px, py) - (d(track.width) / 2.0);
}

struct Routed
{
    LoomStats loom;
    RouteReport report;
};

Routed RouteIt(Session& session, const RouteRequest& request = Loom())
{
    const RouteResult routed = session.Route(request);
    EXPECT_TRUE(routed.apply.isCommitted);
    EXPECT_TRUE(routed.report.has_value() && routed.loom.has_value());
    return {routed.loom.value_or(LoomStats{}), routed.report.value_or(RouteReport{})};
}

TEST(LoomPourTest, TheJoinsAreAsWorkedOutByHand)
{
    Session session(TheBoard(), Options(true));
    const Routed routed = RouteIt(session);
    EXPECT_EQ(routed.loom.pourWalledIn, 3);
    EXPECT_EQ(routed.loom.pourJoined, 2);
    EXPECT_EQ(routed.loom.pourVias, 2);
    EXPECT_EQ(routed.loom.pourNoSite, 1); // U1.6, VBUS: its only pour is on its own layer
    EXPECT_EQ(routed.loom.pourUnjoined, 0);
    EXPECT_EQ(routed.loom.pourViasUnchecked, 0);
    EXPECT_EQ(routed.loom.pourThinStubs, 2); // 0.3 mm stubs against POWER's 0.4 mm
    EXPECT_FALSE(routed.loom.pourPlanFailed);
    EXPECT_EQ(routed.report.unroutedAfter, 1); // U1.6 to J2 (VBUS) stays open
    EXPECT_TRUE(IsOpen(session, "6"));
    EXPECT_FALSE(IsOpen(session, "3"));
    EXPECT_FALSE(IsOpen(session, "11"));
    const std::vector<kicad::TrackData> tracks = TracksOf(session);
    EXPECT_TRUE(HasStub(tracks, "GND", Mm(28, 24.25), Mm(26.70, 24.25), 0.3));
    EXPECT_TRUE(HasStub(tracks, "+3V3", Mm(32, 25.75), Mm(30.70, 25.75), 0.3));
    const std::vector<kicad::TrackData> vias = ViasOf(session);
    EXPECT_EQ(ViasAt(vias, "GND", 26.70, 24.25), 1);
    EXPECT_EQ(ViasAt(vias, "+3V3", 30.70, 25.75), 1);
    EXPECT_EQ(FindingsOnDrawn(session, routed.report, "joins on"), 0);
}

TEST(LoomPourTest, UndoRedoAndReplayOfARouteWithJoinsAreExact)
{
    std::string line; // the journal as `run` prints it
    kicad::BoardFingerprint atEnd;
    {
        Session session(TheBoard(), Options(true));
        const kicad::BoardFingerprint atLoad = session.ComputeFingerprint();
        ASSERT_EQ(RouteIt(session).loom.pourJoined, 2); // rev 1
        const kicad::BoardFingerprint afterRoute = session.ComputeFingerprint();
        ASSERT_TRUE(session.Undo(0, "take the route back").isCommitted); // rev 2
        EXPECT_EQ(session.ComputeFingerprint(), atLoad);
        ASSERT_TRUE(session.Undo(1, "redo the route").isCommitted); // rev 3
        EXPECT_EQ(session.ComputeFingerprint(), afterRoute);
        line = JournalLine(session.GetHeaderConst(), session.GetJournalConst(), session.ComputeFingerprint());
        atEnd = session.ComputeFingerprint();
    } // one board per process: the session is gone before the replay loads the board again
    const ParsedJournal parsed = ParseJournalLine(line);
    ASSERT_TRUE(parsed.loaded.has_value()) << parsed.error;
    const LoadedJournal loaded = parsed.loaded.value_or(LoadedJournal{});
    const ReplayResult replay = Session::Replay(TheBoard(), loaded.header, loaded.journal);
    EXPECT_FALSE(replay.error.has_value()) << replay.error.value_or(ErrorInfo{}).message;
    EXPECT_EQ(replay.entriesReplayed, 3);
    EXPECT_EQ(replay.fingerprint, atEnd);
}

TEST(LoomPourTest, AnotherNetsPathKeepsOutOfAJoinViasRing)
{
    // Two SMD pads of N1 on B.Cu, west and east of U1.11's via site (30.70, 25.75), at (26.0, 25.75) and
    // (35.5, 25.75): the straight path between them on B.Cu runs into the via and goes round it. (Not north
    // and south: a path across the whole +3V3 pour would cut the via off from J3, and the fill would not
    // join it.) The ring (PourRingOf: the via's 0.4 mm
    // radius, with the +3V3 pour's clearance 0.2 plus its smallest width 0.25 as its clearance) keeps it 0.85
    // mm from the via's centre; without the ring the path could pass at 0.55 (0.4 + N1's clearance 0.15).
    constexpr double k_ringNm = 850'000.0;
    const kicad::PointNm site = Mm(30.70, 25.75);
    const std::string pads =
        "\t(footprint \"perfboard_test:T\"\n\t\t(layer \"F.Cu\")\n"
        "\t\t(uuid \"b7020000-0000-4000-8000-0000000000e0\")\n\t\t(at 30.7 25.75)\n"
        "\t\t(property \"Reference\" \"T1\"\n\t\t\t(at 0 -7 0)\n\t\t\t(layer \"F.SilkS\")\n"
        "\t\t\t(uuid \"b7020000-0000-4000-8000-0000000000e1\")\n"
        "\t\t\t(effects (font (size 1 1) (thickness 0.15)))\n\t\t)\n"
        "\t\t(fp_rect\n\t\t\t(start -5.3 -0.6)\n\t\t\t(end 5.4 0.6)\n\t\t\t(stroke (width 0.05) (type "
        "solid))\n"
        "\t\t\t(fill no)\n\t\t\t(layer \"F.CrtYd\")\n\t\t\t(uuid "
        "\"b7020000-0000-4000-8000-0000000000e2\")\n\t\t)\n"
        "\t\t(pad \"1\" smd rect\n\t\t\t(at -4.7 0)\n\t\t\t(size 1 1)\n"
        "\t\t\t(layers \"B.Cu\" \"B.Mask\" \"B.Paste\")\n\t\t\t(net 15 \"N1\")\n"
        "\t\t\t(uuid \"b7020000-0000-4000-8000-0000000000e3\")\n\t\t)\n"
        "\t\t(pad \"2\" smd rect\n\t\t\t(at 4.8 0)\n\t\t\t(size 1 1)\n"
        "\t\t\t(layers \"B.Cu\" \"B.Mask\" \"B.Paste\")\n\t\t\t(net 15 \"N1\")\n"
        "\t\t\t(uuid \"b7020000-0000-4000-8000-0000000000e4\")\n\t\t)\n\t)\n";
    const std::filesystem::path board = CopyWith("ring", [&pads](std::string text) {
        return Replaced(std::move(text), "\t(gr_rect", pads + "\t(gr_rect");
    });
    Session session(board, Options(true));
    ASSERT_EQ(RouteIt(session).loom.pourJoined, 2);
    double nearest = 1e12;
    for (const kicad::TrackData& item : TracksOf(session)) {
        const bool isOnLayer = item.kind == kicad::TrackKind::k_Via || item.layer == k_bCu;
        if (isOnLayer && item.net != "+3V3") {
            nearest = std::min(nearest, CopperGap(item, site));
        }
    }
    std::cout << "[ pour-joins ] other nets' copper nearest U1.11's via on B.Cu: " << nearest / 1e6
              << " mm\n";
    EXPECT_GE(nearest, k_ringNm - 1.0) << "another net's copper comes into the ring";
    EXPECT_LT(nearest, 1'500'000.0) << "nothing came near the ring: the test proves nothing";
}

TEST(LoomPourTest, TwoRoutesGiveOneTrackList)
{
    std::set<std::string> hashes;
    for (int run = 0; run < 2; ++run) {
        Session session(TheBoard(), Options(true));
        hashes.insert(RouteIt(session).report.run.outputSha256);
    }
    EXPECT_EQ(hashes.size(), 1U);
}

TEST(LoomPourTest, WithTheJoinsOffTheWalledInPinsStayOpen)
{
    Session session(TheBoard(), Options(false));
    const Routed routed = RouteIt(session);
    EXPECT_GE(routed.report.unroutedAfter, 3);
    EXPECT_EQ(routed.loom.pourWalledIn, 0); // not planned with the switch off and no trace
    EXPECT_EQ(routed.loom.pourVias, 0);
    EXPECT_TRUE(IsOpen(session, "3") && IsOpen(session, "6") && IsOpen(session, "11"));
}

TEST(LoomPourTest, APlanThatFailsLeavesTheRouteAsWithoutJoins)
{
    std::string failedHash;
    {
        Session failing(TheBoard(), Options(true, true));
        const Routed routed = RouteIt(failing);
        EXPECT_TRUE(routed.loom.pourPlanFailed);
        EXPECT_EQ(routed.loom.pourJoined, 0);
        failedHash = routed.report.run.outputSha256;
    } // one board loaded at a time
    Session off(TheBoard(), Options(false));
    EXPECT_EQ(failedHash, RouteIt(off).report.run.outputSha256);
}

TEST(LoomPourTest, WithTheFallbackOnTheJoinsAreDrawnOnce)
{
    // The fallback loads the joins into KiCad's router locked (DetailRouter::LoadCopper, TrackData::isLocked)
    // and leaves KiCad's copies of them out of what it hands back (LoomFallback.cpp).
    RouteRequest request = Loom();
    request.loomFallback = true;
    Session session(TheBoard(), Options(true));
    const Routed routed = RouteIt(session, request);
    EXPECT_EQ(routed.loom.pourJoined, 2);
    const std::vector<kicad::TrackData> tracks = TracksOf(session);
    EXPECT_TRUE(HasStub(tracks, "GND", Mm(28, 24.25), Mm(26.70, 24.25), 0.3));
    EXPECT_TRUE(HasStub(tracks, "+3V3", Mm(32, 25.75), Mm(30.70, 25.75), 0.3));
    const std::vector<kicad::TrackData> vias = ViasOf(session);
    EXPECT_EQ(ViasAt(vias, "GND", 26.70, 24.25), 1);
    EXPECT_EQ(ViasAt(vias, "+3V3", 30.70, 25.75), 1);
    EXPECT_EQ(FindingsOnDrawn(session, routed.report, "fallback on"), 0);
}

TEST(LoomPourTest, APlaneSetToPadsNotConnectedGivesNoVia)
{
    const std::filesystem::path board = CopyWith("no-pads", [](std::string text) {
        return Replaced(std::move(text),
                        "(uuid \"b7020000-0000-4000-8000-000000000042\")\n\t\t(hatch edge 0.5)\n"
                        "\t\t(connect_pads (clearance 0.2))",
                        "(uuid \"b7020000-0000-4000-8000-000000000042\")\n\t\t(hatch edge 0.5)\n"
                        "\t\t(connect_pads no (clearance 0.2))");
    });
    Session session(board, Options(true));
    const Routed routed = RouteIt(session);
    EXPECT_EQ(routed.loom.pourWalledIn, 2); // U1.6 and U1.11; U1.3 is a walled-in pad of a net with no pour
    EXPECT_EQ(routed.loom.pourVias, 1);
    EXPECT_FALSE(HasViaAt(ViasOf(session), "GND", 26.70, 24.25));
}

TEST(LoomPourTest, AViaInAHoleOfTheFillIsTakenOutAndTheStubKeptForThePathOnIt)
{
    // A keepout for pours on In1.Cu round U1.3's via: the plan does not look at keepouts for pours (the
    // trial after the drawing is the guard for them, PourJoins.hpp).
    const std::filesystem::path board = CopyWith("pour-hole", [](std::string text) {
        return WithPourKeepout(std::move(text), "ff", 25.5, 23, 27.9, 25.5);
    });
    Session session(board, Options(true));
    const Routed routed = RouteIt(session);
    // The via goes; a GND path ends at its old place, so the whole stub stays (`via_out_stub_kept`: dropped,
    // not trimmed) and U1.3 is joined by that path. No free end (`track_dangling`) below.
    EXPECT_EQ(routed.loom.pourUnjoined, 1);
    EXPECT_EQ(routed.loom.pourDropped, 1);
    EXPECT_EQ(routed.loom.pourTrimmed, 0);
    EXPECT_EQ(routed.loom.pourViasKeptUnjoined, 0);
    EXPECT_EQ(routed.loom.pourJoined, 1); // U1.11
    EXPECT_EQ(routed.loom.pourVias, 1);
    EXPECT_FALSE(HasViaAt(ViasOf(session), "GND", 26.70, 24.25));
    EXPECT_TRUE(HasStub(TracksOf(session), "GND", Mm(28, 24.25), Mm(26.70, 24.25), 0.3));
    EXPECT_FALSE(IsOpen(session, "3"));
    EXPECT_EQ(FindingsOnDrawn(session, routed.report, "hole in the fill"), 0);
}

TEST(LoomPourTest, AViaJoinedByThermalSpokesIsFoundJoined)
{
    // A custom rule that joins every via to the zones by spokes: the fill leaves a ring round the via, but
    // KiCad's connectivity joins it (the check asks KiCad, not "is the via's centre in the fill").
    const std::string rules = "(version 1)\n(rule \"vias by spokes\"\n\t(condition \"A.Type == 'Via'\")\n"
                              "\t(constraint zone_connection thermal_reliefs))\n";
    const std::filesystem::path board = CopyWith("spokes", [](std::string text) { return text; }, rules);
    Session session(board, Options(true));
    const Routed routed = RouteIt(session);
    EXPECT_EQ(routed.loom.pourJoined, 2);
    EXPECT_EQ(routed.loom.pourUnjoined, 0);
    EXPECT_TRUE(HasViaAt(ViasOf(session), "GND", 26.70, 24.25));
    EXPECT_TRUE(HasViaAt(ViasOf(session), "+3V3", 30.70, 25.75));
    EXPECT_EQ(FindingsOnDrawn(session, routed.report, "vias by spokes"), 0);
}

TEST(LoomPourTest, AnIslandThatHoldsOnlyTheJoinViaIsFoundNotJoined)
{
    // A frame of keepouts for pours on In1.Cu round U1.3's via cuts an island out of the plane, and the plane
    // keeps its islands (island_removal_mode 1): the via sits in fill of its net that joins nothing else.
    const std::filesystem::path board = CopyWith("island", [](std::string text) {
        text = Replaced(std::move(text),
                        "(fill (thermal_gap 0.5) (thermal_bridge_width 0.5))\n\t\t(polygon (pts (xy 10 10) "
                        "(xy 50 10)",
                        "(fill (thermal_gap 0.5) (thermal_bridge_width 0.5) (island_removal_mode 1))\n"
                        "\t\t(polygon (pts (xy 10 10) (xy 50 10)");
        text = WithPourKeepout(std::move(text), "f1", 25.0, 22.5, 28.4, 23.0);
        text = WithPourKeepout(std::move(text), "f2", 25.0, 25.5, 28.4, 26.0);
        text = WithPourKeepout(std::move(text), "f3", 25.0, 22.5, 25.5, 26.0);
        return WithPourKeepout(std::move(text), "f4", 27.9, 22.5, 28.4, 26.0);
    });
    Session session(board, Options(true));
    const Routed routed = RouteIt(session);
    EXPECT_EQ(routed.loom.pourUnjoined, 1);
    EXPECT_EQ(routed.loom.pourJoined, 1); // U1.11
    EXPECT_FALSE(HasViaAt(ViasOf(session), "GND", 26.70, 24.25));
    EXPECT_EQ(FindingsOnDrawn(session, routed.report, "island"), 0);
}

TEST(LoomPourTest, APoursSmallestWidthBelowZeroStopsNoRoute)
{
    const std::filesystem::path board = CopyWith("min-width", [](std::string text) {
        return Replaced(std::move(text), "(min_thickness 0.25)", "(min_thickness -0.1)");
    });
    Session session(board, Options(true));
    EXPECT_TRUE(session.Route(Loom()).apply.isCommitted);
}

} // namespace
