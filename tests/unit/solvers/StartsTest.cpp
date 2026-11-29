// solvers Starts (D1-T7), on a hand-made board: the heap puts the given parts in rows left of the board, none
// overlapping, the tallest first; the scramble puts them inside the board, the same for the same seed; every
// other part, angle and side stays as it was.

#include "perfboard/solvers/Starts.hpp"

#include "HandBoards.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/model/Score.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard;
using solvers::test::AddTwoPadPart;
using solvers::test::Mm;
using solvers::test::MmBox;
using solvers::test::Part;

// Eight parts on a 20 x 10 mm board: R1..R6 of 3 x 2 mm, U1 of 6 x 4 mm, R7 turned 90°.
model::Board EightParts()
{
    model::BoardBuilder builder({"N"});
    builder.SetOutlineBox(MmBox(0, 0, 20, 10));
    for (int i = 0; i < 6; ++i) {
        static_cast<void>(
            AddTwoPadPart(builder, Part("R" + std::to_string(i + 1), 2.0 + 3 * i, 5, 3, 2), 0, std::nullopt));
    }
    static_cast<void>(AddTwoPadPart(builder, Part("U1", 10, 5, 6, 4), 0, std::nullopt));
    model::PartInput turned = Part("R7", 18, 8, 3, 2);
    turned.pose.angleDegrees = 90.0;
    static_cast<void>(AddTwoPadPart(builder, turned, 0, std::nullopt));
    return builder.Build();
}

TEST(StartsTest, TheHeapPutsThePartsInRowsLeftOfTheBoard)
{
    const model::Board board = EightParts();
    const std::vector<std::uint32_t> parts{0, 1, 2, 3, 5, 6, 7}; // all but R5
    const solvers::Placement heap = solvers::Heap(board, parts);
    model::Scorer scorer(board);
    const model::ScoreTerms terms = scorer.ScoreCandidate(heap.poses, heap.sides);
    EXPECT_EQ(terms.overlapPairs, 0);
    EXPECT_EQ(terms.partsOutside, 7);
    const model::Box u1 = model::BoxAt(model::Box{Mm(-3, -2), Mm(3, 2)}, heap.poses[6]);
    EXPECT_EQ(u1.min, Mm(-25, 0)); // the tallest first: at the row's start, the board's width from its end
    for (const std::uint32_t p : parts) {
        const model::Box box = model::BoxAt(board.GetLibCourtyard({p}), heap.poses[p]);
        EXPECT_LE(box.max.x, Mm(-5, 0).x); // 5 mm left of the board
        EXPECT_GE(box.min.x, Mm(-25, 0).x);
        EXPECT_EQ(heap.poses[p].angle, board.GetPose({p}).angle);
    }
    EXPECT_EQ(heap.poses[4], board.GetPose({4})); // R5 stays
    EXPECT_EQ(heap.sides, solvers::AsPlaced(board).sides);
}

TEST(StartsTest, TheScramblePutsThePartsOnTheBoardTheSameForTheSameSeed)
{
    const model::Board board = EightParts();
    const std::vector<std::uint32_t> parts{1, 6};
    const solvers::Placement a = solvers::Scramble(board, parts, 3);
    EXPECT_EQ(a, solvers::Scramble(board, parts, 3));
    EXPECT_NE(a, solvers::Scramble(board, parts, 4));
    for (const std::uint32_t p : parts) {
        EXPECT_GE(a.poses[p].anchor.x, Mm(0, 0).x);
        EXPECT_LE(a.poses[p].anchor.x, Mm(20, 0).x);
        EXPECT_GE(a.poses[p].anchor.y, Mm(0, 0).y);
        EXPECT_LE(a.poses[p].anchor.y, Mm(0, 10).y);
    }
    EXPECT_EQ(a.poses[0], board.GetPose({0}));
}

} // namespace
