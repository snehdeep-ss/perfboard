// PlacementWhy (L1-P2) on hand-made boards: each part named gets one entry per rule it breaks in the
// placement, in rule order, with the other part or rule area, and whether it broke the same rule on the board
// as given; the movable parts breaking a rule as given are counted, in all, too close, and by rule; a part
// legal in the placement gets no entry.

#include "perfboard/solvers/PlacementWhy.hpp"

#include "HandBoards.hpp"
#include "perfboard/solvers/FixedParts.hpp"

#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard;
using namespace perfboard::solvers;
using namespace perfboard::solvers::test;

constexpr std::size_t At(const PlacementRule rule)
{
    return static_cast<std::size_t>(rule);
}

// On a 30 x 20 mm board, all 2 x 2 mm on the top: R1 at 5, 10 and R2 at 5.5, 10 (overlapping as given), C1 at
// 10, 10, and U1 at 20, 10, locked (so fixed).
model::Board Board()
{
    model::BoardBuilder builder({"N"});
    builder.SetOutlineBox(MmBox(0, 0, 30, 20));
    static_cast<void>(AddTwoPadPart(builder, Part("R1", 5, 10), 0, 0));
    static_cast<void>(AddTwoPadPart(builder, Part("R2", 5.5, 10), 0, 0));
    static_cast<void>(AddTwoPadPart(builder, Part("C1", 10, 10), 0, 0));
    model::PartInput u1 = Part("U1", 20, 10);
    u1.isLocked = true;
    static_cast<void>(AddTwoPadPart(builder, u1, 0, 0));
    return builder.Build();
}

TEST(PlacementWhyTest, EachPartsRulesAndTheBoardAsGiven)
{
    const model::Board board = Board();
    const PlacementJob job;
    const FixedParts fixed(board, job);
    ASSERT_TRUE(fixed.IsFixed({3}));
    // R1 on U1, R2 alone now, C1 half off the board's right edge.
    Placement placement = AsPlaced(board);
    placement.poses[0].anchor = Mm(20.5, 10);
    placement.poses[2].anchor = Mm(29.5, 10);
    const std::vector<model::PartIndex> parts{{0}, {1}, {2}, {3}};
    const PlacementWhy why = ExplainPlacement(board, job, fixed, placement, parts);
    EXPECT_EQ(why.breaks, (std::vector<RuleBreak>{{{0}, PlacementRule::k_Overlap, {3}, true},
                                                  {{2}, PlacementRule::k_OffBoard, {}, false},
                                                  {{3}, PlacementRule::k_Overlap, {0}, false}}));
    EXPECT_EQ(why.asGiven.movableBreaking, 2); // R1 and R2; U1 is fixed and was legal anyway
    EXPECT_EQ(why.asGiven.tooClose, 2);
    std::array<std::int64_t, k_placementRuleCount> byRule{};
    byRule[At(PlacementRule::k_Overlap)] = 2;
    EXPECT_EQ(why.asGiven.byRule, byRule);
}

TEST(PlacementWhyTest, TheJobsGapIsARuleAsGivenToo)
{
    // With a 4 mm gap (each courtyard grows 2 mm), as given R1 and R2 overlap and each meets C1 through the
    // gap. In the placement C1 is far from the others and R2 is 3 mm from R1: only the gap is broken, a rule
    // both broke as given too.
    const model::Board board = Board();
    PlacementJob job;
    job.gapNm = Nm(4'000'000);
    const FixedParts fixed(board, job);
    Placement placement = AsPlaced(board);
    placement.poses[1].anchor = Mm(10, 10);
    placement.poses[2].anchor = Mm(10, 3);
    const std::vector<model::PartIndex> parts{{0}, {1}, {2}};
    const PlacementWhy why = ExplainPlacement(board, job, fixed, placement, parts);
    EXPECT_EQ(why.breaks, (std::vector<RuleBreak>{{{0}, PlacementRule::k_Gap, {1}, true},
                                                  {{1}, PlacementRule::k_Gap, {0}, true}}));
    EXPECT_EQ(why.asGiven.movableBreaking, 3);
    EXPECT_EQ(why.asGiven.tooClose, 3);
    EXPECT_EQ(why.asGiven.byRule[At(PlacementRule::k_Overlap)], 2); // R1 and R2
    EXPECT_EQ(why.asGiven.byRule[At(PlacementRule::k_Gap)], 3);     // each of them with C1, and C1
}

TEST(PlacementWhyTest, OnlyMovablePartsCountAsGivenAndNoneWhenNoneMoves)
{
    const model::Board board = Board();
    PlacementJob job;
    job.fixed = {{1}}; // R2 kept where it is: the overlap as given is then R1's only
    const FixedParts fixed(board, job);
    const PlacementWhy why = ExplainPlacement(board, job, fixed, AsPlaced(board), {});
    EXPECT_TRUE(why.breaks.empty());
    EXPECT_EQ(why.asGiven.movableBreaking, 1);
    PlacementJob both;
    both.fixed = {{0}, {1}}; // neither moves: no movable part breaks a rule as given
    const FixedParts bothFixed(board, both);
    EXPECT_EQ(ExplainPlacement(board, both, bothFixed, AsPlaced(board), {}).asGiven, AsGivenCounts{});
}

} // namespace
