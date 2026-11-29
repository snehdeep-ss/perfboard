// analysis AnalysisScope (M5-T18): what an Analyze call's region and items scope keep of each physics
// estimate, and the return path's order for the caller. A small hand-made board: a buck U1 (VIN, GND, SW)
// with its coil L1 (SW, VOUT) and input capacitor C1 (VIN, GND) at the left, two resistors that share the
// refdes R1 (SIG, GND) at the right. Every rule of the header is tested at its edge: a region by a pad's
// centre or a track that only crosses it, a box touched at its edge, items by part, by a part's net and by a
// plane net.

#include "perfboard/analysis/AnalysisScope.hpp"

#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/CopperBuilder.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace perfboard;
using analysis::AnalysisScope;

constexpr std::int32_t k_front = 0;
constexpr std::int32_t k_back = 2;

model::Point Mm(const double x, const double y)
{
    return {core::Nm(std::llround(x * 1e6)), core::Nm(std::llround(y * 1e6))};
}

model::Box BoxMm(const double x0, const double y0, const double x1, const double y1)
{
    return {Mm(x0, y0), Mm(x1, y1)};
}

const std::vector<std::string>& Nets()
{
    static const std::vector<std::string> nets = {"VIN", "GND", "SW", "VOUT", "SIG", "OTHER"};
    return nets;
}

model::NetIndex Net(const std::string& name)
{
    return {static_cast<std::uint32_t>(std::ranges::find(Nets(), name) - Nets().begin())};
}

model::Board SmallBoard()
{
    model::BoardBuilder builder(Nets());
    int next = 0;
    const auto add = [&](const std::string& refdes, const model::Point at,
                         const std::vector<std::tuple<double, std::string, std::string>>& pins) {
        model::PartInput part;
        part.id = "00000000-0000-0000-0000-00000000000" + std::to_string(next++);
        part.refdes = refdes;
        part.value = refdes;
        part.pose = {at, 0.0, 1.0, 1.0};
        part.courtyard = model::Box{Mm(-2, -1), Mm(2, 1)};
        const model::PartIndex index = builder.AddPart(part);
        int number = 1;
        for (const auto& [dx, net, name] : pins) {
            model::PadInput pad{index, Mm(dx, 0), Net(net), std::nullopt};
            pad.pinName = name;
            pad.pinType = "passive";
            pad.number = std::to_string(number++);
            static_cast<void>(builder.AddPad(pad));
        }
    };
    add("U1", Mm(10, 10), {{-1, "VIN", "VIN"}, {0, "GND", "GND"}, {1, "SW", "SW"}});
    add("L1", Mm(15, 10), {{-1, "SW", "1"}, {1, "VOUT", "2"}});
    add("C1", Mm(10, 13), {{-0.5, "VIN", "1"}, {0.5, "GND", "2"}});
    add("R1", Mm(40, 10), {{-0.5, "SIG", "1"}, {0.5, "GND", "2"}});
    add("R1", Mm(40, 20), {{-0.5, "SIG", "1"}, {0.5, "GND", "2"}});
    builder.SetOutlineBox(BoxMm(0, 0, 50, 30));
    return builder.Build();
}

