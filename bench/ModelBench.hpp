// ModelBench: the board model's speed and size for perfboard-bench --model (M4-T9, exit checks 6 and 7).
//
// On one board, in this process, one thread: the time to build the model from the loaded board, its size, and
// how many score calls per second the search (M6) can make:
// - one-part score: model::Scorer::MoveChange (wirelength + overlap + the real outline + placement areas and
//   keepouts) for a part moved by up to 1 mm each way, same angle and side (4,096 seeded moves, used round
//   and round; flips aren't timed);
// - accepted move (D1-T4): a try kept, as the search makes it: model::Scorer::MoveChange, then ApplyMove for
//   the same move (which reuses the try's work), for the same moves;
// - whole candidate: model::Scorer::ScoreCandidate for a placement where every part is somewhere new on the
//   board (16 seeded candidates at 90° steps, each part on its own side).
// `build_ms` includes reading KiCad (the spike's 0.2 ms did not). Each rate is the median of 5 repeats of
// about 50 ms each. A digest of every score's terms must be the same in every run of the same build (exit
// check 8: the same scores bit for bit). scripts/bench.sh runs this in 5 separate processes and keeps the
// median of each rate.
//
// Program code of perfboard-bench (it loads KiCad boards).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/model/Score.hpp"

#include <cstdint>
#include <filesystem>

namespace perfboard::bench {

struct ModelBenchResult
{
    std::int64_t parts = 0;
    std::int64_t pads = 0;
    std::int64_t nets = 0;
    double buildMs = 0.0;          // kicad::BuildModel on the loaded board
    std::int64_t searchBytes = 0;  // the search columns (model::Board::GetSearchBytes)
    std::int64_t totalBytes = 0;   // everything the model holds
    std::int64_t scorerBytes = 0;  // what a model::Scorer adds (kept placement, grid, outline and area tests)
    std::int64_t outlineRings = 0; // the board outline's rings (outer rings and holes)
    std::int64_t outlineEdges = 0; // and their straight edges (KiCad's arcs as short lines)
    model::ScoreTerms asPlaced;    // the board's terms as placed
    double onePartScoresPerSecond = 0.0;
    double acceptedMovesPerSecond = 0.0;
    double wholeCandidatesPerSecond = 0.0;
    std::uint64_t scoresDigest = 0; // FNV-1a over the terms of a fixed set of moves and candidates
};

// Needs a running HeadlessProgram and no other loaded board. Throws core::EngineException if the board can't
// be loaded.
[[nodiscard]] ModelBenchResult RunModelBench(const std::filesystem::path& boardPath);

} // namespace perfboard::bench
