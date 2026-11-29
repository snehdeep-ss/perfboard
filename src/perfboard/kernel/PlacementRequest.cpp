#include "perfboard/kernel/PlacementRequest.hpp"

#include "perfboard/analysis/Decoupling.hpp"
#include "perfboard/analysis/NetRoles.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/solvers/EdgeRules.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <functional>
#include <map>
#include <string_view>
#include <utility>

namespace perfboard::kernel {

namespace {

ErrorInfo InvalidJob(std::string message)
{
    return {std::string(error_code::k_invalidJob),
            std::move(message),
            {},
            "fix the job: the message names the problem"};
}

// Each of `refs` as a part of `board`, appended to `parts`; the first name that can't be used, if any.
std::optional<ErrorInfo> ResolveAll(const model::Board& board, const std::vector<ItemRef>& refs,
                                    std::vector<model::PartIndex>& parts)
{
    for (const ItemRef& ref : refs) {
        std::variant<model::PartIndex, ErrorInfo> part = ResolvePart(ref, board);
        if (auto* error = std::get_if<ErrorInfo>(&part)) {
            return std::move(*error);
        }
        parts.push_back(std::get<model::PartIndex>(part));
    }
    return std::nullopt;
}

// The parts' own gaps (D1c-T5), appended to `gaps`; the first name that can't be used, if any
// (solvers::CheckJob checks the numbers).
std::optional<ErrorInfo> ResolvePartGaps(const model::Board& board,
                                         const std::vector<PartGapRequest>& requests,
                                         std::vector<solvers::PartGap>& gaps)
{
    for (const PartGapRequest& own : requests) {
        std::variant<model::PartIndex, ErrorInfo> part = ResolvePart(own.item, board);
        if (auto* error = std::get_if<ErrorInfo>(&part)) {
            return std::move(*error);
        }
        gaps.push_back({std::get<model::PartIndex>(part), own.gapNm});
    }
    return std::nullopt;
}

// The edge rules with their parts, appended to `rules`; the first problem, if any.
std::optional<ErrorInfo> ResolveEdgeRules(const model::Board& board,
                                          const std::vector<EdgeRuleRequest>& requests,
                                          std::vector<model::EdgeRule>& rules)
{
    for (const EdgeRuleRequest& rule : requests) {
        if (rule.angle && std::abs(rule.angle->GetValue()) > k_maxRotationDdeg) {
            return InvalidJob(
                std::format("an edge rule's angle is {} tenths of a degree (at most {} each way)",
                            rule.angle->GetValue(), k_maxRotationDdeg));
        }
        std::variant<model::PartIndex, ErrorInfo> part = ResolvePart(rule.item, board);
        if (auto* error = std::get_if<ErrorInfo>(&part)) {
            return std::move(*error);
        }
        if (!rule.edge) {
            return InvalidJob(std::format("{}'s edge rule names no side of the board", rule.item.value));
        }
        rules.push_back(
            {std::get<model::PartIndex>(part), *rule.edge, rule.along, rule.overhangNm, rule.angle});
    }
    return std::nullopt;
}

// "wirelength, overlap, outside, region or edge".
std::string TermList()
{
    std::string list;
    std::size_t count = 0;
    for (const std::string_view term : k_scoreTerms) {
        if (count > 0) {
            list += count + 1 == k_scoreTerms.size() ? " or " : ", ";
        }
        list += term;
        ++count;
    }
    return list;
}

// Each weight given times its term's default weight(s) in `weights`; UNKNOWN_SCORE_TERM for a name not in
// k_scoreTerms, INVALID_JOB for a weight below 0 or not a number (as the caller sent it).
std::optional<ErrorInfo> ApplyWeights(const std::map<std::string, double>& given,
                                      model::ScoreWeights& weights)
{
    for (const auto& [term, factor] : given) {
        if (std::ranges::find(k_scoreTerms, term) == k_scoreTerms.end()) {
            return ErrorInfo{std::string(error_code::k_unknownScoreTerm),
                             "no score term '" + term + "'",
                             {},
                             "weigh " + TermList()};
        }
        if (!std::isfinite(factor) || factor < 0.0) {
            return InvalidJob(
                std::format("the weight for {} is {}: weights are numbers of 0 or more", term, factor));
        }
        if (term == "wirelength") {
            weights.perHpwlMm *= factor;
        } else if (term == "overlap") {
            weights.perOverlapMm2 *= factor;
        } else if (term == "outside") {
            weights.perPartOutside *= factor;
        } else if (term == "region") {
            weights.perAreaViolation *= factor;
            weights.perKeepoutViolation *= factor;
        } else if (term == "edge") {
            weights.perEdgeMm *= factor;
            weights.perEdgeViolation *= factor;
        } else if (term == "decap_distance") {
            weights.perPairMm *= factor;
        }
    }
    return std::nullopt;
}

using PartsByName = std::map<std::string_view, model::PartIndex, std::less<>>;
using PairPads = std::array<model::PadIndex, 4>; // cap power, IC power, cap ground, IC ground

// The pads named "<part>.<number>" (the part's unique name, Design::partNames): usually one; more when pads
// of the part share the number (a SOT-223's tab and leg); none if no part has it. A part name or a pad number
// may hold a dot too ("U1.1.2"), so each dot is tried; the first that names a pad wins.
std::vector<model::PadIndex> FindPads(const model::Board& board, const PartsByName& parts,
                                      const std::string_view name)
{
    const model::Design& design = board.GetDesignConst();
    std::vector<model::PadIndex> pads;
    for (std::size_t dot = name.find('.'); dot != std::string_view::npos && pads.empty();
         dot = name.find('.', dot + 1)) {
        const auto part = parts.find(name.substr(0, dot));
        if (part == parts.end()) {
            continue;
        }
        const std::uint32_t first = board.GetFirstPad(part->second).value;
        for (std::uint32_t pad = first; pad < first + board.GetPadCount(part->second); ++pad) {
            if (design.padNumbers[pad] == name.substr(dot + 1)) {
                pads.push_back(model::PadIndex{pad});
            }
        }
    }
    return pads;
}

// Of `pads`, the one nearest `to` on `where` (ties to the lower pad).
model::PadIndex NearestPad(const model::Board& where, const std::vector<model::PadIndex>& pads,
                           const model::PadIndex to)
{
    const model::Point from = where.GetBoardPosition(to);
    const auto distance = [&where, &from](const model::PadIndex pad) {
        const model::Point at = where.GetBoardPosition(pad);
        return std::hypot(static_cast<double>((at.x - from.x).GetValue()),
                          static_cast<double>((at.y - from.y).GetValue()));
    };
    model::PadIndex best = pads.front();
    for (const model::PadIndex pad : pads) {
        if (distance(pad) < distance(best)) {
            best = pad;
        }
    }
    return best;
}

std::string PairText(const DecouplingPairRequest& pair)
{
    return std::format("{}, {}, {}, {}", Shorten(pair.capPower, k_maxNameBytes),
                       Shorten(pair.icPower, k_maxNameBytes), Shorten(pair.capGround, k_maxNameBytes),
                       Shorten(pair.icGround, k_maxNameBytes));
}

// One pair's four pads. A pin number the IC shares between pads is chosen as FindDecoupling chooses
// (Decoupling.hpp): the power pin nearest the capacitor's power pad on `asOpened` (the board as opened), the
// ground pin nearest that power pin. A capacitor pad's number must name one pad.
std::variant<PairPads, ErrorInfo> ResolvePair(const model::Board& asOpened, const PartsByName& parts,
                                              const DecouplingPairRequest& pair)
{
    const std::array<const std::string*, 4> names{&pair.capPower, &pair.icPower, &pair.capGround,
                                                  &pair.icGround};
    std::array<std::vector<model::PadIndex>, 4> found;
    for (std::size_t k = 0; k < names.size(); ++k) {
        const std::string& name = *names.at(k);
        if (name.size() > k_maxPadNameBytes) {
            return ErrorInfo{std::string(error_code::k_textTooLong),
                             std::format("a pad name is longer than {} bytes", k_maxPadNameBytes),
                             {},
                             "name pads as the decoupling view does: <part>.<number>, e.g. C7.2"};
        }
        found.at(k) = FindPads(asOpened, parts, name);
        if (found.at(k).empty()) {
            return ErrorInfo{std::string(error_code::k_unknownRef),
                             "no pad named '" + Shorten(name, k_maxNameBytes) + "'",
                             {},
                             "name pads as the decoupling view does: <part>.<number>, e.g. C7.2"};
        }
    }
    if (found[0].size() > 1 || found[2].size() > 1) {
        return ErrorInfo{std::string(error_code::k_ambiguousRef),
                         "the decoupling pair " + PairText(pair) +
                             ": a capacitor pad's number names several pads",
                         {},
                         "give a capacitor whose two pads have their own numbers"};
    }
    const model::PadIndex icPower = NearestPad(asOpened, found[1], found[0].front());
    const PairPads pads{found[0].front(), icPower, found[2].front(), NearestPad(asOpened, found[3], icPower)};
    const model::PartIndex cap = asOpened.GetPart(pads[0]);
    const model::PartIndex ic = asOpened.GetPart(pads[1]);
    if (asOpened.GetPart(pads[2]) != cap || asOpened.GetPart(pads[3]) != ic || cap == ic ||
        pads[0] == pads[2] || pads[1] == pads[3]) {
        return InvalidJob(
            "the decoupling pair " + PairText(pair) +
            ": cap_power and cap_ground must be two pads of one part, ic_power and ic_ground two "
            "pins of another");
    }
    return pads;
}

// The caller's decoupling pairs as pad pairs, appended to `pairs`; what is wrong with the first bad one, if
// any (ResolveJob lists the refusals). `asOpened`: the job's board as it was opened (the same parts and pads;
// the positions there choose between pads that share a number).
std::optional<ErrorInfo> ResolvePadPairs(const model::Board& asOpened,
                                         const std::vector<DecouplingPairRequest>& given,
                                         std::vector<model::PadPair>& pairs)
{
    if (given.size() > k_maxDecouplingPairs) {
        return InvalidJob(
            std::format("{} decoupling pairs: a job takes at most {}", given.size(), k_maxDecouplingPairs));
    }
    PartsByName parts;
    const model::Design& design = asOpened.GetDesignConst();
    for (std::uint32_t part = 0; part < design.partNames.size(); ++part) {
        parts.emplace(design.partNames[part], model::PartIndex{part});
    }
    for (const DecouplingPairRequest& pair : given) {
        std::variant<PairPads, ErrorInfo> pads = ResolvePair(asOpened, parts, pair);
        if (auto* error = std::get_if<ErrorInfo>(&pads)) {
            return std::move(*error);
        }
        const PairPads& found = std::get<PairPads>(pads);
        pairs.push_back({found[0], found[1]});
        pairs.push_back({found[2], found[3]});
    }
    return std::nullopt;
}

solvers::PlacementJob JobNumbers(const PlacementRequest& request)
{
    solvers::PlacementJob job;
    job.seed = request.seed;
    job.seeds = request.seeds == 0 ? k_defaultSeeds : request.seeds;
    job.moves = request.movesPerSeed;
    job.timeBudgetMs = request.timeBudgetMs;
    job.canFlip = request.canFlip;
    job.shouldMoveConnectors = request.shouldMoveConnectors;
    job.shouldMoveMountingHoles = request.shouldMoveMountingHoles;
    job.shouldMoveTestPoints = request.shouldMoveTestPoints;
    job.gapNm = request.gapNm;
    return job;
}

} // namespace

std::variant<solvers::PlacementJob, ErrorInfo>
ResolveJob(const model::Board& board, const PlacementRequest& request, const model::Board* asOpened)
{
    if (request.intent.size() > k_maxTextBytes - k_jobIntentBytes) {
        return ErrorInfo{std::string(error_code::k_textTooLong),
                         "intent is longer than " + std::to_string(k_maxTextBytes - k_jobIntentBytes) +
                             " bytes (a job's intent leaves room for the job's own words)",
                         {},
                         "shorten the intent"};
    }
    for (const auto& [name, size] :
         {std::pair{"movable", request.movable.size()}, std::pair{"fixed", request.fixed.size()},
          std::pair{"edge_rules", request.edgeRules.size()},
          std::pair{"part_gaps", request.partGaps.size()}}) {
        if (size > k_maxOps) {
            return InvalidJob(std::format("{} {} items: a job takes at most {}", size, name, k_maxOps));
        }
    }
    if (request.threads < 0 || request.threads > k_maxJobThreads) {
        return InvalidJob(std::format("{} threads: a job runs 0 (all the machine's) to {}", request.threads,
                                      k_maxJobThreads));
    }
    solvers::PlacementJob job = JobNumbers(request);
    if (auto error = ResolveAll(board, request.movable, job.movable)) {
        return std::move(*error);
    }
    if (auto error = ResolveAll(board, request.fixed, job.fixed)) {
        return std::move(*error);
    }
    if (auto error = ResolveEdgeRules(board, request.edgeRules, job.edgeRules)) {
        return std::move(*error);
    }
    if (auto error = ResolvePartGaps(board, request.partGaps, job.partGaps)) {
        return std::move(*error);
    }
    if (auto error = ApplyWeights(request.weights, job.weights)) {
        return std::move(*error);
    }
    if (request.decouplingPairs.empty()) {
        job.padPairs = DetectedPadPairs(board, asOpened);
    } else if (auto error = ResolvePadPairs(asOpened != nullptr ? *asOpened : board, request.decouplingPairs,
                                            job.padPairs)) {
        return std::move(*error);
    }
    try {
        solvers::CheckJob(board, job);
    } catch (const core::EngineException& error) {
        if (error.GetCode() != core::ErrorCode::k_InvalidArgument) {
            throw;
        }
        return InvalidJob(error.what());
    }
    return job;
}

std::vector<model::PadPair> DetectedPadPairs(const model::Board& board, const model::Board* asOpened)
{
    const std::vector<analysis::NetRoleInfo> roles = analysis::FindNetRoles(board);
    std::vector<model::PadPair> pairs;
    for (const analysis::DecouplingPair& pair : analysis::FindDecoupling(board, roles, asOpened).pairs) {
        if (!pair.isGuess) {
            pairs.push_back({pair.capPower, pair.icPower});
            pairs.push_back({pair.capGround, pair.icGround});
        }
    }
    return pairs;
}

std::string JobIntent(const PlacementRequest& request, const solvers::PlacementJob& job,
                      const std::int64_t movesPerSeed)
{
    std::string intent = std::format("{} (placement search: seed {}, {} seeds, {} moves each",
                                     request.intent.empty() ? "optimize placement" : request.intent, job.seed,
                                     job.seeds, movesPerSeed);
    std::string separator = "; weights: ";
    for (const auto& [term, factor] : request.weights) { // a std::map: always in name order
        intent += std::format("{}{} {}", separator, term, factor);
        separator = ", ";
    }
    if (!request.decouplingPairs.empty()) {
        const std::size_t count = request.decouplingPairs.size();
        intent += std::format("; {} decoupling pair{} given", count, count == 1 ? "" : "s");
    }
    if (job.gapNm.GetValue() != 0) {
        intent += std::format("; gap {} nm between parts", job.gapNm.GetValue());
    }
    if (!job.partGaps.empty()) {
        const std::size_t count = job.partGaps.size();
        intent +=
            std::format("; {} part{} own gap{}", count, count == 1 ? "'s" : "s'", count == 1 ? "" : "s");
    }
    return intent + ")";
}

} // namespace perfboard::kernel
