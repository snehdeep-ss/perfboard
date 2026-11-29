// model Score (M4-T9, D1-T4, D1-T13b) on hand-made boards: the terms, top vs bottom, a through-hole pin
// blocking the other side, a part half outside, a part in a notch of the outline, placement areas and
// keepouts, and a part's own legality. Edge rules: ScoreEdgesTest.cpp; pad pairs: ScorePairsTest.cpp; gaps:
// ScoreGapsTest.cpp; random boards and allocations: ScorePropertyTest.cpp.

#include "perfboard/model/Score.hpp"

#include "ScoreTestBoards.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::k_nmPerMm;
using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::model::test;

// On a 30 x 20 mm board (outline box): T1 and T2 on top, overlapping by 1 x 2 mm; B1 on the bottom right over
// them (never overlaps a top part); OUT half outside the board on the right. Pads: T1 and T2 share net N0.
Board HandBoard()
{
    BoardBuilder builder({"N0"});
    builder.SetOutlineBox(MmBox(0, 0, 30, 20));
    const Box twoByTwo = MmBox(-1, -1, 1, 1);
    const PartIndex t1 =
        builder.AddPart({"t1", "T1", {Mm(5, 5), 0.0, 1.0, 1.0}, false, false, twoByTwo, false, Nm(0)});
    builder.AddPad({t1, Mm(0, 0), NetIndex{0}, std::nullopt});
    const PartIndex t2 =
        builder.AddPart({"t2", "T2", {Mm(6, 5), 0.0, 1.0, 1.0}, false, false, twoByTwo, false, Nm(0)});
    builder.AddPad({t2, Mm(0, 0), NetIndex{0}, std::nullopt});
    static_cast<void>(
        builder.AddPart({"b1", "B1", {Mm(5.5, 5), 0.0, 1.0, 1.0}, true, false, twoByTwo, false, Nm(0)}));
    static_cast<void>(
        builder.AddPart({"out", "OUT", {Mm(30, 10), 0.0, 1.0, 1.0}, false, false, twoByTwo, false, Nm(0)}));
    return builder.Build();
}

TEST(ScoreTest, TermsOfAHandMadeBoard)
{
    const Board board = HandBoard();
    Scorer scorer(board);
    const ScoreTerms& terms = scorer.GetTermsConst();
    EXPECT_EQ(terms.hpwlNm, k_nmPerMm); // T1 and T2's pads 1 mm apart
    EXPECT_EQ(terms.overlapNm2, 2 * k_nmPerMm * k_nmPerMm);
    EXPECT_EQ(terms.overlapPairs, 1); // the bottom part overlaps neither top part
    EXPECT_EQ(terms.partsOutside, 1);
    EXPECT_DOUBLE_EQ(Combine(terms, {}), 1.0 + 10.0 * 2.0 + 100.0);
    // T2 moved 5 mm right: no overlap left, HPWL +5 mm.
    EXPECT_EQ(scorer.MoveChange({1}, {Mm(11, 5), Ddeg(0)}, false),
              (ScoreTerms{5 * k_nmPerMm, -2 * k_nmPerMm * k_nmPerMm, -1, 0}));
    // T2 flipped to the bottom in place: it now overlaps B1 (1.5 x 2 mm), not T1.
    EXPECT_EQ(scorer.MoveChange({1}, {Mm(6, 5), Ddeg(0)}, true),
              (ScoreTerms{0, -2 * k_nmPerMm * k_nmPerMm + 3 * k_nmPerMm * k_nmPerMm, 0, 0}));
    // OUT moved fully inside: one part fewer outside.
    EXPECT_EQ(scorer.MoveChange({3}, {Mm(20, 10), Ddeg(0)}, false).partsOutside, -1);
    EXPECT_EQ(scorer.GetTermsConst(), terms); // questions don't change the kept placement
}

