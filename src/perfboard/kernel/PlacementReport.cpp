// PlacementReport (D1-T7): what the search found, in the parts' names, and the refusal when its winner is not
// legal (PlacementRequest.hpp declares them). In its own file to keep PlacementRequest.cpp to the request
// (docs/STRUCTURE.md's size guide, D1c-T5).
//
// No KiCad: part of perfboard_kernel.

#include "perfboard/kernel/PlacementRequest.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

namespace perfboard::kernel {

namespace {

// How a part is named in an error's `involved` list: by refdes if only it has that refdes, else by uuid.
ItemRef RefOf(const model::Board& board, const model::PartIndex part)
{
    const model::Design& design = board.GetDesignConst();
    const std::string& refdes = design.partRefdes[part.value];
    if (board.FindPartsByRefdes(refdes).size() == 1) {
        return {ItemRef::Kind::k_Refdes, refdes};
    }
    return {ItemRef::Kind::k_Uuid, design.partIds[part.value]};
}

std::vector<std::string> NamesOf(const model::Board& board, const std::vector<model::PartIndex>& parts)
{
    std::vector<std::string> names;
    names.reserve(parts.size());
    for (const model::PartIndex part : parts) {
        names.push_back(board.GetDesignConst().partNames[part.value]);
    }
    return names;
}

// Whether the job keeps any room between parts: a gap that is not 0, for every part or for one.
bool HasGaps(const solvers::PlacementJob& job)
{
    return job.gapNm.GetValue() != 0 || std::ranges::any_of(job.partGaps, [](const solvers::PartGap& own) {
               return own.gapNm.GetValue() != 0;
           });
}

// Of the winner's illegal parts, moved or fixed, in part order: those legal with no gaps (scored again on the
// winner's placement without them, with the job's edge rules), that is, the parts whose only broken rule is
// the job's gap.
std::vector<std::string> GapOnlyParts(const model::Board& board, const solvers::PlacementJob& job,
                                      const solvers::SeedOutcome& winner)
{
    std::vector<std::string> names;
    if (!HasGaps(job) || (winner.legal.illegalParts.empty() && winner.legal.illegalFixedParts.empty())) {
        return names;
    }
    std::vector<model::PartIndex> illegal = winner.legal.illegalParts;
    illegal.insert(illegal.end(), winner.legal.illegalFixedParts.begin(),
                   winner.legal.illegalFixedParts.end());
    std::ranges::sort(illegal, {}, &model::PartIndex::value);
    model::Scorer noGaps(board, job.edgeRules);
    static_cast<void>(noGaps.ScoreCandidate(winner.placement.poses, winner.placement.sides));
    for (const model::PartIndex part : illegal) {
        if (noGaps.IsPartLegal(part)) {
            names.push_back(board.GetDesignConst().partNames[part.value]);
        }
    }
    return names;
}

// The first k_maxOthersNamed of `entry`'s others by name: parts' unique names, or rule areas' names (area,
// keepout).
std::vector<std::string> OthersNamed(const model::Board& board, const solvers::RuleBreak& entry)
{
    const model::Design& design = board.GetDesignConst();
    const bool isArea =
        entry.rule == solvers::PlacementRule::k_Area || entry.rule == solvers::PlacementRule::k_Keepout;
    std::vector<std::string> names;
    for (std::size_t i = 0; i < std::min(entry.others.size(), k_maxOthersNamed); ++i) {
        const std::uint32_t other = entry.others[i];
        names.push_back(isArea ? design.ruleAreas[other].name : design.partNames[other]);
    }
    return names;
}

// L1-P2: why each part of the winner's two lists breaks a rule, in part order, and the board as given.
void ExplainRules(const model::Board& board, const solvers::PlacementJob& job,
                  const solvers::FixedParts& fixed, const solvers::SeedOutcome& winner,
                  PlacementReport& report)
{
    std::vector<model::PartIndex> named = winner.legal.illegalParts;
    named.insert(named.end(), winner.legal.illegalFixedParts.begin(), winner.legal.illegalFixedParts.end());
    std::ranges::sort(named, {}, &model::PartIndex::value);
    const solvers::PlacementWhy why = solvers::ExplainPlacement(board, job, fixed, winner.placement, named);
    report.asGiven = why.asGiven;
    for (const solvers::RuleBreak& entry : why.breaks) {
        report.ruleBreaks.push_back(
            {board.GetDesignConst().partNames[entry.part.value], entry.rule, OthersNamed(board, entry),
             static_cast<std::int64_t>(entry.others.size()), entry.isAsGiven, fixed.IsFixed(entry.part)});
    }
}

} // namespace

PlacementReport MakePlacementReport(const model::Board& board, const solvers::PlacementJob& job,
                                    const solvers::FixedParts& fixed, const solvers::SearchResult& result)
{
    PlacementReport report;
    report.isLegal = result.isLegal;
    report.isRepeatable = result.isRepeatable;
    report.parts = static_cast<std::int64_t>(board.PartCount());
    report.movable = static_cast<std::int64_t>(fixed.GetMovable().size());
    report.movesPerSeed = solvers::MoveBudget(job, fixed.GetMovable().size());
    report.winner = result.winner;
    report.before = result.start;
    report.costBefore = model::Combine(result.start, job.weights);
    const solvers::SeedOutcome& winner = result.GetWinnerConst();
    report.after = winner.terms;
    report.costAfter = winner.cost;
    report.illegalParts = NamesOf(board, winner.legal.illegalParts);
    report.illegalFixedParts = NamesOf(board, winner.legal.illegalFixedParts);
    report.gapOnlyParts = GapOnlyParts(board, job, winner);
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        if (fixed.IsFixed({p})) {
            report.fixed.push_back({board.GetDesignConst().partNames[p],
                                    std::string(solvers::ReasonText(fixed.GetReason({p})))});
        }
    }
    for (const solvers::SeedOutcome& seed : result.seeds) {
        const double seconds = seed.anneal.seconds + seed.legaliseSeconds;
        report.seeds.push_back(
            {seed.seed, seed.cost, seed.legal.isLegal, seed.terms, seed.anneal.accepted, seconds,
             seed.anneal.seconds > 0.0 ? static_cast<double>(seed.anneal.tries) / seed.anneal.seconds : 0.0,
             seed.isSkipped});
    }
    ExplainRules(board, job, fixed, winner, report);
    report.decouplingPairCount = static_cast<std::int64_t>(job.padPairs.size() / 2);
    report.threads = result.threads;
    report.searchSeconds = result.seconds;
    return report;
}

