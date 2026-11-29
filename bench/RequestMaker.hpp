// RequestMaker: the demo's request files for `perfboard-engine run` (D1-T7), for perfboard-bench --requests.
//
// From the board as shipped it makes the job (the --search options, plus --move-connectors, --fixed and
// --edge) and writes, one line each:
// 1. comments: the board, the command that made the file, what each revision is;
// 2. the start, as ONE atomic transaction of PlaceAt ops for the parts the job moves (--heap: in rows left of
//    the board, solvers::Heap; --scramble: somewhere random on it, solvers::Scramble; neither: none);
// 3. the job, as an `optimize_placement` line (kernel/JsonPlacement.hpp);
// 4. `{"journal": {}}`.
// With --move-connectors every connector may move, and each one at the board's edge (its outer face at most
// k_asPlacedReachNm inside it, or past it) gets the edge rule it meets as shipped (Scorer::EdgeRuleAsPlaced:
// its side, place along, overhang and angle), so the search keeps it where the engineer put it, and the
// head-to-head asks the same of both. `--edge REF:SIDE` moves that connector's rule to another side, anywhere
// along it (the search chooses where), turned so it faces out of the new side as it faced out of the old one
// (the video's "connector on another edge").
//
// Program code of perfboard-bench (it loads KiCad boards).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "SearchBench.hpp"
#include "perfboard/core/Units.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace perfboard::bench {

inline constexpr core::Nm k_asPlacedReachNm{2'000'000}; // 2 mm

struct RequestOptions
{
    SearchBenchOptions search; // seed, seeds, moves, the movable lists, --scramble
    bool isHeap = false;
    bool shouldMoveConnectors = false;
    std::vector<std::string> fixed; // refdes, each on one part only
    std::string edge;               // "REF:SIDE" (SIDE: left, right, top or bottom), or empty
    std::string commandLine;        // for the file's first comment
};

// The file's lines. Needs a running HeadlessProgram and no other loaded board. Throws core::EngineException
// k_InvalidArgument for a bad option (--heap with --scramble, an unknown or repeated refdes, --edge on a
// part with no edge rule, a bad side) or a bad job (CheckJob).
[[nodiscard]] std::vector<std::string> MakeRequests(const std::filesystem::path& boardPath,
                                                    const RequestOptions& options);

} // namespace perfboard::bench
