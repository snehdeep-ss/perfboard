// SearchBench: the placement search on a real board, for perfboard-bench --search (D1-T6, D1-T7; exit checks
// 3 to 6).
//
// Loads the board, builds the model and runs solvers::PlacementSearch: `seeds` seeds, `threads` at a time
// (0: all the machine's), seed i from SeedOf(seed, i). With --movable-sheet, only that sheet's parts may
// move, with --movable-off-board only the parts not wholly on the board as placed (the job's `movable` list;
// multichannel's 19 waiting `/CH2/` parts, "finish KiCad's demo"). All seeds start from the same placement:
// the board as placed or, with --scramble, every movable part put somewhere random in the search area
// (solvers::Scramble). With --decoupling the score pulls each detected decoupling capacitor to its pins, as a
// placement job does (D1-T10; the board as loaded is the board as opened). Reports once the terms at the
// start; per seed the tries per second of the annealer, the terms after the annealing and after the
// legaliser, what is still illegal (movable, and fixed: not the search's to fix), and a digest of the final
// placement (the same seed must give the same digest in every run of the same build, with any thread count);
// then the winner, and once, the fixed parts with their reasons.
//
// Program code of perfboard-bench (it loads KiCad boards).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Score.hpp"
#include "perfboard/solvers/PlacementJob.hpp"
#include "perfboard/solvers/PlacementSearch.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace perfboard::bench {

struct SearchBenchOptions
{
    std::uint64_t seed = 1;
    std::int64_t moves = 0; // per seed; 0: the job's default
    std::int32_t seeds = 8;
    std::int32_t threads = 0; // 0: all the machine's
    bool isScrambled = false;
    std::string movableSheet; // set: only the parts of this sheet may move
    // Only the parts not wholly on the board as placed may move (multichannel's 19).
    bool isOffBoardOnly = false;
    // The detected decoupling pairs in the score (D1-T10), as a placement job has them.
    bool hasDecoupling = false;
    std::int64_t gapUm = 0; // D1c-T4: room every part keeps from another on its side, in µm (the job's gapNm)
};

inline constexpr std::int32_t k_maxSearchThreads = 256;

struct SeedReport
{
    solvers::SeedOutcome outcome;
    std::vector<std::string> illegalParts;      // unique names (Design::partNames)
    std::vector<std::string> illegalFixedParts; // unique names
    std::uint64_t placementDigest = 0;
};

struct FixedPartReport
{
    std::string name; // the part's unique name (its refdes, or refdes@ID if the refdes repeats)
    std::string libId;
    std::string reason;
};

struct SearchBenchResult
{
    std::int64_t parts = 0;
    std::int64_t movable = 0;
    std::vector<FixedPartReport> fixed;
    model::ScoreTerms start;
    std::int64_t decouplingPairs = 0; // the pairs the search pulled together (--decoupling)
    std::vector<SeedReport> seeds;
    std::size_t winner = 0;
    bool isLegal = false;
    std::int32_t threads = 0;
    double wallSeconds = 0.0; // all seeds, start to end
};

// The search's job from the bench's options: its `movable` list from --movable-sheet or --movable-off-board.
// Throws core::EngineException k_InvalidArgument for both, a sheet no part is on, or no part off the board.
[[nodiscard]] solvers::PlacementJob MakeBenchJob(const model::Board& board,
                                                 const SearchBenchOptions& options);

// A digest of a whole placement (FNV-1a of its poses and sides as text): the same placement, the same digest.
[[nodiscard]] std::uint64_t PlacementDigest(const solvers::Placement& placement);

// Needs a running HeadlessProgram and no other loaded board. Throws core::EngineException k_InvalidArgument
// for a bad job (MakeBenchJob, CheckJob), any error a seed threw, and if the board can't be loaded.
[[nodiscard]] SearchBenchResult RunSearchBench(const std::filesystem::path& boardPath,
                                               const SearchBenchOptions& options);

} // namespace perfboard::bench