ErrorInfo NotLegalError(const model::Board& board, const solvers::PlacementJob& job,
                        const solvers::SearchResult& result, const PlacementReport& report)
{
    const solvers::SeedOutcome& winner = result.GetWinnerConst();
    const bool hasGaps = HasGaps(job);
    const std::int64_t asGiven = report.asGiven.movableBreaking;
    // L1-P2: a board that broke the rules before the job (its head revision then: "as given") is no proof a
    // legal placement exists, so no more moves or seeds are offered then (B618).
    const std::string given =
        asGiven > 0 ? std::format("; before this job, {} of the {} parts it moves already broke one", asGiven,
                                  report.movable)
                    : "";
    const std::string hint =
        asGiven > 0
            ? std::format("the board before this job did not keep these rules either, so a longer search is "
                          "not likely to help: keep the board as placed, move fewer parts, {}or give them "
                          "more room; nothing was changed",
                          hasGaps ? "a smaller gap " : "")
            : std::format("give the job more moves or seeds, fewer rules, {}or more room; nothing was "
                          "changed",
                          hasGaps ? "a smaller gap " : "");
    ErrorInfo error{std::string(error_code::k_placementNotLegal),
                    std::format("no seed of {} placed every part legally; the best leaves {} breaking a rule "
                                "(overlap{}, off the board, out of its area, in a keepout or off its edge){}",
                                result.seeds.size(), winner.legal.illegalParts.size(),
                                hasGaps ? ", closer than the job's gap" : "", given),
                    {},
                    hint};
    for (const model::PartIndex part : winner.legal.illegalParts) {
        error.involved.push_back(RefOf(board, part));
    }
    return error;
}

} // namespace perfboard::kernel
