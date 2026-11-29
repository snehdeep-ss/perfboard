// model Score's gaps (D1c-T4) on hand-made boards: two parts closer than their gap meet, at it too (touching
// grown boxes meet, as courtyards do), 1 nm further they don't; a real overlap is not a gap; different gaps
// add up by halves; a query reaches a big gap in another grid cell; parts on the other side keep none; a move
// that clears a gap; no gaps and gaps of 0 score the same. Random boards with gaps: ScorePropertyTest.cpp.

#include "ScoreTestBoards.hpp"
#include "perfboard/model/Score.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::k_nmPerMm;
using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::model::test;

constexpr std::int64_t k_mm2 = k_nmPerMm * k_nmPerMm;

// On a 30 x 20 mm board: A (2 x 2 mm) at 5, 5 on top; B (2 x 2 mm) at `bX`, 5 on the side `isBottom`.
Board TwoParts(const double bX, const bool isBottom = false)
{
    BoardBuilder builder({});
    builder.SetOutlineBox(MmBox(0, 0, 30, 20));
    static_cast<void>(builder.AddPart(Square("A", Mm(5, 5), false)));
    static_cast<void>(builder.AddPart(Square("B", Mm(bX, 5), isBottom)));
    return builder.Build();
}

TEST(ScoreGapsTest, TwoPartsCloserThanTheirGapMeetOnlyThroughIt)
{
    const Board board = TwoParts(7.5); // 0.5 mm apart
    const std::vector<Nm> gaps{Nm(k_nmPerMm), Nm(k_nmPerMm)};
    Scorer scorer(board, {}, {}, gaps);
    const ScoreTerms& terms = scorer.GetTermsConst();
    EXPECT_EQ(terms.overlapPairs, 1);
    EXPECT_EQ(terms.gapPairs, 1);
    EXPECT_EQ(terms.overlapNm2, k_mm2 * 3 / 2); // the grown boxes share 0.5 x 3 mm
    EXPECT_FALSE(scorer.IsPartLegal({0}));
    EXPECT_FALSE(scorer.IsPartLegal({1}));
    Scorer without(board);
    EXPECT_EQ(without.GetTermsConst().overlapPairs, 0);
    EXPECT_TRUE(without.IsPartLegal({1}));
}

TEST(ScoreGapsTest, AtTheGapTheyStillMeetAndOneNanometreFurtherNot)
{
    const std::vector<Nm> gaps{Nm(k_nmPerMm), Nm(k_nmPerMm)};
    const Board atGap = TwoParts(8.0); // 1 mm apart: the grown boxes touch
    Scorer touching(atGap, {}, {}, gaps);
    EXPECT_EQ(touching.GetTermsConst().overlapPairs, 1);
    EXPECT_EQ(touching.GetTermsConst().gapPairs, 1);
    EXPECT_EQ(touching.GetTermsConst().overlapNm2, 0);
    EXPECT_FALSE(touching.IsPartLegal({1}));
    // 1 nm further: B moved there, then kept.
    const SearchPose further{{Nm(8 * k_nmPerMm + 1), Nm(5 * k_nmPerMm)}, Ddeg(0)};
    const ScoreTerms change = touching.ApplyMove({1}, further, false);
    EXPECT_EQ(change.overlapPairs, -1);
    EXPECT_EQ(change.gapPairs, -1);
    EXPECT_EQ(touching.GetTermsConst().overlapPairs, 0);
    EXPECT_TRUE(touching.IsPartLegal({1}));
}

TEST(ScoreGapsTest, ARealOverlapIsNoGapNotKept)
{
    const Board board = TwoParts(6.0); // overlapping 1 x 2 mm
    const std::vector<Nm> gaps{Nm(k_nmPerMm), Nm(k_nmPerMm)};
    const Scorer scorer(board, {}, {}, gaps);
    EXPECT_EQ(scorer.GetTermsConst().overlapPairs, 1);
    EXPECT_EQ(scorer.GetTermsConst().gapPairs, 0);
    EXPECT_EQ(scorer.GetTermsConst().overlapNm2, 2 * k_mm2 * 3); // grown: 2 x 3 mm
}

TEST(ScoreGapsTest, DifferentGapsAddUpByHalves)
{
    // A keeps 2 mm, B none: they must stand more than 1 mm apart.
    const std::vector<Nm> gaps{Nm(2 * k_nmPerMm), Nm(0)};
    const Board close = TwoParts(7.9); // 0.9 mm apart (the scorer keeps the board: it must outlive it)
    const Scorer near(close, {}, {}, gaps);
    EXPECT_EQ(near.GetTermsConst().gapPairs, 1);
    const Board far = TwoParts(8.1); // 1.1 mm apart
    const Scorer apart(far, {}, {}, gaps);
    EXPECT_EQ(apart.GetTermsConst().overlapPairs, 0);
    // An odd gap: each box grows by half of it, rounded down (1 nm less in all).
    const std::vector<Nm> odd{Nm(1), Nm(1)};
    const Board touching = TwoParts(7.0); // touching courtyards: a real meeting either way
    const Scorer rounded(touching, {}, {}, odd);
    EXPECT_EQ(rounded.GetTermsConst().gapPairs, 0);
    EXPECT_EQ(rounded.GetTermsConst().overlapNm2, 0); // rounded up, they would share 2 nm x 2 mm
}

TEST(ScoreGapsTest, AQueryReachesAPartWithABigGapInAnotherCell)
{
    // The grid's cells are the median part's largest side (2 mm): A keeps 6 mm, B none, 2.5 mm apart in other
    // cells. From B's side the query must look as far as A's half gap (3 mm), not its own (0).
    const std::vector<Nm> gaps{Nm(6 * k_nmPerMm), Nm(0)};
    const Board board = TwoParts(9.5);
    Scorer scorer(board, {}, {}, gaps);
    EXPECT_EQ(scorer.GetTermsConst().gapPairs, 1);
    EXPECT_FALSE(scorer.IsPartLegal({1}));
    EXPECT_EQ(scorer.MoveChange({1}, {Mm(11.5, 5), Ddeg(0)}, false).gapPairs, -1); // 4.5 mm apart: clear
}

TEST(ScoreGapsTest, PartsOnTheOtherSideKeepNoGap)
{
    const Board board = TwoParts(7.5, true); // B on the bottom, 0.5 mm from A
    const std::vector<Nm> gaps{Nm(k_nmPerMm), Nm(k_nmPerMm)};
    Scorer scorer(board, {}, {}, gaps);
    EXPECT_EQ(scorer.GetTermsConst().overlapPairs, 0);
    EXPECT_TRUE(scorer.IsPartLegal({1}));
    // Flipped to the top in place, it meets A through the gaps.
    EXPECT_EQ(scorer.MoveChange({1}, {Mm(7.5, 5), Ddeg(0)}, false).gapPairs, 1);
}

TEST(ScoreGapsTest, NoGapsAndGapsOfZeroScoreTheSame)
{
    const Board board = TwoParts(6.5);
    Scorer none(board);
    const std::vector<Nm> zeros{Nm(0), Nm(0)};
    Scorer zero(board, {}, {}, zeros);
    EXPECT_EQ(none.GetTermsConst(), zero.GetTermsConst());
    EXPECT_EQ(none.MoveChange({1}, {Mm(9, 5), Ddeg(900)}, false),
              zero.MoveChange({1}, {Mm(9, 5), Ddeg(900)}, false));
}

} // namespace
