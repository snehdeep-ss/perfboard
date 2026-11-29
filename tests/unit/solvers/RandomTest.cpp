// solvers Random (D1-T6): SplitMix64's published numbers, xoshiro256**'s from a reference written apart (in
// Python, from Blackman and Vigna's code), and the draws' ranges and spread.

#include "perfboard/solvers/Random.hpp"

#include <array>
#include <cstdint>
#include <gtest/gtest.h>

namespace {

using perfboard::solvers::Random;
using perfboard::solvers::SplitMix64;

TEST(RandomTest, SplitMix64GivesItsPublishedNumbers)
{
    std::uint64_t state = 1234567;
    for (const std::uint64_t expected :
         {6457827717110365317ULL, 3203168211198807973ULL, 9817491932198370423ULL, 4593380528125082431ULL,
          16408922859458223821ULL}) {
        EXPECT_EQ(SplitMix64(state), expected);
    }
}

TEST(RandomTest, Xoshiro256StarStarSeededBySplitMix64)
{
    Random random(42);
    for (const std::uint64_t expected :
         {1546998764402558742ULL, 6990951692964543102ULL, 12544586762248559009ULL, 17057574109182124193ULL}) {
        EXPECT_EQ(random.Next(), expected);
    }
}

TEST(RandomTest, DrawsStayInRangeAndSpreadEvenly)
{
    Random random(7);
    std::array<int, 7> counts{};
    for (int i = 0; i < 7'000; ++i) {
        const std::uint64_t below = random.Below(7);
        ASSERT_LT(below, 7U);
        ++counts.at(below);
        const std::int64_t between = random.Between(-3, 3);
        ASSERT_GE(between, -3);
        ASSERT_LE(between, 3);
        const double unit = random.Unit();
        ASSERT_GE(unit, 0.0);
        ASSERT_LT(unit, 1.0);
    }
    for (const int count : counts) {
        EXPECT_GT(count, 850); // 1,000 each on average
        EXPECT_LT(count, 1'150);
    }
    EXPECT_EQ(random.Below(0), 0U);
    EXPECT_EQ(random.Between(5, 5), 5);
}

TEST(RandomTest, TheSameSeedGivesTheSameNumbers)
{
    Random a(9);
    Random b(9);
    Random c(10);
    bool isAnyDifferent = false;
    for (int i = 0; i < 100; ++i) {
        const std::uint64_t x = a.Next();
        EXPECT_EQ(x, b.Next());
        isAnyDifferent = isAnyDifferent || x != c.Next();
    }
    EXPECT_TRUE(isAnyDifferent);
}

} // namespace
