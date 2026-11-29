// License: GPL-3.0-or-later (links KiCad).

#include "SearchBench.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/Hash.hpp"
#include "perfboard/kernel/PlacementRequest.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/model/Regions.hpp"
#include "perfboard/solvers/Starts.hpp"

#include <format>

namespace perfboard::bench {

namespace {

std::vector<std::string> NamesOf(const model::Board& board, const std::vector<model::PartIndex>& parts)
{
    std::vector<std::string> names;
    names.reserve(parts.size());
    for (const model::PartIndex part : parts) {
        names.push_back(board.GetDesignConst().partNames[part.value]);
    }
    return names;
}

[[noreturn]] void Refuse(const std::string& message)
{
    throw core::EngineException(core::ErrorCode::k_InvalidArgument, "search bench: " + message);
}

} // namespace

solvers::PlacementJob MakeBenchJob(const model::Board& board, const SearchBenchOptions& options)
{
    solvers::PlacementJob job;
    job.seed = options.seed;
    job.seeds = options.seeds;
    job.moves = options.moves;
    job.gapNm = core::Nm{options.gapUm * 1'000};
    if (!options.movableSheet.empty() && options.isOffBoardOnly) {
        Refuse("--movable-sheet and --movable-off-board don't go together");
    }
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        const bool isOnSheet = board.GetDesignConst().partSheets[p] == options.movableSheet;
        const bool isOff = !model::IsBoxInsideRings(board.GetOutlineRings(), model::CourtyardBox(board, {p}));
        if ((!options.movableSheet.empty() && isOnSheet) || (options.isOffBoardOnly && isOff)) {
            job.movable.push_back({p});
        }
    }
    if (job.movable.empty() && !options.movableSheet.empty()) {
        Refuse("no part is on the sheet " + options.movableSheet); // else every part would move
    }
    if (job.movable.empty() && options.isOffBoardOnly) {
        Refuse("no part is off the board");
    }
    if (options.hasDecoupling) {
        job.padPairs = kernel::DetectedPadPairs(board, &board); // the board as loaded is the board as opened
    }
    return job;
}

std::uint64_t PlacementDigest(const solvers::Placement& placement)
{
    std::string text;
    for (std::size_t p = 0; p < placement.poses.size(); ++p) {
        const model::SearchPose& pose = placement.poses[p];
        text += std::format("{} {} {} {};", pose.anchor.x.GetValue(), pose.anchor.y.GetValue(),
                            pose.angle.GetValue(), placement.sides[p]);
    }
    return core::Fnv1a64(text);
}

SearchBenchResult RunSearchBench(const std::filesystem::path& boardPath, const SearchBenchOptions& options)
{
    kicad::BoardLoader loaded(boardPath);
    const kicad::ModelBuildResult built = kicad::BuildModel(loaded.GetBoard());
    const model::Board& board = built.model;
    const solvers::PlacementJob job = MakeBenchJob(board, options);
    const solvers::PlacementSearch search(board, job);
    const solvers::FixedParts& fixed = search.GetFixedConst();
    SearchBenchResult result;
    result.parts = static_cast<std::int64_t>(board.PartCount());
    result.movable = static_cast<std::int64_t>(fixed.GetMovable().size());
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        if (fixed.IsFixed({p})) {
            result.fixed.push_back({board.GetDesignConst().partNames[p], board.GetDesignConst().partLibIds[p],
                                    std::string(solvers::ReasonText(fixed.GetReason({p})))});
        }
    }
    const solvers::Placement start = options.isScrambled
                                         ? solvers::Scramble(board, fixed.GetMovable(), options.seed)
                                         : solvers::AsPlaced(board);
    const solvers::SearchResult found = search.Run(start, options.threads);
    result.start = found.start;
    result.decouplingPairs = static_cast<std::int64_t>(job.padPairs.size() / 2);
    for (const solvers::SeedOutcome& outcome : found.seeds) {
        result.seeds.push_back({outcome, NamesOf(board, outcome.legal.illegalParts),
                                NamesOf(board, outcome.legal.illegalFixedParts),
                                PlacementDigest(outcome.placement)});
    }
    result.winner = found.winner;
    result.isLegal = found.isLegal;
    result.threads = found.threads;
    result.wallSeconds = found.seconds;
    return result;
}

} // namespace perfboard::bench
