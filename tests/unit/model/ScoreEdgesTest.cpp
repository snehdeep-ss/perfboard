// model Score's edge rules (D1-T6, D1-T7; ScoreEdges.cpp): a rule met at its side within the overhang and
// pulling from afar, snapping onto the edge, the ends of a side, overhangs, notches, the rule a part meets as
// placed, and the real outline straight out from the part.

#include "ScoreTestBoards.hpp"
#include "perfboard/model/Score.hpp"

#include <gtest/gtest.h>
#include <optional>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::k_nmPerMm;
using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::model::test;

// A 40 x 20 mm board: A (2 x 2 mm) pinned to the bottom edge at its middle with 1 mm of overhang allowed, B
// (2 x 2 mm) to the left edge anywhere, C free. A ring with a notch in the top edge (x 10..20, down to y 8)
// when `isNotched`, C pinned to the top edge then.
Board EdgeBoard(const bool isNotched)
{
    BoardBuilder builder({});
    if (isNotched) {
        builder.SetOutline(
            {{Mm(0, 0), Mm(10, 0), Mm(10, 8), Mm(20, 8), Mm(20, 0), Mm(40, 0), Mm(40, 20), Mm(0, 20)}});
    } else {
        builder.SetOutlineBox(MmBox(0, 0, 40, 20));
    }
    static_cast<void>(builder.AddPart(Square("A", Mm(20, 10), false)));
    static_cast<void>(builder.AddPart(Square("B", Mm(10, 10), false)));
    static_cast<void>(builder.AddPart(Square("C", Mm(30, 10), false)));
    return builder.Build();
}

std::vector<EdgeRule> EdgeRules()
{
    return {{PartIndex{0}, BoardEdge::k_Bottom, 0.5, Nm(1'000'000), std::nullopt},
            {PartIndex{1}, BoardEdge::k_Left, std::nullopt, Nm(0), std::nullopt}};
}

