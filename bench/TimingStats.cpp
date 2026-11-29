#include "TimingStats.hpp"

#include "perfboard/core/Contracts.hpp"

#include <algorithm>
#include <cstddef>
#include <numeric>

namespace perfboard::bench {

namespace {

// Nearest rank: rank = ceil(percent / 100 * count), from 1. In whole numbers:
// (percent * count + 99) / 100. `sortedMs` must be sorted and not empty.
double NearestRank(const std::vector<double>& sortedMs, const std::size_t percent)
{
    const std::size_t rank = (percent * sortedMs.size() + 99) / 100;
    return sortedMs[rank - 1];
}

} // namespace

TimingSummary Summarize(std::vector<double> samplesMs)
{
    PB_ASSERT_ALWAYS(!samplesMs.empty(), "Summarize needs at least one sample");
    std::sort(samplesMs.begin(), samplesMs.end());

    const std::size_t count = samplesMs.size();
    const std::size_t middle = count / 2;

    TimingSummary summary;
    summary.runs = static_cast<std::int64_t>(count);
    summary.minMs = samplesMs.front();
    summary.maxMs = samplesMs.back();
    summary.medianMs =
        (count % 2 == 1) ? samplesMs[middle] : (samplesMs[middle - 1] + samplesMs[middle]) / 2.0;
    summary.p95Ms = NearestRank(samplesMs, 95);
    summary.p99Ms = NearestRank(samplesMs, 99);
    summary.meanMs = std::accumulate(samplesMs.begin(), samplesMs.end(), 0.0) / static_cast<double>(count);
    return summary;
}

} // namespace perfboard::bench