// D1-T13b: on a 30 x 20 mm board, T (top, 4 x 4 mm courtyard at 10, 10) has two through-hole pins 2 mm apart,
// each hole area 0.8 x 0.8 mm; B (bottom, 2 x 2 mm) starts at 10.5, 10, over T's right pin only.
Board ThroughHoleBoard()
{
    BoardBuilder builder({"N0", "N1"});
    builder.SetOutlineBox(MmBox(0, 0, 30, 20));
    const PartIndex t = builder.AddPart(
        {"t", "T", {Mm(10, 10), 0.0, 1.0, 1.0}, false, false, MmBox(-2, -2, 2, 2), false, Nm(0)});
    for (const double x : {-1.0, 1.0}) {
        PadInput pin{t, Mm(x, 0), NetIndex{x < 0 ? 0U : 1U}, std::nullopt};
        pin.libHole = MmBox(x - 0.4, -0.4, x + 0.4, 0.4);
        builder.AddPad(pin);
    }
    static_cast<void>(builder.AddPart(Square("B", Mm(10.5, 10), true)));
    return builder.Build();
}

TEST(ScoreTest, AThroughHolePinBlocksTheOtherSide)
{
    const Board board = ThroughHoleBoard();
    ASSERT_EQ(board.HoleCount(), 2U);
    Scorer scorer(board);
    const std::int64_t mm2 = k_nmPerMm * k_nmPerMm;
    // B's courtyard (9.5..11.5) covers the right hole area (10.6..11.4) wholly: one overlap, 0.64 mm².
    EXPECT_EQ(scorer.GetTermsConst().overlapPairs, 1);
    EXPECT_EQ(scorer.GetTermsConst().overlapNm2, 64 * mm2 / 100);
    EXPECT_FALSE(scorer.IsPartLegal({1}));
    EXPECT_FALSE(scorer.IsPartLegal({0})); // T's pin is under B: T is not legal either
    // B over both pins, half of each (0.4 x 0.8 mm): two overlaps, the same area.
    const ScoreTerms overBoth = scorer.MoveChange({1}, {Mm(10, 10), Ddeg(0)}, true);
    EXPECT_EQ(overBoth.overlapPairs, 1);
    EXPECT_EQ(overBoth.overlapNm2, 0);
    // B on the top side over the pins: an ordinary courtyard overlap with T instead (all of B, 2 x 2 mm).
    const ScoreTerms onTop = scorer.MoveChange({1}, {Mm(10.5, 10), Ddeg(0)}, false);
    EXPECT_EQ(onTop.overlapPairs, 0); // one cross overlap gone, one same-side pair instead
    EXPECT_EQ(onTop.overlapNm2, 4 * mm2 - 64 * mm2 / 100); // B's whole box lies in T's courtyard
    // T flipped to the bottom in place: its own holes never block it; it now overlaps B on the same side.
    const ScoreTerms flipped = scorer.MoveChange({0}, {Mm(10, 10), Ddeg(0)}, true);
    EXPECT_EQ(flipped.overlapPairs, 0);
    EXPECT_EQ(flipped.overlapNm2, 4 * mm2 - 64 * mm2 / 100);
    // B moved away: nothing left, both parts legal.
    EXPECT_EQ(scorer.ApplyMove({1}, {Mm(20, 10), Ddeg(0)}, true), (ScoreTerms{0, -64 * mm2 / 100, -1, 0}));
    EXPECT_TRUE(scorer.IsPartLegal({0}));
    EXPECT_TRUE(scorer.IsPartLegal({1}));
    // A moved pin follows its part: T moved under B's new place (on top, B on the bottom) blocks it again.
    EXPECT_EQ(scorer.MoveChange({0}, {Mm(20, 10), Ddeg(0)}, false).overlapPairs, 2); // half of each pin
}

// D1-T13b: on a 40 x 30 mm board, M (top, 4 x 4 mm courtyard at 10, 10) has a mounting hole 12 mm to its
// right, far outside its courtyard (as cm5's module), hole area 3 x 3 mm; B (bottom, 2 x 2 mm) sits at 22,
// 10, wholly under that hole.
Board MountingHoleBoard()
{
    BoardBuilder builder({"N0"});
    builder.SetOutlineBox(MmBox(0, 0, 40, 30));
    const PartIndex m = builder.AddPart(
        {"m", "M", {Mm(10, 10), 0.0, 1.0, 1.0}, false, false, MmBox(-2, -2, 2, 2), false, Nm(0)});
    PadInput hole{m, Mm(12, 0), std::nullopt, std::nullopt};
    hole.libHole = MmBox(10.5, -1.5, 13.5, 1.5);
    builder.AddPad(hole);
    static_cast<void>(builder.AddPart(Square("B", Mm(22, 10), true)));
    return builder.Build();
}

