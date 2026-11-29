// Tests for FindingSet (perfboard/kernel/FindingSet.hpp, M5-T9): the kept findings after each checked edit,
// and what the edit made new, changed and resolved. Hand-made findings, no KiCad.

#include "perfboard/kernel/FindingSet.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

using perfboard::kernel::EditFindings;
using perfboard::kernel::Finding;
using perfboard::kernel::FindingScope;
using perfboard::kernel::FindingSet;
using perfboard::kernel::UnconnectedChange;
using perfboard::kicad::NotCheckedReason;
using DrcResult = perfboard::kicad::BoardInspector::DrcResult;
using perfboard::kicad::ScopedDrcResult;

// An item of part `part` (empty: a track, a via or a drawing).
perfboard::kicad::BoardInspector::ViolationItem Item(std::string id, const std::string& part = {},
                                                     std::string net = {})
{
    return {
        .id = std::move(id), .refdes = part.empty() ? "" : "R" + part, .net = std::move(net), .partId = part};
}

Finding Make(std::string type, std::vector<perfboard::kicad::BoardInspector::ViolationItem> items,
             std::string message = "m", std::int64_t xNm = 0)
{
    Finding finding;
    finding.type = std::move(type);
    finding.items = std::move(items);
    finding.message = std::move(message);
    finding.xNm = xNm;
    finding.isError = true;
    return finding;
}

// Each finding as its key and message: DrcViolation has no ==.
std::vector<std::pair<FindingSet::Key, std::string>> Keys(const std::vector<Finding>& findings)
{
    std::vector<std::pair<FindingSet::Key, std::string>> keys;
    keys.reserve(findings.size());
    for (const Finding& finding : findings) {
        keys.emplace_back(FindingSet::KeyOf(finding), finding.message);
    }
    return keys;
}

DrcResult Full(std::vector<Finding> findings)
{
    DrcResult full;
    full.violations = std::move(findings);
    return full;
}

ScopedDrcResult Check(std::vector<Finding> findings,
                      std::vector<perfboard::kicad::TypeNotChecked> notChecked = {})
{
    ScopedDrcResult check;
    check.drc.violations = std::move(findings);
    check.typesNotChecked = std::move(notChecked);
    return check;
}

FindingScope MovedPart(const std::string& part, std::set<std::string> nets = {})
{
    return {.partIds = {part}, .itemIds = {}, .danglingIds = {}, .nets = std::move(nets)};
}

// A courtyard overlap of parts 1 and 2, and a clearance of part 3's pad and a track.
std::vector<Finding> Board()
{
    return {Make("courtyards_overlap", {Item("p1", "p1"), Item("p2", "p2")}),
            Make("clearance", {Item("pad3", "p3"), Item("t1")}, "clearance 0.2; actual 0.1", 5)};
}

TEST(FindingSetTest, WithNoFullDrcNothingIsKnown)
{
    FindingSet set;
    const EditFindings edit = set.Update(MovedPart("p1"), Check(Board()));
    EXPECT_FALSE(edit.hasBase);
    EXPECT_TRUE(edit.appeared.empty());
    EXPECT_TRUE(set.ListFindings().empty());
}

TEST(FindingSetTest, AMoveOntoAPartIsNewAndBackIsResolved)
{
    FindingSet set;
    set.Reset(Full({Board()[1]}), 3, {});
    EXPECT_EQ(set.GetBaseRevision(), 3U);
    // p1 moved onto p2: the overlap is new; p3's clearance doesn't name p1, so it stays as it is.
    const EditFindings onto = set.Update(MovedPart("p1"), Check({Board()[0]}));
    ASSERT_TRUE(onto.hasBase);
    ASSERT_EQ(onto.appeared.size(), 1U);
    EXPECT_EQ(onto.appeared[0].type, "courtyards_overlap");
    EXPECT_TRUE(onto.resolved.empty());
    EXPECT_EQ(set.ListFindings().size(), 2U);
    // Moved back: resolved, as it was.
    const EditFindings back = set.Update(MovedPart("p1"), Check({}));
    EXPECT_TRUE(back.appeared.empty());
    ASSERT_EQ(back.resolved.size(), 1U);
    EXPECT_EQ(back.resolved[0].type, "courtyards_overlap");
    EXPECT_EQ(Keys(set.ListFindings()), Keys({Board()[1]}));
}

