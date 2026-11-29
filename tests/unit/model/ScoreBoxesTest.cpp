// model Score (B602): the overlap test uses each courtyard's box in board axes, never its true shape (BACKLOG
// B54). A part turned 45° gets a box much larger than its courtyard, so two parts whose courtyards are apart
// can still "overlap" by our rule: on a board with many parts at 45° this alone can leave no legal placement.
// This pins today's rule, so a change to it (exact shapes, B54) changes this test.

#include "ScoreTestBoards.hpp"
#include "perfboard/model/Score.hpp"

#include <gtest/gtest.h>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::model::test;

// On a 20 x 20 mm board: A, a 3 x 1 mm courtyard turned 45° at (5, 5); B, a 1 x 1 mm courtyard at (6.6, 6.6).
// A's box reaches 1.414 mm from its middle in x and y, so it covers B's corner (6.1, 6.1) by 0.314 x 0.314
// mm. A's true courtyard does not: in A's own frame that corner is 1.556 mm along A's long side, past its 1.5
// mm.
Board TurnedPartBoard()
{
    BoardBuilder builder({});
    builder.SetOutlineBox(MmBox(0, 0, 20, 20));
    static_cast<void>(builder.AddPart(
        {"a", "A", {Mm(5, 5), 45.0, 1.0, 1.0}, false, false, MmBox(-1.5, -0.5, 1.5, 0.5), false, Nm(0)}));
    static_cast<void>(builder.AddPart(
        {"b", "B", {Mm(6.6, 6.6), 0.0, 1.0, 1.0}, false, false, MmBox(-0.5, -0.5, 0.5, 0.5), false, Nm(0)}));
    return builder.Build();
}

TEST(ScoreBoxesTest, APartTurned45DegreesOverlapsByItsBoxNotItsCourtyard)
{
    const Board board = TurnedPartBoard();
    const Scorer scorer(board);
    EXPECT_EQ(scorer.GetTermsConst().overlapPairs, 1);
    EXPECT_GT(scorer.GetTermsConst().overlapNm2, 0);
}

} // namespace
