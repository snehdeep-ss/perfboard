// PlacementRequest (D1-T7): a placement job as a caller asks for it (the command line's
// `optimize_placement`; D1-T8's OptimizePlacement RPC), its parts named by ItemRef, and the report the
// Session gives back. ResolveJob turns a request into the search's job on our board model;
// MakePlacementReport tells what the search found, in the parts' names. Field names follow the proto's
// PlacementJob (as D1-T8 extends it).
//
// No KiCad: part of perfboard_kernel.

#pragma once

#include "perfboard/kernel/PlacementCopper.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Score.hpp"
#include "perfboard/solvers/FixedParts.hpp"
#include "perfboard/solvers/PlacementJob.hpp"
#include "perfboard/solvers/PlacementSearch.hpp"
#include "perfboard/solvers/PlacementWhy.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::kernel {

// One part pinned to a side of the board (the proto's PlaceOnEdge, with an angle: user, 2026-10-22).
struct EdgeRuleRequest
{
    ItemRef item;
    std::optional<model::BoardEdge> edge; // nothing: no side named (INVALID_JOB)
    std::optional<double> along;          // 0 to 1 over the places it fits along the side (model::EdgeRule)
    core::Nm overhangNm{0};
    std::optional<core::Ddeg> angle; // nothing: as placed

    bool operator==(const EdgeRuleRequest&) const = default;
};

// One decoupling pair as the caller gives it (D1-T10), its pads named as the decoupling view names them,
// "<part>.<number>" ("C7.2", "U1.4").
struct DecouplingPairRequest
{
    std::string capPower;
    std::string icPower;
    std::string capGround;
    std::string icGround;

    bool operator==(const DecouplingPairRequest&) const = default;
};

// One part's own gap (D1c-T5, the proto's PartGap): the job's gap for this part instead.
struct PartGapRequest
{
    ItemRef item;
    core::Nm gapNm{0};

    bool operator==(const PartGapRequest&) const = default;
};

struct PlacementRequest
{
    std::string branchId; // empty or "main", as for a transaction
    std::optional<std::uint64_t> expectRevision;
    bool isDryRun = false; // search and measure the winner, then take it back
    std::string intent;    // the journal entry's, before the job's own words (JobIntent)
    CheckPolicy checks;    // M5-T9: the winner's transaction's (scoped_drc checks its edit)
    std::uint64_t seed = 1;
    std::int32_t seeds = 0;        // 0: k_defaultSeeds
    std::int32_t threads = 0;      // 0: all the machine's; it never changes the result
    std::int64_t movesPerSeed = 0; // 0: solvers::MoveBudget's default
    std::int32_t timeBudgetMs = 0; // the whole job's safety stop (solvers::PlacementJob; 0: none)
    bool canFlip = false;
    bool shouldMoveConnectors = false;
    bool shouldMoveMountingHoles = false;
    bool shouldMoveTestPoints = false;
    std::vector<ItemRef> movable; // empty: every part the rules allow
    std::vector<ItemRef> fixed;
    std::vector<EdgeRuleRequest> edgeRules;
    // The proto's ScoreSpec.weights: each term's weight as a multiple of its default (k_scoreTerms).
    std::map<std::string, double> weights;
    // The decoupling pairs the search pulls together (D1-T10); empty: the detected ones that are no guess.
    std::vector<DecouplingPairRequest> decouplingPairs;
    // Room between parts (D1c-T5; solvers::PlacementJob's gapNm and partGaps): every part's gap, and some
    // parts' own instead.
    core::Nm gapNm{0};
    std::vector<PartGapRequest> partGaps;
    // L1-P1: KiCad's copper checks on the legal seeds before one is committed (PlacementCopper.hpp). On by
    // default; off only from the JSON request file ("copper_check": false), for tests and for the engine as
    // it was before L1-P1. Not in the proto: an AI can't turn it off (the lead's Q-b a).
    bool isCopperChecked = true;

    bool operator==(const PlacementRequest&) const = default;
};

inline constexpr std::int32_t k_defaultSeeds = 8;
// The score terms a request may weigh: wirelength (HPWL), overlap, outside (parts off the board), region
// (placement areas and keepouts), edge (edge rules: the distance to go and the rules not met), decap_distance
// (the decoupling pairs' lengths, D1-T10).
inline constexpr std::array<std::string_view, 6> k_scoreTerms{"wirelength", "overlap", "outside",
                                                              "region",     "edge",    "decap_distance"};
