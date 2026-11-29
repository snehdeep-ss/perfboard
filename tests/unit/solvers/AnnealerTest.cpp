// solvers Annealer (D1-T6), on hand-made boards: a chain of parts gets shorter, fixed parts never move, sides
// never change unless asked, an edge-ruled part and a placement area's parts end where they must, the same
// seed gives the same placement and another seed another, the budget is tries and the clock only a safety
// stop, and Run allocates nothing (a counting operator new for this test program).

#include "perfboard/solvers/Annealer.hpp"

#include "AllocationCounter.hpp"
#include "HandBoards.hpp"
#include "perfboard/solvers/EdgeRules.hpp"
#include "perfboard/solvers/Legaliser.hpp"
#include "perfboard/solvers/Random.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <gtest/gtest.h>
#include <string>

namespace {

using namespace perfboard;
using model::PartIndex;
using solvers::Annealer;
using solvers::FixedParts;
using solvers::PlacementJob;
using solvers::test::AddTwoPadPart;
using solvers::test::Mm;
using solvers::test::MmBox;
using solvers::test::Part;

constexpr std::uint32_t k_chain = 10;

// A 60 x 40 mm outline with a notch in each side: top x 12..24 (8 deep), right y 16..28, bottom x 36..48,
// left y 12..24 (6 deep each).
std::vector<model::Point> NotchedRing()
{
    return {Mm(0, 0),   Mm(12, 0),  Mm(12, 8),  Mm(24, 8),  Mm(24, 0),  Mm(60, 0),  Mm(60, 16),
            Mm(54, 16), Mm(54, 28), Mm(60, 28), Mm(60, 40), Mm(48, 40), Mm(48, 34), Mm(36, 34),
            Mm(36, 40), Mm(0, 40),  Mm(0, 24),  Mm(6, 24),  Mm(6, 12),  Mm(0, 12)};
}

// A chain of 10 parts (2 x 2 mm, part i's right pad and part i+1's left pad on net i) on a 60 x 40 mm board
// (notched with `isNotched`). Parts 0 and 9 locked at the left and right ends; the others start scattered
// (seeded). With `hasArea`, parts 1-3 belong to a placement area on the left (x 0..30, y 0..20).
model::Board ChainBoard(const bool hasArea, const bool isNotched = false)
{
    std::vector<std::string> nets;
    for (std::uint32_t n = 0; n + 1 < k_chain; ++n) {
        nets.push_back("N" + std::to_string(n));
    }
    model::BoardBuilder builder(nets);
    if (isNotched) {
        builder.SetOutline({NotchedRing()});
    } else {
        builder.SetOutlineBox(MmBox(0, 0, 60, 40));
    }
    solvers::Random scatter(5);
    for (std::uint32_t p = 0; p < k_chain; ++p) {
        const bool isEnd = p == 0 || p == k_chain - 1;
        double x = p == 0 ? 5.0 : 55.0;
        double y = 20.0;
        if (!isEnd) {
            x = 3.0 + static_cast<double>(scatter.Below(54));
            y = 3.0 + static_cast<double>(scatter.Below(34));
        }
        model::PartInput part = Part("R" + std::to_string(p + 1), x, y);
        part.isLocked = isEnd;
        static_cast<void>(AddTwoPadPart(builder, part, p == 0 ? std::nullopt : std::optional(p - 1),
                                        p + 1 == k_chain ? std::nullopt : std::optional(p)));
    }
    if (hasArea) {
        model::RuleArea area;
        area.id = "a";
        area.name = "LEFT";
        area.layers = {"F.Cu"};
        area.outlines = {{Mm(0, 0), Mm(30, 0), Mm(30, 20), Mm(0, 20)}};
        area.box = MmBox(0, 0, 30, 20);
        area.isPlacementArea = true;
        area.parts = {1, 2, 3};
        builder.AddRuleArea(area);
    }
    return builder.Build();
}

struct Outcome
{
    solvers::Placement placement;
    model::ScoreTerms start;
    model::ScoreTerms annealed;
    model::ScoreTerms legalised;
    solvers::AnnealStats stats;
    solvers::LegaliseResult legal;
};

Outcome Search(const model::Board& board, const PlacementJob& job)
{
    solvers::CheckJob(board, job);
    const FixedParts fixed(board, job);
    model::Scorer scorer(board, job.edgeRules, job.padPairs);
    Outcome outcome;
    outcome.placement = solvers::AsPlaced(board);
    outcome.start = scorer.GetTermsConst();
    solvers::StartOnEdges(scorer, outcome.placement, job);
    Annealer annealer(board, job, fixed);
    outcome.stats = annealer.Run(scorer, outcome.placement);
    outcome.annealed = scorer.GetTermsConst();
    solvers::Legaliser legaliser(board, job, fixed);
    outcome.legal = legaliser.Run(scorer, outcome.placement);
    outcome.legalised = scorer.GetTermsConst();
    return outcome;
}

PlacementJob Job(const std::uint64_t seed)
{
    PlacementJob job;
    job.seed = seed;
    job.moves = 200'000;
    return job;
}

TEST(AnnealerTest, AChainGetsShorterAndFixedPartsNeverMove)
{
    const model::Board board = ChainBoard(false);
    const Outcome outcome = Search(board, Job(1));
    EXPECT_LT(outcome.legalised.hpwlNm * 2, outcome.start.hpwlNm); // less than half the scattered length
    EXPECT_TRUE(outcome.legal.isLegal);
    EXPECT_EQ(outcome.legalised.overlapPairs, 0);
    EXPECT_EQ(outcome.legalised.partsOutside, 0);
    for (const std::uint32_t p : {0U, k_chain - 1}) {
        EXPECT_EQ(outcome.placement.poses[p], board.GetPose({p}));
    }
    for (std::uint32_t p = 0; p < k_chain; ++p) {
        EXPECT_EQ(outcome.placement.sides[p], 0) << "no flips unless canFlip";
    }
    EXPECT_EQ(outcome.stats.tries, 200'000);
    EXPECT_GT(outcome.stats.accepted, 0);
    EXPECT_TRUE(outcome.stats.isRepeatable);
}

TEST(AnnealerTest, TheSameSeedGivesTheSamePlacementAndAnotherSeedAnother)
{
    const model::Board board = ChainBoard(false);
    const Outcome first = Search(board, Job(3));
    EXPECT_EQ(Search(board, Job(3)).placement, first.placement);
    EXPECT_NE(Search(board, Job(4)).placement, first.placement);
}

TEST(AnnealerTest, EdgeRulesAndPlacementAreasAreMet)
{
    const model::Board board = ChainBoard(true);
    PlacementJob job = Job(2);
    job.edgeRules = {
        {PartIndex{5}, model::BoardEdge::k_Top, 0.5, core::Nm(0), core::Ddeg(900)},
        {PartIndex{7}, model::BoardEdge::k_Bottom, std::nullopt, core::Nm(500'000), std::nullopt}};
    const Outcome outcome = Search(board, job);
    EXPECT_GT(outcome.start.areaViolations + outcome.start.edgeViolations, 0);
    EXPECT_EQ(outcome.legalised.areaViolations, 0);
    EXPECT_EQ(outcome.legalised.edgeViolations, 0);
    EXPECT_EQ(outcome.legalised.edgeDistanceNm, 0);
    EXPECT_TRUE(outcome.legal.isLegal);
    EXPECT_EQ(outcome.placement.poses[5].angle, core::Ddeg(900)); // the rule's angle, kept
    // At the top edge's middle, within the rule's tolerance.
    EXPECT_LE(std::abs((outcome.placement.poses[5].anchor.x - Mm(30, 0).x).GetValue()),
              model::k_edgeToleranceNm.GetValue());
}

// One side's case: the rule's `along` (pointing into that side's notch; on the rectangle, the same place on
// the straight edge), the side's length, and where the part's anchor must end up across it (its face on the
// edge, in a notch on the notch's floor).
struct SideCase
{
    model::BoardEdge edge = model::BoardEdge::k_Top;
    double along = 0.0;
    double lengthMm = 0.0;
    double acrossOnRectangleMm = 0.0;
    double acrossInNotchMm = 0.0;
};

void CheckSide(const model::Board& board, const SideCase& side, const bool isNotched)
{
    constexpr double k_toleranceMm = 0.25 + 1e-9; // the rule's tolerance, and a hair for the mm conversion
    PlacementJob job = Job(8);
    job.moves = 60'000;
    job.edgeRules = {{PartIndex{4}, side.edge, side.along, core::Nm(0), std::nullopt}};
    const Outcome outcome = Search(board, job);
    EXPECT_EQ(outcome.legalised.edgeViolations, 0);
    EXPECT_TRUE(outcome.legal.isLegal);
    const model::SearchPose& pose = outcome.placement.poses[4];
    const bool isAlongX = side.edge == model::BoardEdge::k_Top || side.edge == model::BoardEdge::k_Bottom;
    const model::Point& at = pose.anchor;
    // `along` runs over where the 2 mm part fits: its middle from 1 mm to the side's length less 1 mm.
    EXPECT_NEAR(static_cast<double>((isAlongX ? at.x : at.y).GetValue()) / 1e6,
                1.0 + side.along * (side.lengthMm - 2.0), k_toleranceMm);
    EXPECT_NEAR(static_cast<double>((isAlongX ? at.y : at.x).GetValue()) / 1e6,
                isNotched ? side.acrossInNotchMm : side.acrossOnRectangleMm, k_toleranceMm);
}

TEST(AnnealerTest, APartRuledToAnySideEndsThereOnARectangleAndOnANotchedOutline)
{
    // The part is 2 x 2 mm: its anchor 1 mm in from the edge. Notches: 8 mm deep at the top, 6 mm elsewhere.
    // On the left, its place (y 15) stays clear of the locked R1 at (5, 20), which stands in that notch:
    // courtyards that touch count as meeting (D1-T13b), so a place right against R1 couldn't be legal.
    const std::array<SideCase, 4> sides{{{model::BoardEdge::k_Top, 0.3, 60.0, 1.0, 9.0},
                                         {model::BoardEdge::k_Right, 0.55, 40.0, 59.0, 53.0},
                                         {model::BoardEdge::k_Bottom, 0.7, 60.0, 39.0, 33.0},
                                         {model::BoardEdge::k_Left, 0.37, 40.0, 1.0, 7.0}}};
    for (const bool isNotched : {false, true}) {
        const model::Board board = ChainBoard(false, isNotched);
        for (const SideCase& side : sides) {
            SCOPED_TRACE(std::to_string(static_cast<int>(side.edge)) +
                         (isNotched ? " notched" : " rectangle"));
            CheckSide(board, side, isNotched);
        }
    }
}

TEST(AnnealerTest, NoPartEndsTouchingAKeepoutThatForbidsFootprints)
{
    // The chain board with a "no footprints" keepout across its middle on the top (x 20..40, all of y).
    model::BoardBuilder builder({"N0", "N1"});
    builder.SetOutlineBox(MmBox(0, 0, 60, 40));
    for (std::uint32_t p = 0; p < 6; ++p) {
        const double x = 22.0 + 3.0 * static_cast<double>(p); // all start inside the keepout
        static_cast<void>(
            AddTwoPadPart(builder, Part("R" + std::to_string(p + 1), x, 20), p % 2, (p + 1) % 2));
    }
    model::RuleArea keepout;
    keepout.id = "k";
    keepout.name = "K";
    keepout.layers = {"F.Cu"};
    keepout.outlines = {{Mm(20, 0), Mm(40, 0), Mm(40, 40), Mm(20, 40)}};
    keepout.box = MmBox(20, 0, 40, 40);
    keepout.noFootprints = true;
    builder.AddRuleArea(keepout);
    const model::Board board = builder.Build();
    const Outcome outcome = Search(board, Job(5));
    EXPECT_EQ(outcome.start.keepoutViolations, 6);
    EXPECT_EQ(outcome.legalised.keepoutViolations, 0);
    EXPECT_TRUE(outcome.legal.isLegal);
}

TEST(AnnealerTest, TheClockOnlyStopsARunAndThenSaysSo)
{
    const model::Board board = ChainBoard(false);
    PlacementJob job = Job(1);
    job.moves = 50'000'000;
    job.timeBudgetMs = 1;
    const Outcome outcome = Search(board, job);
    EXPECT_FALSE(outcome.stats.isRepeatable);
    EXPECT_LT(outcome.stats.tries, job.moves);
    const PlacementJob byDefault; // 8 movable parts: 8 x k_movesPerPart, above k_minMoves
    EXPECT_EQ(Annealer(board, byDefault, FixedParts(board, byDefault)).GetBudget(),
              8 * solvers::k_movesPerPart);
}

// J1 (a power connector) and U1, both locked, 50 mm apart on VDD and GND, and C1 halfway: anywhere between
// them C1 adds no wire, so only its decoupling pairs (D1-T10) pull it to U1's pins.
TEST(AnnealerTest, TheDecouplingTermPullsACapacitorToItsPins)
{
    model::BoardBuilder builder({"VDD", "GND"});
    builder.SetOutlineBox(MmBox(0, 0, 60, 40));
    model::PartInput j1 = Part("J1", 5, 20);
    j1.isLocked = true;
    model::PartInput u1 = Part("U1", 55, 20);
    u1.isLocked = true;
    static_cast<void>(AddTwoPadPart(builder, j1, 0, 1));
    static_cast<void>(AddTwoPadPart(builder, u1, 0, 1));
    static_cast<void>(AddTwoPadPart(builder, Part("C1", 30, 20), 0, 1));
    const model::Board board = builder.Build();
    PlacementJob job = Job(3);
    job.padPairs = {{model::PadIndex{4}, model::PadIndex{2}}, {model::PadIndex{5}, model::PadIndex{3}}};
    const Outcome outcome = Search(board, job);
    EXPECT_EQ(outcome.start.pairDistanceNm, 50'000'000); // 25 mm to each pin
    EXPECT_TRUE(outcome.legal.isLegal);
    // Both 2 x 2 mm courtyards touch at best: each pad about 2 mm from its pin.
    EXPECT_LT(outcome.legalised.pairDistanceNm, 6'000'000);
}

TEST(AnnealerTest, RunAllocatesNothing)
{
    const model::Board board = ChainBoard(true);
    PlacementJob job = Job(6);
    job.canFlip = true;
    job.edgeRules = {{PartIndex{4}, model::BoardEdge::k_Left, std::nullopt, core::Nm(0), std::nullopt}};
    job.padPairs = {{model::PadIndex{2}, model::PadIndex{7}},
                    {model::PadIndex{3}, model::PadIndex{8}},
                    {model::PadIndex{4}, model::PadIndex{7}}}; // R2 to R4 and R5, R3 to R4: R4 in two pairs
    for (const std::int64_t gapNm : {0, 500'000}) {            // D1c-T4: with a gap between parts too
        SCOPED_TRACE(gapNm);
        job.gapNm = core::Nm(gapNm);
        const FixedParts fixed(board, job);
        model::Scorer scorer(board, job.edgeRules, job.padPairs, solvers::PartGaps(job, board.PartCount()));
        solvers::Placement placement = solvers::AsPlaced(board);
        Annealer annealer(board, job, fixed);
        solvers::test::StartCountingAllocations();
        const solvers::AnnealStats stats = annealer.Run(scorer, placement);
        EXPECT_EQ(solvers::test::StopCountingAllocations(), 0);
        EXPECT_EQ(stats.tries, job.moves);
    }
}

} // namespace