TEST(FindingSetTest, TheSameKeyWithAnotherTextIsOneChangedFinding)
{
    FindingSet set;
    set.Reset(Full(Board()), 0, {});
    Finding closer = Board()[1];
    closer.message = "clearance 0.2; actual 0.05";
    const EditFindings edit = set.Update(MovedPart("p3"), Check({closer}));
    EXPECT_TRUE(edit.appeared.empty());
    EXPECT_TRUE(edit.resolved.empty());
    ASSERT_EQ(edit.changed.size(), 1U);
    EXPECT_EQ(edit.changed[0].message, closer.message);
}

TEST(FindingSetTest, SilkLeavesThePlaceOut)
{
    const Finding silk = Make("silk_overlap", {Item("s1", "p1"), Item("s2", "p2")}, "silk", 10);
    FindingSet set;
    set.Reset(Full({silk}), 0, {});
    Finding moved = silk;
    moved.xNm = 99; // KiCad reports another point of the same overlap
    EXPECT_TRUE(set.Update(MovedPart("p1"), Check({moved})).changed.empty());
    Finding clearance = Board()[1];
    set.Reset(Full({clearance}), 0, {});
    clearance.xNm = 99;
    EXPECT_EQ(set.Update(MovedPart("p3"), Check({clearance})).changed.size(), 1U);
}

TEST(FindingSetTest, ExcludedFindingsKeepTheirMarkAndLosingItIsAChange)
{
    Finding excluded = Board()[0];
    excluded.isExcluded = true;
    excluded.exclusionComment = "by design";
    FindingSet set;
    set.Reset(Full({}), 0, {});
    const EditFindings onto = set.Update(MovedPart("p1"), Check({excluded}));
    ASSERT_EQ(onto.appeared.size(), 1U);
    EXPECT_TRUE(onto.appeared[0].isExcluded);
    EXPECT_EQ(onto.appeared[0].exclusionComment, "by design");
    const Finding notExcluded = Board()[0]; // the exclusion's place no longer matches: a real finding now
    const EditFindings moved = set.Update(MovedPart("p2"), Check({notExcluded}));
    ASSERT_EQ(moved.changed.size(), 1U);
    EXPECT_FALSE(moved.changed[0].isExcluded);
}

TEST(FindingSetTest, PoursAreNeverKept)
{
    const Finding pour = Make("clearance", {Item("pad3", "p3"), Item("zone1", "", "GND")});
    FindingSet set;
    set.Reset(Full({pour, Board()[1]}), 0, {"zone1"});
    EXPECT_EQ(Keys(set.ListFindings()), Keys({Board()[1]}));
}

TEST(FindingSetTest, UnconnectedItemsAreKeptPerNet)
{
    const auto unconnected = [](const std::string& a, const std::string& b, const std::string& net) {
        return Make("unconnected_items", {Item(a, "", net), Item(b, "", net)});
    };
    FindingSet set;
    set.Reset(Full({unconnected("a", "b", "VCC"), unconnected("c", "d", "GND")}), 0, {});
    // Other pairs named, the same count on VCC: no change. GND gains one.
    const EditFindings edit = set.Update(
        MovedPart("p1", {"VCC", "GND"}),
        Check({unconnected("x", "y", "VCC"), unconnected("c", "d", "GND"), unconnected("e", "f", "GND")}));
    EXPECT_EQ(edit.unconnected, (std::vector<UnconnectedChange>{{.net = "GND", .before = 1, .after = 2}}));
    EXPECT_EQ(set.GetUnconnectedPerNetConst().at("GND"), 2);
    EXPECT_TRUE(edit.appeared.empty());
}

// The library types too: a turn can change them (M5-T9's judged run saw it on a demo board).
TEST(FindingSetTest, TypesNotCheckedGoStaleNearTheEdit)
{
    const Finding bridge = Make("solder_mask_bridge", {Item("pad1", "p1"), Item("t9")});
    const Finding farBridge = Make("solder_mask_bridge", {Item("pad7", "p7"), Item("t8")});
    const Finding library = Make("lib_footprint_mismatch", {Item("p1", "p1")});
    FindingSet set;
    set.Reset(Full({bridge, farBridge, library}), 0, {});
    const EditFindings edit = set.Update(
        MovedPart("p1"),
        Check({}, {{.type = "solder_mask_bridge", .reason = NotCheckedReason::k_FullDrcOnly},
                   {.type = "lib_footprint_mismatch", .reason = NotCheckedReason::k_FullDrcOnly}}));
    EXPECT_EQ(edit.madeStale, 2);
    EXPECT_EQ(edit.staleTotal, 2);
    EXPECT_EQ(Keys(set.ListStaleFindings()), Keys({library, bridge}));
    EXPECT_EQ(set.GetUncoveredTypesConst(),
              (std::set<std::string>{"lib_footprint_mismatch", "solder_mask_bridge"}));
}

