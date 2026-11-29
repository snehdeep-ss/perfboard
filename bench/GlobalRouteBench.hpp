// GlobalRouteBench: the global router's speed for perfboard-bench --global-route (M7-T10, M7 exit check 6).
//
// On one board, in this process, one thread: the routing facts read once (kicad::ReadRouting, timed apart: it
// is KiCad's part), then, 1 warm-up and 5 timed times, the grid built (solvers::RouteGrid) and every
// connection planned (solvers::GlobalRouter::Plan over solvers::NetTrees' connections). The median of the
// grid and plan together is the global router's time (the bar: multichannel 0.5 s, One-Air-Max 2 s); every
// plan must be the same (the same plan twice).
//
// Program code of perfboard-bench (it loads KiCad boards).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace perfboard::bench {

struct GlobalRouteBenchResult
{
    std::int64_t connections = 0;
    std::int64_t columns = 0;
    std::int64_t rows = 0;
    std::int64_t layers = 0;
    double cellMm = 0.0;
    double readMs = 0.0;       // the routing facts (KiCad), once
    std::vector<double> runMs; // grid and plan, each timed run
    double medianMs = 0.0;
    std::int32_t rounds = 0;
    std::int32_t unrouted = 0;   // connections with no path (walls or layers)
    std::int64_t overflow = 0;   // tracks over room after the last round (0: settled)
    std::int64_t vias = 0;       // layer changes over every path
    std::int64_t grownPaths = 0; // paths that allocated inside a round (0: none did)
    bool isSamePlan = true;      // every run's plan was the first one's
};

[[nodiscard]] GlobalRouteBenchResult RunGlobalRouteBench(const std::filesystem::path& boardPath);

} // namespace perfboard::bench