inline constexpr std::int32_t k_maxJobThreads = 256;
inline constexpr std::size_t k_maxDecouplingPairs = 10'000; // as many as a request may list ops (k_maxOps)
inline constexpr std::size_t k_maxPadNameBytes = 2 * k_maxNameBytes + 1; // a part's name, a dot, a pad number
// Room left in a journal entry's intent for the job's own words (JobIntent): at most about 380 bytes with all
// six weights, given decoupling pairs and gaps; the Session checks the whole intent again before the search.
inline constexpr std::size_t k_jobIntentBytes = 400;

// The job on `board`, or what is wrong with the request: the planner's codes for a part name
// (UNKNOWN_REF, AMBIGUOUS_REF, REF_KIND_NOT_ALLOWED, TEXT_TOO_LONG); TEXT_TOO_LONG for an intent longer than
// k_maxTextBytes - k_jobIntentBytes; UNKNOWN_SCORE_TERM for a weight not in k_scoreTerms; UNKNOWN_REF for a
// decoupling pair's pad no part has; TEXT_TOO_LONG for a pad name longer than k_maxPadNameBytes;
// AMBIGUOUS_REF for a capacitor pad number several of its pads share; INVALID_JOB for a thread count out of
// range, more than k_maxOps movable, fixed, edge_rules or part_gaps items, an edge rule naming no side or
// with an angle past k_maxRotationDdeg, a weight below 0 or not a number, more than k_maxDecouplingPairs
// decoupling pairs, or one whose two capacitor pads (or two IC pins) are not two pads of one part, or whose
// capacitor is its IC, or anything solvers::CheckJob refuses (with its words: a gap below 0 or over
// solvers::k_maxGapNm, a part with two gaps of its own). The job's pad pairs: the request's decoupling
// pairs if it gives any (a pin number the IC shares between pads, a SOT-223's tab and leg, is chosen as
// FindDecoupling chooses, on `asOpened`; a pair given twice pulls twice as hard), else
// DetectedPadPairs(board, asOpened). `asOpened`: the same board as it was opened, or null (then the detected
// pairs come from the spread, Decoupling.hpp, and positions are read on `board`).
[[nodiscard]] std::variant<solvers::PlacementJob, ErrorInfo>
ResolveJob(const model::Board& board, const PlacementRequest& request, const model::Board* asOpened);

// The pad pairs the search pulls together for the detected decoupling pairs (analysis::FindDecoupling with
// `asOpened`, which may be null), leaving out the guesses: each pair's capacitor power pad with its IC power
// pin, and its ground pad with the IC ground pin.
[[nodiscard]] std::vector<model::PadPair> DetectedPadPairs(const model::Board& board,
                                                           const model::Board* asOpened);

// The journal entry's intent: the request's ("optimize placement" if empty), then the job that made it, e.g.
// "place the heap (placement search: seed 1, 8 seeds, 3820000 moves each)", and its weights if it gives any
// ("; weights: edge 2, overlap 1"), how many decoupling pairs it gives if any ("; 3 decoupling pairs
// given"), and its gaps if any ("; gap 1000000 nm between parts; 2 parts' own gaps"). The thread count is
// left out: it never changes the result, so the journal is the same with any.
[[nodiscard]] std::string JobIntent(const PlacementRequest& request, const solvers::PlacementJob& job,
                                    std::int64_t movesPerSeed);

struct FixedPartInfo
{
    std::string part;   // the part's unique name (model::Design::partNames)
    std::string reason; // solvers::ReasonText

    bool operator==(const FixedPartInfo&) const = default;
};

struct SeedSummary
{
    std::uint64_t seed = 0;
    double cost = 0.0;
    bool isLegal = false;
    model::ScoreTerms terms;
    std::int64_t accepted = 0; // annealing moves kept
    double seconds = 0.0;      // wall time (timing only)
    double triesPerSecond = 0.0;
    bool isSkipped = false; // never started: the job was cancelled or past its deadline first
    // L1-P1: the copper check judged this seed, and how many findings made it unclean (0: clean).
    bool isCopperChecked = false;
    std::int64_t copperFindings = 0;
};

