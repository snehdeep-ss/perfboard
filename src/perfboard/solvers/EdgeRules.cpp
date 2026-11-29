#include "perfboard/solvers/EdgeRules.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/model/Pose.hpp"

#include <cmath>
#include <format>
#include <string>
#include <vector>

namespace perfboard::solvers {

namespace {

[[noreturn]] void Refuse(const std::string& message)
{
    throw core::EngineException(core::ErrorCode::k_InvalidArgument, "placement job: " + message);
}

void CheckPart(const model::Board& board, const model::PartIndex part, const std::string_view where)
{
    if (part.value >= board.PartCount()) {
        Refuse(std::format("{} names part {}, but the board has {} parts", where, part.value,
                           board.PartCount()));
    }
}

// The numbers: a seed count out of range, a negative budget or time, or a weight that is negative or not a
// number.
void CheckNumbers(const PlacementJob& job)
{
    if (job.seeds < 1 || job.seeds > k_maxSeeds) {
        Refuse(std::format("{} seeds: a job runs 1 to {}", job.seeds, k_maxSeeds));
    }
    if (job.moves < 0 || job.timeBudgetMs < 0) {
        Refuse("the move budget and the time budget can't be negative");
    }
    if (job.moves > k_maxMoves) {
        Refuse(std::format("{} moves per seed: at most {}", job.moves, k_maxMoves));
    }
    const model::ScoreWeights& w = job.weights;
    for (const double weight : {w.perHpwlMm, w.perOverlapMm2, w.perPartOutside, w.perAreaViolation,
                                w.perKeepoutViolation, w.perEdgeMm, w.perEdgeViolation, w.perPairMm}) {
        if (!std::isfinite(weight) || weight < 0.0) {
            Refuse(std::format("a score weight is {}: weights are numbers of 0 or more", weight));
        }
    }
}

// The pad pairs: each pad one the board has.
void CheckPadPairs(const model::Board& board, const PlacementJob& job)
{
    for (const model::PadPair& pair : job.padPairs) {
        if (pair.a.value >= board.PadCount() || pair.b.value >= board.PadCount()) {
            Refuse(std::format("a pad pair names pad {} or {}, but the board has {} pads", pair.a.value,
                               pair.b.value, board.PadCount()));
        }
    }
}

// The gaps between parts (D1c-T4): each 0 to k_maxGapNm, each part's own for a part of the board, named once.
void CheckGaps(const model::Board& board, const PlacementJob& job)
{
    const auto checkSize = [](const core::Nm gap, const std::string_view what) {
        if (gap.GetValue() < 0 || gap.GetValue() > k_maxGapNm.GetValue()) {
            Refuse(
                std::format("{} is {} nm: a gap is 0 to {} nm", what, gap.GetValue(), k_maxGapNm.GetValue()));
        }
    };
    checkSize(job.gapNm, "the gap between parts");
    std::vector<bool> isNamed(board.PartCount(), false);
    for (const PartGap& own : job.partGaps) {
        CheckPart(board, own.part, "a part's own gap");
        const std::string& refdes = board.GetDesignConst().partRefdes[own.part.value];
        if (isNamed[own.part.value]) {
            Refuse(std::format("{} has more than one gap of its own", refdes));
        }
        isNamed[own.part.value] = true;
        checkSize(own.gapNm, refdes + "'s gap");
    }
}

// The part lists: each a part the board has, and none both fixed and movable.
void CheckLists(const model::Board& board, const PlacementJob& job)
{
    std::vector<bool> isFixed(board.PartCount(), false);
    for (const model::PartIndex part : job.fixed) {
        CheckPart(board, part, "the fixed list");
        isFixed[part.value] = true;
    }
    for (const model::PartIndex part : job.movable) {
        CheckPart(board, part, "the movable list");
        if (isFixed[part.value]) {
            Refuse(std::format("{} is in both the fixed and the movable list",
                               board.GetDesignConst().partRefdes[part.value]));
        }
    }
}

} // namespace

void CheckJob(const model::Board& board, const PlacementJob& job)
{
    CheckNumbers(job);
    CheckLists(board, job);
    CheckPadPairs(board, job);
    CheckGaps(board, job);
    if (!job.edgeRules.empty() && !board.GetOutlineBox()) {
        Refuse("edge rules need a board with a closed outline");
    }
    std::vector<bool> isRuled(board.PartCount(), false);
    for (const model::EdgeRule& rule : job.edgeRules) {
        CheckPart(board, rule.part, "an edge rule");
        const std::string& refdes = board.GetDesignConst().partRefdes[rule.part.value];
        if (static_cast<std::uint8_t>(rule.edge) > static_cast<std::uint8_t>(model::BoardEdge::k_Bottom)) {
            Refuse(std::format("{}'s edge rule names no side of the board", refdes));
        }
        if (isRuled[rule.part.value]) {
            Refuse(std::format("{} has more than one edge rule", refdes));
        }
        isRuled[rule.part.value] = true;
        const bool isAlongBad =
            rule.along && (!std::isfinite(*rule.along) || *rule.along < 0.0 || *rule.along > 1.0);
        if (isAlongBad) {
            Refuse(std::format("{}'s edge rule puts it at {} along the side (0 to 1)", refdes, *rule.along));
        }
        if (rule.overhangNm.GetValue() < 0) {
            Refuse(std::format("{}'s edge rule has a negative overhang", refdes));
        }
    }
    const FixedParts fixed(board, job);
    for (const model::EdgeRule& rule : job.edgeRules) {
        const FixReason reason = fixed.GetReason(rule.part);
        if (IsAlwaysFixed(reason)) {
            Refuse(std::format("{} has an edge rule but can't move ({})",
                               board.GetDesignConst().partRefdes[rule.part.value], ReasonText(reason)));
        }
    }
}

void StartOnEdges(model::Scorer& scorer, Placement& placement, const PlacementJob& job)
{
    for (const model::EdgeRule& rule : job.edgeRules) {
        const std::uint32_t p = rule.part.value;
        const bool isBottom = placement.sides[p] != 0;
        const model::SearchPose turned{placement.poses[p].anchor,
                                       model::NormalizeDdeg(rule.angle.value_or(placement.poses[p].angle))};
        const model::SearchPose onEdge = scorer.SnapToEdge(rule.part, turned, isBottom);
        static_cast<void>(scorer.ApplyMove(rule.part, onEdge, isBottom));
        placement.poses[p] = onEdge;
    }
}

} // namespace perfboard::solvers
