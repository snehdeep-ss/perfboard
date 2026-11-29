// TimingStats: turns repeated time measurements into a short summary (min, median, p95, max, mean).
//
// Plain C++ with no KiCad, so it is unit-tested on its own (tests/unit/bench).
//
// Definitions, so numbers from different runs mean the same thing:
// - median: the middle value of the sorted samples; with an even count, the mean of the two middle ones.
// - p95 and p99 (95th / 99th percentile): the "nearest rank" method. Sort the samples; p95 is the
//   sample at rank ceil(0.95 * n), counting from 1, so 95 % of the samples are at or below it.
//   p99 likewise with 0.99. Below 20 samples p95 is simply the largest one; below 100, p99 is.

#pragma once

#include <cstdint>
#include <vector>

namespace perfboard::bench {

struct TimingSummary
{
    std::int64_t runs = 0;
    double minMs = 0.0;
    double medianMs = 0.0;
    double p95Ms = 0.0;
    double p99Ms = 0.0;
    double maxMs = 0.0;
    double meanMs = 0.0;
};

// `samplesMs` must not be empty. Takes a copy, because it sorts it.
[[nodiscard]] TimingSummary Summarize(std::vector<double> samplesMs);

} // namespace perfboard::bench
