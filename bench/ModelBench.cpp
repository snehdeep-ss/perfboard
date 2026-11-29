// License: GPL-3.0-or-later (links KiCad).

#include "ModelBench.hpp"

#include "perfboard/core/Hash.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <random>
#include <vector>

namespace perfboard::bench {

namespace {

using Clock = std::chrono::steady_clock;

// Keeps the optimiser from dropping the timed work.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
volatile std::int64_t g_sink = 0;

// Calls per second of `call`: batches until about 50 ms have passed; the median of 5 such repeats.
template <typename TCall> double CallsPerSecond(const TCall& call)
{
    std::array<double, 5> rates{};
    for (double& rate : rates) {
        std::int64_t calls = 0;
        const Clock::time_point start = Clock::now();
        double seconds = 0.0;
        while (seconds < 0.05) {
            for (int i = 0; i < 64; ++i) {
                call();
            }
            calls += 64;
            seconds = std::chrono::duration<double>(Clock::now() - start).count();
        }
        rate = static_cast<double>(calls) / seconds;
    }
    std::ranges::nth_element(rates, rates.begin() + 2);
    return rates[2];
}

struct Move
{
    model::PartIndex part;
    model::SearchPose pose;
    bool isBottom = false;
};

std::vector<Move> RandomMoves(const model::Board& board, std::mt19937_64& rng)
{
    std::vector<Move> moves;
    moves.reserve(4096);
    for (int i = 0; i < 4096; ++i) {
        const model::PartIndex part{static_cast<std::uint32_t>(rng() % board.PartCount())};
        const auto shift = [&rng] {
            return core::Nm(static_cast<std::int64_t>(rng() % 2'000'001) - 1'000'000);
        };
        const model::SearchPose at = board.GetPose(part);
        moves.push_back(
            {part, {{at.anchor.x + shift(), at.anchor.y + shift()}, at.angle}, board.IsBottom(part)});
    }
    return moves;
}

struct Candidate
{
    std::vector<model::SearchPose> poses;
    std::vector<std::uint8_t> sides;
};

// Every part somewhere on the board (the outline's box, or 100 x 100 mm without one), at a 90° step.
Candidate RandomCandidate(const model::Board& board, std::mt19937_64& rng)
{
    const model::Box area = board.GetOutlineBox().value_or(
        model::Box{{core::Nm(0), core::Nm(0)}, {core::Nm(100'000'000), core::Nm(100'000'000)}});
    const auto w =
        static_cast<std::uint64_t>(std::max<std::int64_t>(1, (area.max.x - area.min.x).GetValue()));
    const auto h =
        static_cast<std::uint64_t>(std::max<std::int64_t>(1, (area.max.y - area.min.y).GetValue()));
    constexpr std::array<std::int32_t, 4> k_angles{0, 900, 1800, -900};
    Candidate candidate;
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        candidate.poses.push_back({{area.min.x + core::Nm(static_cast<std::int64_t>(rng() % w)),
                                    area.min.y + core::Nm(static_cast<std::int64_t>(rng() % h))},
                                   core::Ddeg(k_angles.at(rng() % k_angles.size()))});
        candidate.sides.push_back(board.IsBottom({p}) ? 1 : 0);
    }
    return candidate;
}

std::uint64_t AddToDigest(const std::uint64_t digest, const model::ScoreTerms& terms)
{
    return core::Fnv1a64(std::format("{} {} {} {} {} {} {}", digest, terms.hpwlNm, terms.overlapNm2,
                                     terms.overlapPairs, terms.partsOutside, terms.areaViolations,
                                     terms.keepoutViolations));
}

// The digest of every score's terms, on a fresh scorer: the same calls in the same order in every run.
std::uint64_t ScoresDigest(const model::Board& board, const std::vector<Move>& moves,
                           const std::vector<Candidate>& candidates)
{
    model::Scorer scorer(board);
    std::uint64_t digest = AddToDigest(0, scorer.GetTermsConst());
    for (const Move& move : moves) {
        digest = AddToDigest(digest, scorer.MoveChange(move.part, move.pose, move.isBottom));
    }
    for (const Move& move : moves) { // each one tried, then kept
        digest = AddToDigest(digest, scorer.MoveChange(move.part, move.pose, move.isBottom));
        digest = AddToDigest(digest, scorer.ApplyMove(move.part, move.pose, move.isBottom));
    }
    digest = AddToDigest(digest, scorer.GetTermsConst());
    for (const Candidate& candidate : candidates) {
        digest = AddToDigest(digest, scorer.ScoreCandidate(candidate.poses, candidate.sides));
    }
    return digest;
}

// The three rates, each on a scorer that starts from the board as placed, as the search does.
void MeasureRates(const model::Board& board, const std::vector<Move>& moves,
                  const std::vector<Candidate>& candidates, ModelBenchResult& result)
{
    model::Scorer timed(board);
    result.scorerBytes = static_cast<std::int64_t>(timed.GetBytes());
    std::size_t nextMove = 0;
    result.onePartScoresPerSecond = CallsPerSecond([&] {
        const Move& move = moves[nextMove++ % moves.size()];
        g_sink = g_sink + timed.MoveChange(move.part, move.pose, move.isBottom).hpwlNm;
    });
    model::Scorer accepting(board);
    nextMove = 0;
    result.acceptedMovesPerSecond = CallsPerSecond([&] {
        const Move& move = moves[nextMove++ % moves.size()];
        g_sink = g_sink + accepting.MoveChange(move.part, move.pose, move.isBottom).hpwlNm +
                 accepting.ApplyMove(move.part, move.pose, move.isBottom).hpwlNm;
    });
    std::size_t nextCandidate = 0;
    result.wholeCandidatesPerSecond = CallsPerSecond([&] {
        const Candidate& candidate = candidates[nextCandidate++ % candidates.size()];
        g_sink = g_sink + timed.ScoreCandidate(candidate.poses, candidate.sides).hpwlNm;
    });
}

} // namespace

ModelBenchResult RunModelBench(const std::filesystem::path& boardPath)
{
    kicad::BoardLoader loaded(boardPath);
    const kicad::ModelBuildResult built = kicad::BuildModel(loaded.GetBoard());
    const model::Board& board = built.model;
    ModelBenchResult result;
    result.parts = static_cast<std::int64_t>(board.PartCount());
    result.pads = static_cast<std::int64_t>(board.PadCount());
    result.nets = static_cast<std::int64_t>(board.NetCount());
    result.buildMs = built.buildMs;
    result.searchBytes = static_cast<std::int64_t>(board.GetSearchBytes());
    result.totalBytes = static_cast<std::int64_t>(board.GetTotalBytes());
    result.outlineRings = static_cast<std::int64_t>(board.GetOutlineRings().size());
    for (const std::vector<model::Point>& ring : board.GetOutlineRings()) {
        result.outlineEdges += static_cast<std::int64_t>(ring.size());
    }
    if (board.PartCount() == 0) {
        return result;
    }

    std::mt19937_64 rng(42); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed on purpose (repeatable)
    const std::vector<Move> moves = RandomMoves(board, rng);
    std::vector<Candidate> candidates;
    candidates.reserve(16);
    for (int i = 0; i < 16; ++i) {
        candidates.push_back(RandomCandidate(board, rng));
    }
    result.asPlaced = model::Scorer(board).GetTermsConst();
    result.scoresDigest = ScoresDigest(board, moves, candidates);
    MeasureRates(board, moves, candidates, result);
    return result;
}

} // namespace perfboard::bench