TEST(FindingSetTest, AMovedBoardEdgeMakesItsTypesStaleEverywhereAndTheirNewOnesUnknown)
{
    const Finding edge = Make("copper_edge_clearance", {Item("t5"), Item("edge")});
    FindingSet set;
    set.Reset(Full({edge}), 0, {});
    const EditFindings moved = set.Update(
        MovedPart("j15"),
        Check({}, {{.type = "copper_edge_clearance", .reason = NotCheckedReason::k_BoardEdgeMoved}}));
    EXPECT_EQ(moved.madeStale, 1);
    // A later edit checks the type again near itself: what it finds there can't be called new.
    const Finding near = Make("copper_edge_clearance", {Item("pad1", "p1"), Item("edge")});
    const EditFindings later = set.Update(MovedPart("p1"), Check({near}));
    EXPECT_TRUE(later.appeared.empty());
    EXPECT_EQ(later.notKnownBefore, 1);
}

TEST(FindingSetTest, ReNettedPlaceAndDanglingItemsAreAboutTheEdit)
{
    const Finding dangling = Make("track_dangling", {Item("t1")});
    const Finding placed = Make("items_not_allowed", {Item("v1")});
    FindingSet set;
    set.Reset(Full({dangling, placed}), 0, {});
    const FindingScope scope{.partIds = {"k1"}, .itemIds = {"v1"}, .danglingIds = {"t1"}, .nets = {}};
    const EditFindings edit = set.Update(scope, Check({}));
    EXPECT_EQ(edit.resolved.size(), 2U);
    EXPECT_TRUE(set.ListFindings().empty());
}

TEST(FindingSetTest, AFailedCheckOrForgetLeavesNothingKnown)
{
    FindingSet set;
    set.Reset(Full(Board()), 0, {});
    ScopedDrcResult failed = Check({});
    failed.drc.failure = "stopped";
    EXPECT_FALSE(set.Update(MovedPart("p1"), failed).hasBase);
    EXPECT_FALSE(set.HasBase());
    set.Reset(Full(Board()), 2, {});
    set.Forget();
    EXPECT_FALSE(set.HasBase());
    DrcResult partial = Full(Board());
    partial.failure = "stopped";
    set.Reset(partial, 4, {});
    EXPECT_FALSE(set.HasBase());
}

} // namespace

namespace {

// Two findings with one key (a pair can fail twice): the one that stays is matched exactly, so the other is
// resolved, never "changed into the one that stays" (the reviewer's case).
TEST(FindingSetTest, ADuplicateKeyPairsExactMatchesFirst)
{
    const Finding a = Make("clearance", {Item("pad3", "p3"), Item("t1")}, "actual 0.05", 1);
    const Finding b = Make("clearance", {Item("pad3", "p3"), Item("t1")}, "actual 0.10", 2);
    FindingSet set;
    set.Reset(Full({a, b}), 0, {});
    const EditFindings edit = set.Update(MovedPart("p3"), Check({b}));
    EXPECT_TRUE(edit.changed.empty());
    EXPECT_TRUE(edit.appeared.empty());
    EXPECT_EQ(Keys(edit.resolved), Keys({a}));
}

// A key whose kept findings are one stale and one fresh: the fresh one is compared, the stale one only
// refreshed or dropped, never called resolved.
TEST(FindingSetTest, AGroupOfStaleAndFreshNeverResolvesTheStaleOne)
{
    const Finding one = Make("copper_edge_clearance", {Item("pad1", "p1"), Item("edge")}, "actual 0.01", 1);
    FindingSet set;
    set.Reset(Full({one}), 0, {});
    // A board edge moved: the kept edge finding goes stale.
    static_cast<void>(set.Update(
        MovedPart("j15"),
        Check({}, {{.type = "copper_edge_clearance", .reason = NotCheckedReason::k_BoardEdgeMoved}})));
    const Finding two = Make("copper_edge_clearance", {Item("pad1", "p1"), Item("edge")}, "actual 0.02", 2);
    // p1 moves: the check finds `two` only; `one` (stale) is gone, which this edit can't tell from an earlier
    // one.
    const EditFindings edit = set.Update(MovedPart("p1"), Check({two}));
    EXPECT_TRUE(edit.resolved.empty());
    EXPECT_TRUE(edit.changed.empty());
    EXPECT_EQ(Keys(set.ListFindings()), Keys({two}));
    EXPECT_TRUE(set.ListStaleFindings().empty());
}

} // namespace
