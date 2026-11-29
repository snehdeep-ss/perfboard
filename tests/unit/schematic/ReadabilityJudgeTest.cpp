// schematic JudgeBar and JudgeSecondHalf (M8b2-T3, T2.2 and T2.6 rules 4 and 7): every number of R1 to R5
// just inside and just outside its bar, the engineer's own on R4 and R5, and exit check 1's second half by
// its two lines (75 % of the judged pairs, at least 39 judged), every number worked out by hand in the
// comments.

#include "perfboard/schematic/Readability.hpp"

#include <array>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types

// Counts in which only number `index` (0 for R1 ... 4 for R5) has a value: top / bottom. The others have
// none.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the number, then its top and bottom
ReadabilityCounts OneNumber(const std::size_t index, const std::int64_t top, const std::int64_t bottom)
{
    ReadabilityCounts counts;
    switch (index) {
    case 0:
        counts.labels = top;
        counts.signalNets = bottom;
        break;
    case 1:
        counts.crossings = top;
        counts.signalNets = bottom;
        break;
    case 2:
        counts.pieceWire = top;
        counts.halfPerimeter = bottom;
        break;
    case 3:
        counts.hasGroups = true;
        counts.smallInGroup = top;
        counts.smallWithGroup = bottom;
        break;
    default:
        counts.wiredSignalPins = top;
        counts.signalPins = bottom;
        break;
    }
    return counts;
}

struct BarEdge
{
    std::size_t index;
    std::int64_t meets; // of 10,000
    std::int64_t misses;
};

TEST(ReadabilityJudgeTest, EachNumberMeetsItsBarJustInsideAndMissesJustOutside)
{
    // The bar (T2.2): R1 <= 1.3043, R2 <= 0.2528, R3 <= 1.4973 (lower is better), R4 >= 52.21 %, R5 >= 47.68
    // % (higher is better); in ten-thousandths, one step past each edge misses.
    const std::array<BarEdge, k_scoreCount> edges{
        {{0, 13'043, 13'044}, {1, 2'528, 2'529}, {2, 14'973, 14'974}, {3, 5'221, 5'220}, {4, 4'768, 4'767}}};
    for (const BarEdge& edge : edges) {
        SCOPED_TRACE(edge.index + 1);
        EXPECT_EQ(JudgeBar(OneNumber(edge.index, edge.meets, 10'000), std::nullopt).at(edge.index),
                  Verdict::k_MeetsBar);
        EXPECT_EQ(JudgeBar(OneNumber(edge.index, edge.misses, 10'000), std::nullopt).at(edge.index),
                  Verdict::k_Misses);
    }
}

TEST(ReadabilityJudgeTest, RFourAndRFiveBelowTheBarPassByTheEngineersOwnOnly)
{
    // Both values below are under their bars (R4 52.21 %, R5 47.68 %).
    // R4: ours 1 of 2 (50 %) against the engineer's 5 of 10 (50 %): equal, no worse. Ours 4 of 9 (44.4 %)
    // against 5 of 10: worse, a miss.
    EXPECT_EQ(JudgeBar(OneNumber(3, 1, 2), OneNumber(3, 5, 10)).at(3), Verdict::k_NoWorseThanEngineer);
    EXPECT_EQ(JudgeBar(OneNumber(3, 4, 9), OneNumber(3, 5, 10)).at(3), Verdict::k_Misses);
    // R5: ours 2 of 5 (40 %) against the engineer's 4 of 10 (40 %): equal, no worse. Ours 3 of 8 (37.5 %): a
    // miss.
    EXPECT_EQ(JudgeBar(OneNumber(4, 2, 5), OneNumber(4, 4, 10)).at(4), Verdict::k_NoWorseThanEngineer);
    EXPECT_EQ(JudgeBar(OneNumber(4, 3, 8), OneNumber(4, 4, 10)).at(4), Verdict::k_Misses);
}

// `passing` designs with all five numbers passing, `missing` with all five missing, `unjudged` with all five
// not judged (in that order, named d0, d1, ...).
std::vector<DesignVerdicts> Designs(const int passing, const int missing, const int unjudged)
{
    std::vector<DesignVerdicts> designs;
    const auto add = [&designs](const int count, const Verdict verdict) {
        for (int i = 0; i < count; ++i) {
            DesignVerdicts design{"d" + std::to_string(designs.size()), false, {}};
            design.verdicts.fill(verdict);
            designs.push_back(design);
        }
    };
    add(passing, Verdict::k_MeetsBar);
    add(missing, Verdict::k_Misses);
    add(unjudged, Verdict::k_NotJudged);
    return designs;
}

TEST(ReadabilityJudgeTest, TheSecondHalfPassesAtExactlySeventyFivePercent)
{
    // 6 designs pass, 2 miss: 40 judged, 30 pass; 30 x 100 = 3,000 >= 75 x 40 = 3,000. The 10 pairs of the
    // two unjudged designs are listed.
    const SecondHalfVerdict verdict = JudgeSecondHalf(Designs(6, 2, 2));
    EXPECT_EQ(verdict.pairs, 50);
    EXPECT_EQ(verdict.judged, 40);
    EXPECT_EQ(verdict.passes, 30);
    EXPECT_EQ(verdict.notJudged.size(), 10U);
    EXPECT_EQ(verdict.notJudged.front(), "d8 R1");
    EXPECT_TRUE(verdict.IsPassed());
}

TEST(ReadabilityJudgeTest, OnePairUnderSeventyFivePercentMisses)
{
    // As above with one passing pair turned to a miss: 29 x 100 = 2,900 < 3,000.
    std::vector<DesignVerdicts> designs = Designs(6, 2, 2);
    designs.front().verdicts.at(0) = Verdict::k_Misses;
    const SecondHalfVerdict verdict = JudgeSecondHalf(designs);
    EXPECT_EQ(verdict.passes, 29);
    EXPECT_FALSE(verdict.isShareMet);
    EXPECT_FALSE(verdict.IsPassed());
}

TEST(ReadabilityJudgeTest, ThirtyEightJudgedPairsMissTheSecondLine)
{
    // 8 designs all pass (40 judged), then 2 pairs of the first turned "not judged": 38 judged, all pass; 38
    // < 39.
    std::vector<DesignVerdicts> designs = Designs(8, 0, 2);
    designs.front().verdicts.at(0) = Verdict::k_NotJudged;
    designs.front().verdicts.at(1) = Verdict::k_NotJudged;
    const SecondHalfVerdict verdict = JudgeSecondHalf(designs);
    EXPECT_EQ(verdict.judged, 38);
    EXPECT_TRUE(verdict.isShareMet);
    EXPECT_FALSE(verdict.isJudgedCountMet);
    EXPECT_FALSE(verdict.IsPassed());
}

TEST(ReadabilityJudgeTest, ARefusedDesignCountsFiveMisses)
{
    // 8 designs pass (40), one refused although its verdicts say "meets": 45 judged, 40 pass, 4,000 >= 3,375.
    std::vector<DesignVerdicts> designs = Designs(9, 0, 1);
    designs.at(8).isRefused = true;
    const SecondHalfVerdict verdict = JudgeSecondHalf(designs);
    EXPECT_EQ(verdict.judged, 45);
    EXPECT_EQ(verdict.passes, 40);
}

} // namespace