TEST(ScoreTest, AHoleOutsideItsCourtyardBlocksTheOtherSideToo)
{
    const Board board = MountingHoleBoard();
    Scorer scorer(board);
    const std::int64_t mm2 = k_nmPerMm * k_nmPerMm;
    EXPECT_EQ(scorer.GetTermsConst().overlapPairs, 1);
    EXPECT_EQ(scorer.GetTermsConst().overlapNm2, 4 * mm2); // all of B
    EXPECT_FALSE(scorer.IsPartLegal({0}));
    EXPECT_FALSE(scorer.IsPartLegal({1}));
    // The hole follows M: M 5 mm right puts it past B (25.5..28.5).
    EXPECT_EQ(scorer.MoveChange({0}, {Mm(15, 10), Ddeg(0)}, false).overlapPairs, -1);
    // And turns with M: a quarter turn puts it above M, away from B.
    EXPECT_EQ(scorer.MoveChange({0}, {Mm(10, 10), Ddeg(900)}, false).overlapPairs, -1);
    // B moved away, then M flipped to the bottom in place: nothing meets.
    EXPECT_EQ(scorer.ApplyMove({1}, {Mm(30, 20), Ddeg(0)}, true), (ScoreTerms{0, -4 * mm2, -1, 0}));
    EXPECT_EQ(scorer.ApplyMove({0}, {Mm(10, 10), Ddeg(0)}, true), ScoreTerms{});
    // A hole outside its part's courtyard blocks its own side too (no courtyard overlap would catch it): B
    // under it on the bottom, M's side now, meets it though the courtyards are apart, and B on the top as
    // well.
    EXPECT_EQ(scorer.MoveChange({1}, {Mm(22, 10), Ddeg(0)}, true), (ScoreTerms{0, 4 * mm2, 1, 0}));
    EXPECT_EQ(scorer.MoveChange({1}, {Mm(22, 10), Ddeg(0)}, false), (ScoreTerms{0, 4 * mm2, 1, 0}));
    EXPECT_TRUE(scorer.IsPartLegal({0}));
    EXPECT_TRUE(scorer.IsPartLegal({1}));
}

// A rectangle as one outline ring.
// On a 40 x 20 mm board with a 10 x 8 mm notch in its top edge (x 10..20): placement area P (x 0..9) holds
// A (inside it) and B (sticking out of it); C sits in the notch (inside the outline's box, off the board); a
// keepout KT forbids footprints on F.Cu (x 25..35, y 2..8), KB on B.Cu (y 12..18). D (top) is in KT, E
// (bottom) is in KT too but on the other side, F (bottom) is in KB, G (top) only touches KT's left edge. An
// area whose parts KiCad can't know (U) counts nothing.
Board RuledHandBoard()
{
    BoardBuilder builder({});
    builder.SetOutline(
        {{Mm(0, 0), Mm(10, 0), Mm(10, 8), Mm(20, 8), Mm(20, 0), Mm(40, 0), Mm(40, 20), Mm(0, 20)}});
    const PartIndex a = builder.AddPart(Square("A", Mm(4, 4), false));
    const PartIndex b = builder.AddPart(Square("B", Mm(8.5, 10), false));
    static_cast<void>(builder.AddPart(Square("C", Mm(15, 4), false)));
    static_cast<void>(builder.AddPart(Square("D", Mm(30, 5), false)));
    static_cast<void>(builder.AddPart(Square("E", Mm(30, 5), true)));
    static_cast<void>(builder.AddPart(Square("F", Mm(30, 15), true)));
    static_cast<void>(builder.AddPart(Square("G", Mm(24, 5), false)));
    RuleArea place = MmArea("P", MmRing(0, 0, 9, 19), {"F.Cu", "B.Cu"});
    place.isPlacementArea = true;
    place.parts = {a.value, b.value};
    builder.AddRuleArea(place);
    RuleArea unknown = MmArea("U", MmRing(0, 0, 1, 1), {"F.Cu"});
    unknown.isPlacementArea = true;
    unknown.arePartsKnown = false;
    builder.AddRuleArea(unknown);
    RuleArea top = MmArea("KT", MmRing(25, 2, 35, 8), {"F.Cu"});
    top.noFootprints = true;
    builder.AddRuleArea(top);
    RuleArea bottom = MmArea("KB", MmRing(25, 12, 35, 18), {"B.Cu"});
    bottom.noFootprints = true;
    builder.AddRuleArea(bottom);
    return builder.Build();
}

