// solvers EdgeRules (D1-T6): a bad job comes back as an error naming the problem, and the start puts each
// edge-ruled part on its edge with its rule's angle.

#include "perfboard/solvers/EdgeRules.hpp"

#include "HandBoards.hpp"
#include "perfboard/core/EngineException.hpp"

#include <cmath>
#include <gtest/gtest.h>
#include <limits>
#include <string>

namespace {

using namespace perfboard;
using model::BoardEdge;
using model::EdgeRule;
using model::PartIndex;
using solvers::PlacementJob;
using solvers::test::AddTwoPadPart;
using solvers::test::Mm;
using solvers::test::MmBox;
using solvers::test::Part;

// R1 and R2 free, U1 locked, on a 40 x 20 mm board (or with no outline).
model::Board SmallBoard(const bool hasOutline)
{
    model::BoardBuilder builder({"N"});
    if (hasOutline) {
        builder.SetOutlineBox(MmBox(0, 0, 40, 20));
    }
    static_cast<void>(AddTwoPadPart(builder, Part("R1", 10, 10), 0, std::nullopt));
    static_cast<void>(AddTwoPadPart(builder, Part("R2", 20, 10), 0, std::nullopt));
    model::PartInput u1 = Part("U1", 30, 10);
    u1.isLocked = true;
    static_cast<void>(AddTwoPadPart(builder, u1, 0, std::nullopt));
    return builder.Build();
}

// The message CheckJob throws for `job` on `board` ("" if it accepts the job).
std::string Refusal(const model::Board& board, const PlacementJob& job)
{
    try {
        solvers::CheckJob(board, job);
    } catch (const core::EngineException& error) {
        EXPECT_EQ(error.GetCode(), core::ErrorCode::k_InvalidArgument);
        return error.what();
    }
    return "";
}

PlacementJob WithRule(const EdgeRule& rule)
{
    PlacementJob job;
    job.edgeRules = {rule};
    return job;
}

TEST(EdgeRulesTest, ABadJobIsRefusedWithItsReason)
{
    const model::Board board = SmallBoard(true);
    const EdgeRule ok{PartIndex{0}, BoardEdge::k_Bottom, 0.5, core::Nm(0), std::nullopt};
    EXPECT_EQ(Refusal(board, WithRule(ok)), "");
    PlacementJob outOfRange;
    outOfRange.fixed = {PartIndex{7}};
    EXPECT_NE(Refusal(board, outOfRange).find("the fixed list names part 7"), std::string::npos);
    EXPECT_NE(Refusal(SmallBoard(false), WithRule(ok)).find("closed outline"), std::string::npos);
    PlacementJob twice = WithRule(ok);
    twice.edgeRules.push_back({PartIndex{0}, BoardEdge::k_Top, std::nullopt, core::Nm(0), std::nullopt});
    EXPECT_NE(Refusal(board, twice).find("R1 has more than one edge rule"), std::string::npos);
    EdgeRule far = ok;
    far.along = 1.5;
    EXPECT_NE(Refusal(board, WithRule(far)).find("1.5 along the side"), std::string::npos);
    far.along = std::numeric_limits<double>::quiet_NaN();
    EXPECT_NE(Refusal(board, WithRule(far)).find("along the side"), std::string::npos);
    EdgeRule negative = ok;
    negative.overhangNm = core::Nm(-1);
    EXPECT_NE(Refusal(board, WithRule(negative)).find("negative overhang"), std::string::npos);
    EdgeRule locked = ok;
    locked.part = PartIndex{2};
    EXPECT_NE(Refusal(board, WithRule(locked)).find("U1 has an edge rule but can't move (locked)"),
              std::string::npos);
    PlacementJob listed = WithRule(ok);
    listed.fixed = {PartIndex{0}};
    EXPECT_NE(Refusal(board, listed).find("in the job's fixed list"), std::string::npos);
    PlacementJob notAsked = WithRule(ok);
    notAsked.movable = {PartIndex{1}};
    EXPECT_NE(Refusal(board, notAsked).find("not in the job's movable list"), std::string::npos);
    EdgeRule nowhere = ok;
    nowhere.edge = static_cast<BoardEdge>(9);
    EXPECT_NE(Refusal(board, WithRule(nowhere)).find("names no side"), std::string::npos);
}

TEST(EdgeRulesTest, BadNumbersAndListsAreRefused)
{
    const model::Board board = SmallBoard(true);
    PlacementJob negative;
    negative.moves = -1;
    EXPECT_NE(Refusal(board, negative).find("can't be negative"), std::string::npos);
    PlacementJob endless;
    endless.moves = solvers::k_maxMoves + 1;
    EXPECT_NE(Refusal(board, endless).find("moves per seed: at most"), std::string::npos);
    endless.moves = solvers::k_maxMoves;
    EXPECT_EQ(Refusal(board, endless), "");
    PlacementJob late;
    late.timeBudgetMs = -5;
    EXPECT_NE(Refusal(board, late).find("can't be negative"), std::string::npos);
    PlacementJob weighted;
    weighted.weights.perOverlapMm2 = -1.0;
    EXPECT_NE(Refusal(board, weighted).find("a score weight is -1"), std::string::npos);
    weighted.weights.perOverlapMm2 = std::numeric_limits<double>::quiet_NaN();
    EXPECT_NE(Refusal(board, weighted).find("weights are numbers of 0 or more"), std::string::npos);
    weighted.weights.perOverlapMm2 = 1.0;
    weighted.weights.perPairMm = -2.0;
    EXPECT_NE(Refusal(board, weighted).find("a score weight is -2"), std::string::npos);
    PlacementJob paired; // the board has 6 pads
    paired.padPairs = {{model::PadIndex{0}, model::PadIndex{5}}};
    EXPECT_EQ(Refusal(board, paired), "");
    paired.padPairs.push_back({model::PadIndex{6}, model::PadIndex{0}});
    EXPECT_NE(Refusal(board, paired).find("a pad pair names pad 6 or 0, but the board has 6 pads"),
              std::string::npos);
    PlacementJob both;
    both.fixed = {PartIndex{0}};
    both.movable = {PartIndex{0}};
    EXPECT_NE(Refusal(board, both).find("R1 is in both the fixed and the movable list"), std::string::npos);
    PlacementJob unknown;
    unknown.movable = {PartIndex{9}};
    EXPECT_NE(Refusal(board, unknown).find("the movable list names part 9"), std::string::npos);
}

TEST(EdgeRulesTest, BadGapsAreRefused)
{
    const model::Board board = SmallBoard(true);
    PlacementJob gapped;
    gapped.gapNm = solvers::k_maxGapNm;
    gapped.partGaps = {{PartIndex{1}, core::Nm(0)}, {PartIndex{2}, core::Nm(500'000)}};
    EXPECT_EQ(Refusal(board, gapped), "");
    gapped.gapNm = core::Nm(-1);
    EXPECT_NE(Refusal(board, gapped).find("the gap between parts is -1 nm: a gap is 0 to 10000000 nm"),
              std::string::npos);
    gapped.gapNm = core::Nm(solvers::k_maxGapNm.GetValue() + 1);
    EXPECT_NE(Refusal(board, gapped).find("a gap is 0 to"), std::string::npos);
    gapped.gapNm = core::Nm(0);
    gapped.partGaps.push_back({PartIndex{1}, core::Nm(1)});
    EXPECT_NE(Refusal(board, gapped).find("R2 has more than one gap of its own"), std::string::npos);
    gapped.partGaps = {{PartIndex{0}, core::Nm(-3)}};
    EXPECT_NE(Refusal(board, gapped).find("R1's gap is -3 nm"), std::string::npos);
    gapped.partGaps = {{PartIndex{5}, core::Nm(0)}};
    EXPECT_NE(Refusal(board, gapped).find("a part's own gap names part 5"), std::string::npos);
}

TEST(EdgeRulesTest, TheStartPutsARuledPartOnItsEdgeWithItsAngle)
{
    const model::Board board = SmallBoard(true);
    PlacementJob job =
        WithRule({PartIndex{1}, BoardEdge::k_Right, std::nullopt, core::Nm(0), core::Ddeg(900)});
    model::Scorer scorer(board, job.edgeRules);
    solvers::Placement placement = solvers::AsPlaced(board);
    solvers::StartOnEdges(scorer, placement, job);
    EXPECT_EQ(placement.poses[1], (model::SearchPose{Mm(39, 10), core::Ddeg(900)})); // its face on x 40
    EXPECT_EQ(scorer.GetTermsConst().edgeViolations, 0);
    EXPECT_EQ(placement.poses[0], board.GetPose({0})); // no rule: as it was
}

} // namespace
