// solvers Legaliser (D1-T6), on hand-made boards: a pile of parts spread out legal, a board too small never
// called legal, fixed parts' problems named apart, an edge-ruled part slid along its edge, the same result
// twice.

#include "perfboard/solvers/Legaliser.hpp"

#include "HandBoards.hpp"
#include "perfboard/solvers/EdgeRules.hpp"

#include <gtest/gtest.h>
#include <string>

namespace {

using namespace perfboard;
using model::PartIndex;
using solvers::FixedParts;
using solvers::Legaliser;
using solvers::PlacementJob;
using solvers::test::AddTwoPadPart;
using solvers::test::Mm;
using solvers::test::MmBox;
using solvers::test::Part;

// `count` parts of `size` mm square, all piled at (x, y) on a w x h mm board; the first `locked` of them
// locked.
// NOLINTBEGIN(bugprone-easily-swappable-parameters): how many, how big, the board, how many locked
model::Board Pile(const int count, const double size, const double w, const double h, const int locked = 0)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    model::BoardBuilder builder({"N"});
    builder.SetOutlineBox(MmBox(0, 0, w, h));
    for (int i = 0; i < count; ++i) {
        model::PartInput part = Part("R" + std::to_string(i + 1), w / 2, h / 2, size, size);
        part.isLocked = i < locked;
        static_cast<void>(AddTwoPadPart(builder, part, 0, std::nullopt));
    }
    return builder.Build();
}

struct Legalised
{
    solvers::LegaliseResult result;
    model::ScoreTerms terms;
    solvers::Placement placement;
};

Legalised Legalise(const model::Board& board, const PlacementJob& job)
{
    solvers::CheckJob(board, job);
    const FixedParts fixed(board, job);
    model::Scorer scorer(board, job.edgeRules);
    Legalised out{{}, {}, solvers::AsPlaced(board)};
    solvers::StartOnEdges(scorer, out.placement, job);
    Legaliser legaliser(board, job, fixed);
    out.result = legaliser.Run(scorer, out.placement);
    out.terms = scorer.GetTermsConst();
    return out;
}

TEST(LegaliserTest, APileOfPartsIsSpreadOutLegal)
{
    const model::Board board = Pile(12, 2.0, 30, 20);
    const Legalised out = Legalise(board, {});
    EXPECT_TRUE(out.result.isLegal);
    EXPECT_TRUE(out.result.illegalParts.empty());
    EXPECT_EQ(out.terms.overlapPairs, 0);
    EXPECT_EQ(out.terms.partsOutside, 0);
    EXPECT_GE(out.result.moves, 11);
    EXPECT_EQ(Legalise(board, {}).placement, out.placement); // the same every time
}

TEST(LegaliserTest, ABoardTooSmallIsNeverCalledLegal)
{
    const model::Board board = Pile(10, 5.0, 10, 10); // room for 4
    const Legalised out = Legalise(board, {});
    EXPECT_FALSE(out.result.isLegal);
    EXPECT_GE(out.result.illegalParts.size(), 6U);
    EXPECT_GT(out.terms.overlapPairs + out.terms.partsOutside, 0);
}

TEST(LegaliserTest, FixedPartsProblemsAreNamedApart)
{
    const model::Board board = Pile(3, 2.0, 30, 20, 2); // R1 and R2 locked on top of each other, R3 too
    const Legalised out = Legalise(board, {});
    EXPECT_TRUE(out.result.isLegal); // every movable part legal
    ASSERT_EQ(out.result.illegalFixedParts.size(), 2U);
    EXPECT_EQ(out.result.illegalFixedParts[0], PartIndex{0});
    EXPECT_EQ(out.terms.overlapPairs, 1); // only the two locked ones
}

TEST(LegaliserTest, AnEdgeRuledPartSlidesAlongItsEdge)
{
    PlacementJob job;
    job.edgeRules = {{PartIndex{1}, model::BoardEdge::k_Bottom, std::nullopt, core::Nm(0), std::nullopt}};
    // Put R1 where R2's rule first puts it: the bottom edge's middle.
    model::BoardBuilder builder({"N"});
    builder.SetOutlineBox(MmBox(0, 0, 30, 20));
    model::PartInput r1 = Part("R1", 15, 19);
    r1.isLocked = true;
    static_cast<void>(AddTwoPadPart(builder, r1, 0, std::nullopt));
    static_cast<void>(AddTwoPadPart(builder, Part("R2", 15, 10), 0, std::nullopt));
    const model::Board blocked = builder.Build();
    const Legalised out = Legalise(blocked, job);
    EXPECT_TRUE(out.result.isLegal);
    EXPECT_EQ(out.terms.edgeViolations, 0);
    EXPECT_EQ(out.terms.overlapPairs, 0);
    EXPECT_EQ(out.placement.poses[1].anchor.y, Mm(0, 19).y); // still on the bottom edge
    EXPECT_NE(out.placement.poses[1].anchor.x, Mm(15, 0).x); // beside R1
}

} // namespace