TEST(ScoreTest, TheRealOutlinePlacementAreasAndKeepoutsAreCounted)
{
    const Board board = RuledHandBoard();
    Scorer scorer(board);
    const ScoreTerms& terms = scorer.GetTermsConst();
    EXPECT_EQ(terms.partsOutside, 1);      // C, in the notch
    EXPECT_EQ(terms.areaViolations, 1);    // B
    EXPECT_EQ(terms.keepoutViolations, 3); // D, F and G (touching counts, as KiCad's DRC)
    EXPECT_DOUBLE_EQ(Combine(terms, {}), 100.0 * 5);
    const auto change = [&scorer](const std::uint32_t part, const Point& at, const bool isBottom) {
        return scorer.MoveChange({part}, {at, Ddeg(0)}, isBottom);
    };
    EXPECT_EQ(change(1, Mm(5, 10), false).areaViolations, -1);      // B into P
    EXPECT_EQ(change(0, Mm(12, 10), false).areaViolations, 1);      // A out of P (still on the board)
    EXPECT_EQ(change(2, Mm(15, 15), false).partsOutside, -1);       // C below the notch
    EXPECT_EQ(change(3, Mm(30, 5), true).keepoutViolations, -1);    // D flipped: KT is F.Cu only
    EXPECT_EQ(change(4, Mm(30, 5), false).keepoutViolations, 1);    // E flipped to the top, in KT
    EXPECT_EQ(change(6, Mm(23.9, 5), false).keepoutViolations, -1); // G a hair left: no longer touching
    EXPECT_EQ(change(0, Mm(0.5, 4), false),                         // A half off the board and out of P
              (ScoreTerms{0, 0, 0, 1, 1, 0}));
}

TEST(ScoreTest, ThePartsOwnLegalityAndAPreviewOfIt)
{
    const Board board = RuledHandBoard(); // A legal; B out of its area; C in the notch; D, F, G in keepouts
    Scorer scorer(board);
    EXPECT_TRUE(scorer.IsPartLegal({0}));
    EXPECT_FALSE(scorer.IsPartLegal({1}));
    EXPECT_FALSE(scorer.IsPartLegal({2}));
    EXPECT_FALSE(scorer.IsPartLegal({3}));
    EXPECT_TRUE(scorer.IsPartLegal({4})); // E: on the bottom, where KT doesn't apply (and D is on the top)
    EXPECT_FALSE(scorer.IsPartLegal({5}));
    EXPECT_FALSE(scorer.IsPartLegal({6}));
    const Scorer::MovePreview into = scorer.PreviewMove({1}, {Mm(5, 10), Ddeg(0)}, false);
    EXPECT_TRUE(into.isPartLegal);
    EXPECT_EQ(into.change.areaViolations, -1);
    EXPECT_FALSE(scorer.PreviewMove({1}, {Mm(4, 4.5), Ddeg(0)}, false).isPartLegal); // onto A
    EXPECT_EQ(scorer.ApplyMove({1}, {Mm(5, 10), Ddeg(0)}, false), into.change); // the preview's work reused
    EXPECT_TRUE(scorer.IsPartLegal({1}));
}

} // namespace