// SIG on F.Cu from (30, 10) to (50, 10), on B.Cu from (40, 0) to (40, 30); OTHER on F.Cu at y 25.
model::Copper SmallCopper()
{
    model::CopperBuilder builder(Nets().size());
    builder.SetStackup({{{k_front, "F.Cu", core::Nm(35'000), core::Nm(1'500'000)},
                         {k_back, "B.Cu", core::Nm(35'000), core::Nm(0)}},
                        false,
                        ""});
    builder.AddSegment({Mm(30, 10), Mm(50, 10), core::Nm(200'000), k_front, Net("SIG")});
    builder.AddSegment({Mm(40, 0), Mm(40, 30), core::Nm(200'000), k_back, Net("SIG")});
    builder.AddSegment({Mm(30, 25), Mm(50, 25), core::Nm(200'000), k_front, Net("OTHER")});
    return builder.Build();
}

AnalysisScope Region(const model::Box& box)
{
    AnalysisScope scope;
    scope.kind = AnalysisScope::Kind::k_Region;
    scope.region = box;
    return scope;
}

AnalysisScope Items(const model::Board& board, const std::vector<analysis::ScopeName>& names)
{
    const analysis::ResolvedScope resolved = analysis::ResolveItems(board, names);
    EXPECT_TRUE(resolved.unknown.empty());
    return resolved.scope;
}

analysis::ScopeName Part(const std::string& name)
{
    return {analysis::ScopeName::Kind::k_Part, name};
}

analysis::ScopeName NetName(const std::string& name)
{
    return {analysis::ScopeName::Kind::k_Net, name};
}

TEST(AnalysisScopeTest, ASegmentMeetsABoxAtItsEdgesAndCorners)
{
    const model::Box box = BoxMm(10, 10, 20, 20);
    EXPECT_TRUE(analysis::SegmentMeetsBox(Mm(12, 12), Mm(13, 13), box)); // inside
    EXPECT_TRUE(analysis::SegmentMeetsBox(Mm(0, 15), Mm(30, 15), box));  // across, no end inside
    EXPECT_TRUE(analysis::SegmentMeetsBox(Mm(0, 10), Mm(30, 10), box));  // along the top edge
    EXPECT_TRUE(analysis::SegmentMeetsBox(Mm(5, 25), Mm(15, 15), box));  // into it at a slant
    EXPECT_TRUE(analysis::SegmentMeetsBox(Mm(0, 30), Mm(30, 0), box));   // through two corners' middle
    EXPECT_TRUE(analysis::SegmentMeetsBox(Mm(15, 20), Mm(15, 20), box)); // a point on the edge
    // A diagonal past the corner: the boxes meet, the line doesn't.
    EXPECT_FALSE(analysis::SegmentMeetsBox(Mm(19, 25), Mm(25, 19), box));
    EXPECT_TRUE(analysis::SegmentMeetsBox(Mm(18, 22), Mm(22, 18), box)); // just touches the corner (20, 20)
    EXPECT_FALSE(analysis::SegmentMeetsBox(Mm(0, 21), Mm(30, 21), box)); // 1 mm below
    EXPECT_FALSE(analysis::SegmentMeetsBox(Mm(25, 25), Mm(25, 25), box));
}

TEST(AnalysisScopeTest, ItemsByRefdesUniqueNamePartIdAndNet)
{
    const model::Board board = SmallBoard();
    const std::vector<analysis::ScopeName> names = {
        Part("R1"), // both parts that share it
        {analysis::ScopeName::Kind::k_PartId, "00000000-0000-0000-0000-000000000001"}, // L1
        NetName("SW"),
        Part("NOPE"),
        NetName("NOPE"), // named once in `unknown`
        NetName("NONET")};
    const analysis::ResolvedScope resolved = analysis::ResolveItems(board, names);
    const std::vector<std::string>& partNames = board.GetDesignConst().partNames;
    std::vector<std::string> parts;
    parts.reserve(resolved.scope.parts.size());
    for (const std::uint32_t part : resolved.scope.parts) {
        parts.push_back(partNames[part]);
    }
    std::ranges::sort(parts);
    ASSERT_EQ(parts.size(), 3U);
    EXPECT_EQ(parts[0], "L1");
    EXPECT_TRUE(parts[1].starts_with("R1@") && parts[2].starts_with("R1@")) << parts[1] << " " << parts[2];
    EXPECT_EQ(resolved.scope.nets, std::vector<std::uint32_t>{Net("SW").value});
    EXPECT_EQ(resolved.unknown, (std::vector<std::string>{"NOPE", "NONET"}));
    // A unique name names its one part.
    const analysis::ResolvedScope one = analysis::ResolveItems(board, std::vector{Part(parts[1])});
    EXPECT_EQ(one.scope.parts.size(), 1U);
    EXPECT_TRUE(one.unknown.empty());
}

TEST(AnalysisScopeTest, LoopsByTheirPadsAndByTheirPartsAndNets)
{
    const model::Board board = SmallBoard();
    const analysis::PowerLoopsResult all =
        analysis::MeasurePowerLoops(board, analysis::FindHotLoops(board), {});
    ASSERT_EQ(all.hotSpecs.size(), 1U);
    ASSERT_TRUE(all.hot[0].has_value());
    const auto keeps = [&](const AnalysisScope& scope) {
        const analysis::ScopedPowerLoops scoped = analysis::ScopePowerLoops(board, all, scope);
        EXPECT_EQ(scoped.loops.hotSpecs.size() + scoped.leftOut, 1U);
        return scoped.loops.hotSpecs.size() == 1;
    };
    EXPECT_TRUE(keeps({}));
    EXPECT_TRUE(keeps(Region(BoxMm(9.5, 13, 10, 13))));   // only C1's + pad's centre, on the box's edge
    EXPECT_TRUE(keeps(Region(BoxMm(15.5, 9, 16.5, 11)))); // only L1's VOUT pad
    // Right of both straight lines (VIN (9, 10) to C1 + (9.5, 13), GND (10, 10) to C1 - (10.5, 13)), no pad.
    EXPECT_FALSE(keeps(Region(BoxMm(11, 11, 30, 12.9))));
    // No pad in it, but the line GND to C1 - crosses it (at y 11, x is 10.17).
    EXPECT_TRUE(keeps(Region(BoxMm(10.1, 11, 10.2, 11.1))));
    EXPECT_TRUE(keeps(Items(board, {Part("L1")})));
    EXPECT_TRUE(keeps(Items(board, {Part("C1")})));
    EXPECT_TRUE(keeps(Items(board, {NetName("GND")}))); // a ground net names every loop on it
    EXPECT_FALSE(keeps(Items(board, {Part("R1"), NetName("VOUT")})));
    // The totals are of what is kept.
    const analysis::ScopedPowerLoops none =
        analysis::ScopePowerLoops(board, all, Region(BoxMm(30, 0, 50, 30)));
    EXPECT_EQ(none.loops.hotTotalNm, core::Nm(0));
    EXPECT_EQ(none.loops.switchTotalNm, core::Nm(0));
    EXPECT_TRUE(none.keptHot.empty());
    const analysis::ScopedPowerLoops kept = analysis::ScopePowerLoops(board, all, {});
    EXPECT_EQ(kept.loops.hotTotalNm, all.hotTotalNm);
    EXPECT_EQ(kept.keptHot, std::vector<std::size_t>{0});
}

// A loop is also where its two straight lines are (B812): the chip's VIN pin at (0, 0), the capacitor's + pad
// at (10 mm, 0), a 1 mm box round (5 mm, 0) that holds no pad.
TEST(AnalysisScopeTest, ALoopIsKeptWhereItsStraightLinesCrossTheRegion)
{
    model::BoardBuilder builder(Nets());
    int next = 0;
    const auto add = [&](const std::string& refdes, const model::Point at,
                         const std::vector<std::tuple<double, std::string, std::string>>& pins) {
        model::PartInput part;
        part.id = "00000000-0000-0000-0000-00000000010" + std::to_string(next++);
        part.refdes = refdes;
        part.value = refdes;
        part.pose = {at, 0.0, 1.0, 1.0};
        part.courtyard = model::Box{Mm(-0.5, -0.5), Mm(0.5, 0.5)};
        const model::PartIndex index = builder.AddPart(part);
        int number = 1;
        for (const auto& [dx, net, name] : pins) {
            model::PadInput pad{index, Mm(dx, 0), Net(net), std::nullopt};
            pad.pinName = name;
            pad.pinType = "passive";
            pad.number = std::to_string(number++);
            static_cast<void>(builder.AddPad(pad));
        }
    };
    add("U1", Mm(1, 0), {{-1, "VIN", "VIN"}, {0, "GND", "GND"}, {1, "SW", "SW"}});
    add("L1", Mm(2, 20), {{-1, "SW", "1"}, {1, "VOUT", "2"}});
    add("C1", Mm(10.5, 0), {{-0.5, "VIN", "1"}, {0.5, "GND", "2"}});
    builder.SetOutlineBox(BoxMm(-5, -5, 30, 30));
    const model::Board board = builder.Build();
    const analysis::PowerLoopsResult all =
        analysis::MeasurePowerLoops(board, analysis::FindHotLoops(board), {});
    ASSERT_EQ(all.hotSpecs.size(), 1U);
    ASSERT_TRUE(all.hot[0].has_value());
    const analysis::ScopedPowerLoops kept =
        analysis::ScopePowerLoops(board, all, Region(BoxMm(4.5, -0.5, 5.5, 0.5)));
    EXPECT_EQ(kept.loops.hotSpecs.size(), 1U);
    EXPECT_EQ(kept.leftOut, 0U);
    // The same box 1 mm above the lines: left out.
    EXPECT_EQ(analysis::ScopePowerLoops(board, all, Region(BoxMm(4.5, -2, 5.5, -1))).leftOut, 1U);
}

analysis::GapCrossing Gap(const std::string& net, const model::Point start, const model::Point end,
                          const bool isFast, const std::string& tag)
{
    analysis::GapCrossing gap;
    gap.net = Net(net);
    gap.layer = k_front;
    gap.start = start;
    gap.end = end;
    gap.middle = {core::Nm((start.x.GetValue() + end.x.GetValue()) / 2),
                  core::Nm((start.y.GetValue() + end.y.GetValue()) / 2)};
    gap.planeNets = {Net("GND")};
    if (isFast) {
        gap.likelyFast = "a fast name";
    }
    gap.reason = tag;
    return gap;
}

analysis::ReturnPathResult FourGaps()
{
    analysis::ReturnPathResult result;
    result.gaps = {
        Gap("SIG", Mm(30, 10), Mm(31, 10), false, "A"), Gap("SIG", Mm(45, 10), Mm(46, 10), true, "B"),
        Gap("OTHER", Mm(30, 25), Mm(31, 25), false, "C"), Gap("OTHER", Mm(45, 25), Mm(46, 25), true, "D")};
    result.gaps[2].planeNets = {Net("VIN")};
    result.gaps[2].farPlane = analysis::FarPlane{k_back, Net("VOUT"), core::Nm(1'000'000)};
    analysis::LayerChange change;
    change.net = Net("SIG");
    change.at = Mm(40, 10);
    change.fromPlaneNet = Net("GND");
    change.toPlaneNet = Net("VIN");
    result.layerChanges = {change};
    result.signalPieces = 7;
    return result;
}

std::string Tags(const analysis::ScopedReturnPath& scoped)
{
    std::string tags;
    for (const analysis::GapCrossing& gap : scoped.result.gaps) {
        tags += gap.reason;
    }
    return tags;
}

TEST(AnalysisScopeTest, ReturnPathListsTheLikelyFastFirstAndSumsTheOthers)
{
    const model::Board board = SmallBoard();
    const analysis::ScopedReturnPath summed = analysis::ScopeReturnPath(board, FourGaps(), {}, false);
    EXPECT_EQ(Tags(summed), "BD"); // each group keeps the check's order (worst first)
    EXPECT_EQ(summed.gapsInScope, 4U);
    EXPECT_EQ(summed.slowGapsNotListed, 2U);
    EXPECT_EQ(summed.slowChangesNotListed, 1U);
    EXPECT_EQ(summed.gapsWithFarPlane, 1U); // C's, though C isn't listed
    EXPECT_EQ(summed.result.signalPieces, 7U);
    const analysis::ScopedReturnPath listed = analysis::ScopeReturnPath(board, FourGaps(), {}, true);
    EXPECT_EQ(Tags(listed), "BDAC");
    EXPECT_EQ(listed.slowGapsNotListed, 0U);
    // What is named is listed in full.
    EXPECT_EQ(Tags(analysis::ScopeReturnPath(board, FourGaps(), Items(board, {NetName("SIG")}), false)),
              "BA");
}

// Naming a plane net keeps every finding over it, but lists only the likely fast ones (as a full scope does)
// and counts the others; what is named by its own net is still listed in full (B813).
TEST(AnalysisScopeTest, NamingAPlaneNetListsOnlyTheLikelyFastAndCountsTheRest)
{
    const model::Board board = SmallBoard();
    const analysis::ScopedReturnPath ground =
        analysis::ScopeReturnPath(board, FourGaps(), Items(board, {NetName("GND")}), false);
    EXPECT_EQ(Tags(ground), "BD"); // A (slow, over GND) counted; C is over VIN
    EXPECT_EQ(ground.gapsInScope, 3U);
    EXPECT_EQ(ground.slowGapsNotListed, 1U);
    EXPECT_EQ(ground.changesInScope, 1U); // the SIG change between GND and VIN
    EXPECT_EQ(ground.slowChangesNotListed, 1U);
    EXPECT_TRUE(ground.result.layerChanges.empty());
    const analysis::ScopedReturnPath both =
        analysis::ScopeReturnPath(board, FourGaps(), Items(board, {NetName("GND"), NetName("SIG")}), false);
    EXPECT_EQ(Tags(both), "BDA"); // A by its own net SIG
    EXPECT_EQ(both.slowGapsNotListed, 0U);
    EXPECT_EQ(both.result.layerChanges.size(), 1U);
    // Asked with list_slow_findings: all of them.
    EXPECT_EQ(Tags(analysis::ScopeReturnPath(board, FourGaps(), Items(board, {NetName("GND")}), true)),
              "BDA");
}

TEST(AnalysisScopeTest, ReturnPathByRegionAndByItems)
{
    const model::Board board = SmallBoard();
    const auto tags = [&](const AnalysisScope& scope) {
        const analysis::ScopedReturnPath scoped = analysis::ScopeReturnPath(board, FourGaps(), scope, true);
        EXPECT_EQ(scoped.gapsInScope + scoped.changesInScope + scoped.leftOut, 5U);
        return Tags(scoped) + "/" + std::to_string(scoped.result.layerChanges.size());
    };
    EXPECT_EQ(tags(Region(BoxMm(30.5, 0, 30.6, 30))), "AC/0"); // crosses A's and C's stretches
    EXPECT_EQ(tags(Region(BoxMm(31, 10, 44, 24))), "A/1");     // A's end on the edge; the via inside
    EXPECT_EQ(tags(Items(board, {NetName("VIN")})), "C/1");    // C's plane net; the change's
    EXPECT_EQ(tags(Items(board, {NetName("VOUT")})), "C/0");   // C's far plane
    // A part names the findings on its nets (R1: SIG), not those whose plane net it has a pad on (GND).
    EXPECT_EQ(tags(Items(board, {Part("R1")})), "BA/1");
    EXPECT_EQ(tags(Items(board, {Part("L1")})),
              "/0"); // SW and VOUT carry no finding (VOUT is only C's far plane)
}

analysis::LayerWidthCheck WidthCheck(const std::string& net, const std::int32_t layer,
                                     const analysis::WidthVerdict verdict)
{
    analysis::LayerWidthCheck check;
    check.net = Net(net);
    check.layer = layer;
    check.verdict = verdict;
    return check;
}

TEST(AnalysisScopeTest, TooThinByTheNetsTracksOnTheLayer)
{
    const model::Board board = SmallBoard();
    const model::Copper copper = SmallCopper();
    const auto scoped = [&](const AnalysisScope& scope) {
        analysis::TooThinResult all;
        all.checks = {WidthCheck("SIG", k_front, analysis::WidthVerdict::k_TooThin),
                      WidthCheck("SIG", k_back, analysis::WidthVerdict::k_WideEnough),
                      WidthCheck("OTHER", k_front, analysis::WidthVerdict::k_NotChecked)};
        all.tooThinCount = 1;
        all.wideEnoughCount = 1;
        all.notCheckedCount = 1;
        all.netsWithNoCurrent = {Net("OTHER"), Net("SW")};
        all.givenNotOnBoard = {"NOPE"};
        analysis::SwitchNodeTracks node;
        node.ic = board.FindPartByName("U1").value();
        node.net = Net("SW");
        return analysis::ScopeTooThin(board, copper, std::move(all), {node}, scope);
    };
    // Only SIG's B.Cu track crosses x 40 at y 0 to 5.
    const analysis::ScopedTooThin back = scoped(Region(BoxMm(39, 0, 41, 5)));
    ASSERT_EQ(back.result.checks.size(), 1U);
    EXPECT_EQ(back.result.checks[0].layer, k_back);
    EXPECT_EQ(back.result.wideEnoughCount, 1U);
    EXPECT_EQ(back.result.tooThinCount, 0U);
    EXPECT_EQ(back.leftOut, 2U);
    EXPECT_TRUE(back.result.netsWithNoCurrent.empty());
    EXPECT_EQ(back.result.givenNotOnBoard, std::vector<std::string>{"NOPE"}); // the request's, kept whole
    EXPECT_TRUE(back.switchNodes.empty());
    // OTHER's F.Cu track at y 25.
    const analysis::ScopedTooThin other = scoped(Region(BoxMm(30, 24, 31, 26)));
    ASSERT_EQ(other.result.checks.size(), 1U);
    EXPECT_EQ(other.result.notCheckedCount, 1U);
    EXPECT_EQ(other.result.netsWithNoCurrent, std::vector<model::NetIndex>{Net("OTHER")});
    // A switch node with no tracks: by its pads in a region, by its chip or coil in items.
    EXPECT_EQ(scoped(Region(BoxMm(10.5, 9, 11.5, 11))).switchNodes.size(), 1U);
    EXPECT_EQ(scoped(Items(board, {Part("L1")})).switchNodes.size(), 1U);
    // Items: R1 has a pad on SIG (both checks) and GND.
    const analysis::ScopedTooThin r1 = scoped(Items(board, {Part("R1")}));
    EXPECT_EQ(r1.result.checks.size(), 2U);
    EXPECT_TRUE(r1.switchNodes.empty());
    const analysis::ScopedTooThin full = scoped({});
    EXPECT_EQ(full.result.checks.size(), 3U);
    EXPECT_EQ(full.leftOut, 0U);
    EXPECT_EQ(full.result.netsWithNoCurrent.size(), 2U);
}

} // namespace
