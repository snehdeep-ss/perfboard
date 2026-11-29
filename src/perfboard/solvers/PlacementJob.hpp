// PlacementJob (D1-T6): what one placement search is asked to do, and a whole placement. PlacementSearch
// (D1-T7) runs a job over many seeds and picks the winner; D1-T8 takes it over gRPC (PlacementJob in the
// proto).

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Score.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace perfboard::solvers {

// A part's own gap (D1c-T4): with the other part's, how far it keeps from every other part on its side
// (model/Score.hpp: each courtyard grows by half its own gap).
struct PartGap
{
    model::PartIndex part;
    core::Nm gapNm{0};

    bool operator==(const PartGap&) const = default;
};

struct PlacementJob
{
    std::uint64_t seed = 1;
    // How many seeds PlacementSearch runs, 1 to k_maxSeeds (each a whole one-seed search from its own seed;
    // the best legal result wins). The one-seed search (Annealer, Legaliser) reads only `seed`.
    std::int32_t seeds = 8;
    // How many moves one seed tries: the budget, never the clock, so a seed always gives the same result.
    // 0: k_movesPerPart for each movable part (at least k_minMoves); at most k_maxMoves.
    std::int64_t moves = 0;
    // A safety stop by the clock, in ms (0: none): under PlacementSearch one deadline for the whole job
    // (every seed's annealing stops there; the legaliser still makes what it has legal); an Annealer run
    // alone takes it as its own. A job it stops is not repeatable, and says so.
    std::int64_t timeBudgetMs = 0;
    bool canFlip = false; // side changes (off: two-sided assembly costs money, and sides are often chosen)
    // Kinds of parts the search keeps where they are unless asked (FixedParts.hpp).
    bool shouldMoveConnectors = false;
    bool shouldMoveMountingHoles = false;
    bool shouldMoveTestPoints = false; // test points and fiducials
    // The only parts the search may move (the proto's `movable`); empty: every part the rules allow.
    std::vector<model::PartIndex> movable;
    std::vector<model::PartIndex> fixed; // more parts to keep where they are
    std::vector<model::EdgeRule> edgeRules;
    // Pads to keep close (D1-T10: each decoupling capacitor's pads and its IC's pins), scored by their length
    // with weights.perPairMm.
    std::vector<model::PadPair> padPairs;
    // The score's weights, none negative. The annealer changes them as its run goes on (Annealer.hpp: soft
    // early, firm late); the legaliser uses them as they are.
    model::ScoreWeights weights;
    // Room between parts for tracks and vias (D1c-T4; model/Score.hpp's gaps, a hard rule like an overlap):
    // `gapNm` for every part, moved or fixed, and `partGaps` some parts' own instead (each part at most
    // once). None negative; 0 and none: no gaps, the search exactly as before.
    core::Nm gapNm{0};
    std::vector<PartGap> partGaps;
};

inline constexpr std::int32_t k_maxSeeds = 256;
// The largest gap between parts a job may ask (D1c-T4): 10 mm, far more than a track or a via needs.
inline constexpr core::Nm k_maxGapNm{10'000'000};
inline constexpr std::int64_t k_movesPerPart = 20'000;
inline constexpr std::int64_t k_minMoves = 100'000;
// The most moves a seed may be asked for: about 20 minutes of one thread on One-Air-Max (a job with no time
// budget must end; jobs can't be cancelled before M6).
inline constexpr std::int64_t k_maxMoves = 1'000'000'000;

// How many moves one seed tries for `job` with `movableParts` parts to move: the job's `moves`, or
// k_movesPerPart for each movable part (at least k_minMoves; none with no part to move).
[[nodiscard]] std::int64_t MoveBudget(const PlacementJob& job, std::size_t movableParts) noexcept;

// A whole placement: one pose and one side (1: bottom) per part, in the board's part order.
struct Placement
{
    std::vector<model::SearchPose> poses;
    std::vector<std::uint8_t> sides;

    bool operator==(const Placement&) const = default;
};

// Each part's gap for model::Scorer: `job.gapNm`, or the part's own from `job.partGaps`; empty if the job
// has no gaps at all. Every part of `partGaps` is one of the board's `partCount`.
[[nodiscard]] std::vector<core::Nm> PartGaps(const PlacementJob& job, std::size_t partCount);

// The board as placed.
[[nodiscard]] Placement AsPlaced(const model::Board& board);

// Where the search puts parts: the outline's box, or with no outline the box around every part as placed.
[[nodiscard]] model::Box SearchArea(const model::Board& board);

} // namespace perfboard::solvers
