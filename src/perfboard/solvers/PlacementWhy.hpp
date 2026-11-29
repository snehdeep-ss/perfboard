// PlacementWhy (L1-P2): why a placement is not legal, for the placement's report, and how the board as given
// stands against the same rules. The search does not keep why a part is illegal (LegaliseResult lists the
// parts only); this finds it again after the search, from the placement reported, with
// model::Scorer::ExplainPart. It never changes a placement and the search never calls it.
//
// "As given" is the search's own start: the board as placed (AsPlaced) before the job moves anything (in a
// session, its head revision when the job started, not always the file as opened), scored
// with the job's own rules (its edge rules and gaps), as PlacementSearch::Run scores SearchResult::start.
//
// Plain C++ on the model: no KiCad.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/solvers/FixedParts.hpp"
#include "perfboard/solvers/PlacementJob.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace perfboard::solvers {

// The search's own rules, one by one (model/Score.hpp), in the order a report lists them.
enum class PlacementRule : std::uint8_t {
    k_Overlap,  // a courtyard meets another part's courtyard, or a hole (D1-T13b)
    k_Gap,      // closer than the job's gap to another part, the courtyards apart (D1c-T4)
    k_OffBoard, // the courtyard box is not wholly on the board
    k_Area,     // not wholly inside one of its placement areas
    k_Keepout,  // touches a rule area that forbids footprints on its side
    k_Edge,     // its edge rule is not met
};
inline constexpr std::size_t k_placementRuleCount = 6;

// One rule one part breaks.
struct RuleBreak
{
    model::PartIndex part;
    PlacementRule rule = PlacementRule::k_Overlap;
    // k_Overlap, k_Gap: the other parts (part indices); k_Area, k_Keepout: the rule areas (indices into the
    // design's ruleAreas); empty for the others. Ascending.
    std::vector<std::uint32_t> others;
    bool isAsGiven = false; // the part broke this same rule on the board as given

    bool operator==(const RuleBreak&) const = default;
};

// The movable parts that break a rule on the board as given.
struct AsGivenCounts
{
    std::int64_t movableBreaking = 0; // breaking any rule
    std::int64_t tooClose = 0;        // overlapping another part, or closer than the gap (k_Overlap or k_Gap)
    std::array<std::int64_t, k_placementRuleCount> byRule{}; // by PlacementRule (a part may break several)

    bool operator==(const AsGivenCounts&) const = default;
};

struct PlacementWhy
{
    // For each part of `parts`, in that order, each rule it breaks in the placement, in PlacementRule order.
    std::vector<RuleBreak> breaks;
    AsGivenCounts asGiven;
};

// Why each of `parts` breaks a rule in `placement` (one pose and side per part of `board`) under `job`'s
// rules, whether it broke the same rule on the board as given, and the movable parts (by `fixed`) breaking a
// rule as given. A part of `parts` that breaks nothing in `placement` gets no entry. Two scorer set-ups and
// one query per part named and per movable part breaking a rule as given.
[[nodiscard]] PlacementWhy ExplainPlacement(const model::Board& board, const PlacementJob& job,
                                            const FixedParts& fixed, const Placement& placement,
                                            std::span<const model::PartIndex> parts);

} // namespace perfboard::solvers