// L1-P2: one rule one part breaks in the placement reported (the search's winner), and against what.
struct PartRuleBreak
{
    std::string part; // the part's unique name (model::Design::partNames)
    solvers::PlacementRule rule = solvers::PlacementRule::k_Overlap;
    // The other parts it meets (overlap, gap) or the rule areas' names (area, keepout), by part or area
    // order: the first k_maxOthersNamed of `othersTotal`. Empty for the others.
    std::vector<std::string> others;
    std::int64_t othersTotal = 0;
    bool isAsGiven = false; // the part broke this same rule on the board as given
    bool isFixed = false;   // a fixed part (illegalFixedParts): not the search's to move

    bool operator==(const PartRuleBreak&) const = default;
};

inline constexpr std::size_t k_maxOthersNamed = 8;

// Why a placement was refused PLACEMENT_NOT_LEGAL (the proto's PlacementReport.NotLegalReason).
enum class NotLegalReason : std::uint8_t {
    k_None,   // not refused for that
    k_Rules,  // the search's own rules (overlap, off the board, area, keepout, edge, gap): no legal seed
    k_Copper, // L1-P1: every legal seed checked had a new copper finding
};

// What the search found: always the same for the same request and board, except the times.
struct PlacementReport
{
    bool isLegal = false;
    bool isRepeatable = true;
    std::int64_t parts = 0;
    std::int64_t movable = 0;
    std::int64_t movesPerSeed = 0;
    std::size_t winner = 0;   // index into `seeds`: the search's winner
    model::ScoreTerms before; // the board as it was (with the job's edge rules)
    // L1-P1: the placement committed (the winner unless the copper check passed over it); the winner's when
    // nothing was committed.
    model::ScoreTerms after;
    double costBefore = 0.0;
    double costAfter = 0.0;
    std::vector<std::string> illegalParts;      // movable parts still breaking a rule (the winner's)
    std::vector<std::string> illegalFixedParts; // fixed parts breaking a rule (not the search's to fix)
    // Of both lists, in part order, those whose only broken rule is the job's gap (D1c-T5): legal with no
    // gaps. In a legal placement the fixed parts here already stood that close to other fixed parts.
    std::vector<std::string> gapOnlyParts;
    std::vector<FixedPartInfo> fixed;     // every fixed part, with its reason, in part order
    std::vector<SeedSummary> seeds;       // in seed order
    std::int64_t decouplingPairCount = 0; // the decoupling pairs the search pulled together (D1-T10)
    bool areDecouplingPairsGiven = false; // they came with the job (else: detected)
    std::int32_t threads = 0;             // timing only
    double searchSeconds = 0.0;           // timing only
    CopperCheckReport copper;             // L1-P1: what the copper check did
    NotLegalReason notLegalReason = NotLegalReason::k_None;
    // L1-P2: for each part of illegalParts and illegalFixedParts, in part order, each rule it breaks in the
    // winner's placement (solvers::ExplainPlacement); and the movable parts breaking a rule on the board as
    // given, judged by the job's own rules.
    std::vector<PartRuleBreak> ruleBreaks;
    solvers::AsGivenCounts asGiven;
};

[[nodiscard]] PlacementReport MakePlacementReport(const model::Board& board, const solvers::PlacementJob& job,
                                                  const solvers::FixedParts& fixed,
                                                  const solvers::SearchResult& result);

// PLACEMENT_NOT_LEGAL: the best seed still leaves `report`'s illegal parts breaking a rule (with `job`'s gap
// among the rules named, if it has one). L1-P2: when movable parts break a rule on the board as given
// (`report.asGiven`), the message says how many, and the hint offers no more moves or seeds: the board as
// given does not keep the rule either.
[[nodiscard]] ErrorInfo NotLegalError(const model::Board& board, const solvers::PlacementJob& job,
                                      const solvers::SearchResult& result, const PlacementReport& report);

// What Session::OptimizePlacement gives back.
struct OptimizeResult
{
    ApplyResult apply;                     // of the winner's transaction, or the refusal
    std::optional<PlacementReport> report; // unset if the request was refused before the search
};

} // namespace perfboard::kernel
