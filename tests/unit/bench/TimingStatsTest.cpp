// Tests for the benchmark statistics (bench/TimingStats.hpp).

#include "TimingStats.hpp"

#include <gtest/gtest.h>
#include <vector>

namespace {

using perfboard::bench::Summarize;
using perfboard::bench::TimingSummary;

TEST(TimingStatsTest, OneSampleIsEverything)
{
    const TimingSummary summary = Summarize({42.0});
    EXPECT_EQ(summary.runs, 1);
    EXPECT_DOUBLE_EQ(summary.minMs, 42.0);
    EXPECT_DOUBLE_EQ(summary.medianMs, 42.0);
    EXPECT_DOUBLE_EQ(summary.p95Ms, 42.0);
    EXPECT_DOUBLE_EQ(summary.maxMs, 42.0);
    EXPECT_DOUBLE_EQ(summary.meanMs, 42.0);
}

TEST(TimingStatsTest, SortsBeforeSummarizing)
{
    const TimingSummary summary = Summarize({30.0, 10.0, 20.0});
    EXPECT_DOUBLE_EQ(summary.minMs, 10.0);
    EXPECT_DOUBLE_EQ(summary.medianMs, 20.0);
    EXPECT_DOUBLE_EQ(summary.maxMs, 30.0);
    EXPECT_DOUBLE_EQ(summary.meanMs, 20.0);
}

TEST(TimingStatsTest, MedianOfEvenCountIsMeanOfMiddleTwo)
{
    EXPECT_DOUBLE_EQ(Summarize({4.0, 1.0, 3.0, 2.0}).medianMs, 2.5);
}

TEST(TimingStatsTest, P95IsTheLargestBelowTwentySamples)
{
    // Nearest rank: ceil(0.95 * 10) = 10, the largest of 10 samples.
    EXPECT_DOUBLE_EQ(Summarize({1, 2, 3, 4, 5, 6, 7, 8, 9, 100}).p95Ms, 100.0);
}

TEST(TimingStatsTest, P95UsesNearestRank)
{
    // 1..20: ceil(0.95 * 20) = 19, so p95 is the 19th value, not the 20th.
    std::vector<double> samplesMs;
    for (int i = 1; i <= 20; ++i) {
        samplesMs.push_back(static_cast<double>(i));
    }
    EXPECT_DOUBLE_EQ(Summarize(samplesMs).p95Ms, 19.0);

    // 1..100: ceil(0.95 * 100) = 95.
    samplesMs.clear();
    for (int i = 1; i <= 100; ++i) {
        samplesMs.push_back(static_cast<double>(i));
    }
    EXPECT_DOUBLE_EQ(Summarize(samplesMs).p95Ms, 95.0);

    // 21 samples: ceil(0.95 * 21) = ceil(19.95) = 20.
    samplesMs.resize(21);
    EXPECT_DOUBLE_EQ(Summarize(samplesMs).p95Ms, 20.0);
}

TEST(TimingStatsTest, P99UsesNearestRank)
{
    std::vector<double> samplesMs;
    for (int i = 1; i <= 200; ++i) {
        samplesMs.push_back(static_cast<double>(i));
    }
    // ceil(0.99 * 200) = 198.
    EXPECT_DOUBLE_EQ(Summarize(samplesMs).p99Ms, 198.0);

    // 1..100: ceil(0.99 * 100) = 99, so not the largest.
    samplesMs.resize(100);
    EXPECT_DOUBLE_EQ(Summarize(samplesMs).p99Ms, 99.0);

    // Below 100 samples, p99 is the largest: ceil(0.99 * 99) = 99.
    samplesMs.resize(99);
    EXPECT_DOUBLE_EQ(Summarize(samplesMs).p99Ms, 99.0);
}

TEST(TimingStatsDeathTest, NoSamplesIsABug)
{
    EXPECT_DEATH(static_cast<void>(Summarize({})), "Summarize needs at least one sample");
}

} // namespace
