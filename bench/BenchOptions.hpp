// BenchOptions: perfboard-bench's command line (BenchMain.cpp lists the modes and their options).
//
// Program code of perfboard-bench.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "RequestMaker.hpp"
#include "SearchBench.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace perfboard::bench {

struct BenchOptions
{
    std::string boardPath;
    std::int64_t runs = 20; // from 20 runs on, p95 is no longer simply the slowest run
    std::int64_t warmupRuns = 2;
    std::int64_t edits = 1'000;              // enough samples for a p99 that isn't simply the slowest one
    std::optional<std::int64_t> soakPairs;   // set: run the soak only
    bool isModel = false;                    // run the model bench only
    std::optional<std::string> renderFolder; // set: draw the pictures only, into this folder
    bool isSearch = false;                   // run the search bench only
    bool isGlobalRoute = false;              // run the global router bench only (M7-T10)
    SearchBenchOptions search;
    bool hasSearchOption = false; // an option only --search and --requests take was given
    bool isRequests = false;      // print a request file only
    RequestOptions requests;
    bool hasRequestOption = false; // an option only --requests takes was given
    // --threads was given (--search only: a request file never names it; --decoupling neither, a job always
    // pulls the detected pairs unless it names its own).
    bool hasThreadsOption = false;
    bool hasTimingOption = false; // --runs, --warmup or --edits was given (the timing runs only)
};

// The options on the command line (`args`: argv), or nothing for an unknown option, a bad number, a missing
// value, or options of two modes mixed.
[[nodiscard]] std::optional<BenchOptions> ParseCommandLine(std::span<char*> args);

// How to call perfboard-bench, on stderr.
void PrintUsage();

} // namespace perfboard::bench