TEST(ScoreEdgesTest, AnEdgeRuleIsMetAtItsSideWithinTheOverhangAndPullsFromAfar)
{
    const Board board = EdgeBoard(false);
    Scorer scorer(board, EdgeRules());
    EXPECT_EQ(scorer.GetTermsConst().edgeViolations, 2); // both 10 mm away
    EXPECT_EQ(scorer.GetTermsConst().edgeDistanceNm, 8'750'000 + 8'750'000);
    const auto at = [&scorer](const std::uint32_t part, const double x, const double y) {
        return scorer.MoveChange({part}, {Mm(x, y), Ddeg(0)}, false);
    };
    const ScoreTerms before = scorer.GetTermsConst();
    const auto after = [&before](const ScoreTerms& change) { return Plus(before, change); };
    EXPECT_EQ(after(at(0, 20, 18.9)).edgeViolations, 1); // A's face 0.1 mm inside the edge: met
    EXPECT_EQ(after(at(0, 20, 19.5)).partsOutside, 0); // 0.5 mm past it: met, and the overhang isn't outside
    EXPECT_EQ(after(at(0, 20, 19.5)).edgeViolations, 1);
    const ScoreTerms tooFar = after(at(0, 20, 20.5)); // 1.5 mm past: 0.5 mm too far, and outside
    EXPECT_EQ(tooFar.edgeViolations, 2);
    EXPECT_EQ(tooFar.edgeDistanceNm, 500'000 + 8'750'000);
    EXPECT_EQ(tooFar.partsOutside, 1);
    EXPECT_EQ(after(at(0, 25, 18.9)).edgeDistanceNm, 4'750'000 + 8'750'000); // 5 mm right of the middle
    EXPECT_EQ(after(at(1, 1, 3)).edgeViolations, 1);                         // B on the left edge, anywhere
    EXPECT_EQ(after(at(1, 0.5, 10)).edgeViolations, 2); // B's face 0.5 mm past the edge: no overhang allowed
    EXPECT_DOUBLE_EQ(Combine(ScoreTerms{0, 0, 0, 0, 0, 0, 3'000'000, 2}, {}), 10.0 * 3 + 100.0 * 2);
}

TEST(ScoreEdgesTest, SnappingPutsAnEdgeRuledPartOnItsEdgeAtItsPlace)
{
    const Board board = EdgeBoard(false);
    Scorer scorer(board, EdgeRules());
    const SearchPose a = scorer.SnapToEdge({0}, {Mm(5, 5), Ddeg(900)}, false);
    EXPECT_EQ(a, (SearchPose{Mm(20, 19), Ddeg(900)})); // its middle at the bottom edge's middle, face on it
    const SearchPose b = scorer.SnapToEdge({1}, {Mm(12, 7), Ddeg(0)}, false);
    EXPECT_EQ(b, (SearchPose{Mm(1, 7), Ddeg(0)})); // along: anywhere, so it stays at y 7
    EXPECT_EQ(scorer.SnapToEdge({2}, {Mm(12, 7), Ddeg(0)}, false),
              (SearchPose{Mm(12, 7), Ddeg(0)})); // no rule
    static_cast<void>(scorer.ApplyMove({0}, a, false));
    static_cast<void>(scorer.ApplyMove({1}, b, false));
    EXPECT_EQ(scorer.GetTermsConst().edgeViolations, 0);
    EXPECT_EQ(scorer.GetTermsConst().edgeDistanceNm, 0);
    EXPECT_TRUE(scorer.IsPartLegal({0}));
}

TEST(ScoreEdgesTest, AlongZeroAndOnePutAPartAtTheEndsOfItsSide)
{
    const Board board = EdgeBoard(false); // 40 x 20 mm; A is 2 x 2 mm
    for (const double along : {0.0, 1.0}) {
        const std::vector<EdgeRule> rules{{PartIndex{0}, BoardEdge::k_Bottom, along, Nm(0), std::nullopt}};
        Scorer scorer(board, rules);
        const SearchPose snapped = scorer.SnapToEdge({0}, {Mm(20, 10), Ddeg(0)}, false);
        EXPECT_EQ(snapped,
                  (SearchPose{Mm(along == 0.0 ? 1 : 39, 19), Ddeg(0)})); // its side flush with the corner
        EXPECT_EQ(Plus(scorer.GetTermsConst(), scorer.MoveChange({0}, snapped, false)).edgeViolations, 0);
        EXPECT_EQ(Plus(scorer.GetTermsConst(), scorer.MoveChange({0}, snapped, false)).partsOutside, 0);
    }
}

TEST(ScoreEdgesTest, AnOverhangNeverPutsAPartWhollyPastTheEdgeOnTheBoard)
{
    const Board board = EdgeBoard(false);
    const std::vector<EdgeRule> rules{
        {PartIndex{0}, BoardEdge::k_Bottom, std::nullopt, Nm(5'000'000), std::nullopt}};
    Scorer scorer(board, rules); // A is 2 mm deep, its overhang 5 mm
    const auto at = [&scorer](const double y) {
        return Plus(scorer.GetTermsConst(), scorer.MoveChange({0}, {Mm(20, y), Ddeg(0)}, false));
    };
    EXPECT_EQ(at(20.5).partsOutside, 0); // 1.5 mm of 2 past the edge: allowed
    EXPECT_EQ(at(21.0).partsOutside, 1); // wholly past it, touching: off the board
    EXPECT_EQ(at(23.0).partsOutside, 1); // further out
}

TEST(ScoreEdgesTest, AnEdgeRuledPartFlushAgainstANotchWallSeesTheNotchFloor)
{
    const Board board = EdgeBoard(true); // the top notch: x 10..20, floor at y 8
    const std::vector<EdgeRule> rules{{PartIndex{2}, BoardEdge::k_Top, std::nullopt, Nm(0), std::nullopt}};
    const Scorer scorer(board, rules);
    // C (2 mm wide) with its left side on the notch's left wall, x 10: the edge straight out is the floor.
    EXPECT_EQ(scorer.SnapToEdge({2}, {Mm(11, 15), Ddeg(0)}, false), (SearchPose{Mm(11, 9), Ddeg(0)}));
}

TEST(ScoreEdgesTest, AnEdgeRuleAsPlacedIsTheNearestSideAndTheRuleIsMetThere)
{
    BoardBuilder builder({});
    builder.SetOutlineBox(MmBox(0, 0, 40, 20));
    static_cast<void>(builder.AddPart(Square("R", Mm(39, 10), false)));   // flush on the right edge
    static_cast<void>(builder.AddPart(Square("D", Mm(30, 19.5), false))); // 0.5 mm past the bottom edge
    static_cast<void>(builder.AddPart(Square("M", Mm(20, 10), false)));   // far from every edge
    static_cast<void>(builder.AddPart(Square("L", Mm(2, 5), false)));     // 1 mm inside the left edge
    PartInput turned = Square("T", Mm(39, 15), false);
    turned.pose.angleDegrees = 90.0;
    static_cast<void>(builder.AddPart(turned));
    const Board board = builder.Build();
    const Scorer scorer(board);
    const Nm within(2'000'000);
    // Each rule as placed, or a rule no test expects (so a missing one fails every check on it).
    const auto ruleOf = [&scorer, &within](const std::uint32_t part) {
        const std::optional<EdgeRule> rule = scorer.EdgeRuleAsPlaced({part}, within);
        EXPECT_TRUE(rule.has_value()) << "part " << part;
        return rule.value_or(EdgeRule{{99}, BoardEdge::k_Top, std::nullopt, Nm(-1), std::nullopt});
    };
    const EdgeRule r = ruleOf(0);
    EXPECT_EQ(r.edge, BoardEdge::k_Right);
    EXPECT_EQ(r.overhangNm, Nm(0));
    EXPECT_DOUBLE_EQ(r.along.value_or(-1.0), 0.5); // its middle y 10 in the fit range 1..19
    EXPECT_EQ(r.angle, Ddeg(0));
    const EdgeRule d = ruleOf(1);
    EXPECT_EQ(d.edge, BoardEdge::k_Bottom);
    EXPECT_EQ(d.overhangNm, Nm(500'000));
    EXPECT_DOUBLE_EQ(d.along.value_or(-1.0), 29.0 / 38.0);
    EXPECT_FALSE(scorer.EdgeRuleAsPlaced({2}, within).has_value());
    const EdgeRule l = ruleOf(3);
    EXPECT_EQ(l.edge, BoardEdge::k_Left);
    EXPECT_FALSE(scorer.EdgeRuleAsPlaced({3}, Nm(999'999)).has_value()); // 1 mm inside: not within
    const EdgeRule t = ruleOf(4);
    EXPECT_EQ(t.angle, Ddeg(900));
    // Where they stand, the rules are met, except L's (1 mm inside, more than the tolerance).
    Scorer ruled(board, std::vector<EdgeRule>{r, d, l, t});
    EXPECT_EQ(ruled.GetTermsConst().edgeViolations, 1);
    EXPECT_TRUE(ruled.IsPartLegal({0}));
    EXPECT_TRUE(ruled.IsPartLegal({1}));
    EXPECT_FALSE(ruled.IsPartLegal({3}));
    EXPECT_TRUE(ruled.IsPartLegal({4}));
}

TEST(ScoreEdgesTest, TheEdgeIsTheRealOutlineStraightOutFromThePart)
{
    const Board board = EdgeBoard(true);
    const std::vector<EdgeRule> rules{{PartIndex{2}, BoardEdge::k_Top, std::nullopt, Nm(0), std::nullopt}};
    Scorer scorer(board, rules);
    // Under the notch the top edge is the notch's floor (y 8): snapping puts C's face there.
    EXPECT_EQ(scorer.SnapToEdge({2}, {Mm(15, 15), Ddeg(0)}, false), (SearchPose{Mm(15, 9), Ddeg(0)}));
    EXPECT_EQ(scorer.SnapToEdge({2}, {Mm(30, 15), Ddeg(0)}, false), (SearchPose{Mm(30, 1), Ddeg(0)}));
    EXPECT_EQ(
        Plus(scorer.GetTermsConst(), scorer.MoveChange({2}, {Mm(15, 9), Ddeg(0)}, false)).edgeViolations, 0);
}

} // namespace
