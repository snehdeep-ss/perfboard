// Score (M4-T9): one number for how good a placement is, on our board model, for the placement search (M6).
// Lower is better. No KiCad.
//
// Terms (ScoreTerms): wirelength (total HPWL, Wirelength.hpp), courtyard overlap (area and pairs, each pair
// once, Overlap.hpp; holes below), parts whose courtyard box is not wholly on the board (the real outline,
// Regions.hpp's OutlineTest; none if the board has no closed outline), and two counts of broken region rules
// (D1-T4): a part of a placement area not wholly inside it, and a part touching a rule area that forbids
// footprints on its side. Combine adds them with plain weights (the request's ScoreSpec scales them, D1-T8).
//
// Holes (D1-T13b, KiCad's DRC "PTH inside courtyard"): a top part's body never overlaps a bottom part's, but
// a drilled pad goes through the board. So a courtyard over another part's hole counts as an overlap too, one
// per courtyard and hole, its area added: on the other side always; on its own side only when the hole is not
// inside its part's courtyard (k_holeInsideMarginNm), since a hole inside it is in a courtyard overlap
// already. Hole against hole is KiCad's hole-to-hole spacing, not a courtyard rule: not counted (BACKLOG
// B157). The hole code is in ScoreHoles.cpp.
//
// Pad pairs (D1-T10): pads the search should keep close (a decoupling capacitor's pads and its IC's pins,
// analysis/Decoupling.hpp); the term is their lengths added up, a loop-length proxy (the real loop area stays
// for M5).
//
// Edge rules (D1-T6, user 2026-10-22): a part pinned to one side of the board (EdgeRule, the proto's
// PlaceOnEdge). The side is the real outline: the board edge straight out from the part (OutlineTest's
// FurthestOut over the part's span). The rule is met when the part's outer face is within k_edgeToleranceNm
// inside that edge or past it by at most the rule's overhang, and its middle is where the rule says along the
// side (within k_edgeToleranceNm of its `along` place; with no `along`, anywhere the part fits within the
// board's extent). Two terms: the distance still to go (nm, so the search feels the pull from afar) and the
// rules not met. The overhang is cut off the box before the outside test (a connector sticking out on purpose
// is not outside), never the whole box: a part wholly past the edge is off the board whatever its overhang.
//
// Gaps (D1c-T4): room a part keeps from every other part on its side, for tracks and vias between them. In
// the overlap test only (the outline, placement areas, keepouts, edge rules and holes keep the true box),
// each courtyard box grows by half its own part's gap (rounded down), so two parts must stand more than half
// of each's gap apart, added up (touching grown boxes meet, as courtyards do). A gap counts against every
// part, moved or fixed. The overlap terms then hold the gaps not kept too (every same-side pair's area
// measured on the grown boxes, as in D1c-T3's spike), and gapPairs says how many of the pairs meet only
// through the gaps: the real courtyard overlaps are the rest. No gaps (the default): the score is exactly as
// before.
//
// Keepouts as KiCad's DRC checks them (pcbexpr_functions.cpp): an area that forbids footprints on F.Cu
// applies to the parts on the top, on B.Cu to those on the bottom. A part with an estimated courtyard counts
// too (KiCad's DRC skips it; the search shouldn't put it there either).
//
// Scorer keeps one placement (at first the board as placed) and answers three questions:
// - MoveChange: how the terms change if one part goes to a new pose and side (the placement is kept);
// - ApplyMove (D1-T4): the same, and the move is kept (the search accepted it): only that part's pads, box,
//   grid entry and rule counts change, so the kept terms stay exactly those of a full rescore. Right after a
//   MoveChange for the same move (as the search calls them) it reuses that work;
// - ScoreCandidate: the terms of a whole new placement (which then becomes the kept one).
// It sets aside all its memory in the constructor; the questions allocate nothing, throw nothing and make no
// virtual calls (Zone A, CODING_STANDARD §3.1). Courtyards are boxes: at odd angles the box of the turned box
// (Pose.hpp's BoxAt). Positions come from the search form (ApplySearch). One Scorer per thread.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Overlap.hpp"
#include "perfboard/model/Regions.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::model {

struct ScoreTerms
{
    std::int64_t hpwlNm = 0;
    // The area of every overlapping pair of courtyards, each pair once, and of every courtyard over another
    // part's hole (D1-T13b: the rule in the header comment).
    std::int64_t overlapNm2 = 0;
    // How many pairs of courtyards meet (overlap or touch), and how many (courtyard, hole) pairs.
    std::int64_t overlapPairs = 0;
    std::int64_t partsOutside = 0; // parts whose courtyard box is not wholly on the board
    // (part, placement area) pairs where the part's courtyard box is not wholly inside its area.
    std::int64_t areaViolations = 0;
    // (part, rule area) pairs where the part's courtyard box touches an area that forbids footprints on the
    // part's side.
    std::int64_t keepoutViolations = 0;
    std::int64_t edgeDistanceNm = 0; // how far, in all, the edge-ruled parts still are from their places
    std::int64_t edgeViolations = 0; // edge rules not met
    std::int64_t pairDistanceNm = 0; // the pad pairs' lengths, added up (D1-T10: decoupling loops)
    // Of overlapPairs, the pairs of courtyards that meet only through their gaps (their true boxes are
    // apart). Not weighted: overlapNm2 already holds their area.
    std::int64_t gapPairs = 0;

    bool operator==(const ScoreTerms&) const = default;
};

// Plain weights for Combine: per mm of HPWL, per mm² of overlap, per part outside, per broken region rule,
// per mm an edge-ruled part still has to go, per edge rule not met, per mm of pad-pair length.
struct ScoreWeights
{
    double perHpwlMm = 1.0;
    double perOverlapMm2 = 10.0;
    double perPartOutside = 100.0;
    double perAreaViolation = 100.0;
    double perKeepoutViolation = 100.0;
    double perEdgeMm = 10.0;
    double perEdgeViolation = 100.0;
    double perPairMm = 2.0; // D1-T10, measured on One-Air-Max: 1 cost 5.5 % wire, 5 cost 15 %, 2 none
};

// Two pads the search should keep close (D1-T10: a decoupling capacitor's pad and its IC's pin). Its length
// is the straight distance between them (Wirelength.hpp's RoundedDistance, KiCad's exact integer distance).
struct PadPair
{
    PadIndex a;
    PadIndex b;

    bool operator==(const PadPair&) const = default;
};

// A part pinned to one side of the board (D1-T6, the proto's PlaceOnEdge).
struct EdgeRule
{
    PartIndex part;
    BoardEdge edge = BoardEdge::k_Left;
    // Where along the side, 0 to 1, over the places it fits within the outline's box (left to right on the
    // top and bottom, top to bottom on the left and right): 0 puts the part at the side's start, 1 at its
    // end. Nothing: anywhere it fits.
    std::optional<double> along;
    core::Nm overhangNm{0}; // how far its courtyard may stick out past the edge (connectors often do), >= 0
    // The angle the search gives it and keeps (which side of a connector is its opening isn't in the
    // footprint, so the AI or the engineer's board says). Nothing: as placed. Not read by the score.
    std::optional<core::Ddeg> angle;
};

// How close to its place an edge-ruled part must be, each way: the courtyard margin (0.25 mm).
inline constexpr core::Nm k_edgeToleranceNm{250'000};

// A hole is inside its part's courtyard (D1-T13b) when its box is at least this far inside the courtyard's
// box, in the part's own frame: far more than BoxAt's rounding, so it stays inside at any angle, either side.
inline constexpr core::Nm k_holeInsideMarginNm{1'000};

[[nodiscard]] double Combine(const ScoreTerms& terms, const ScoreWeights& weights) noexcept;

// The terms of `a` minus those of `b`, and plus.
[[nodiscard]] ScoreTerms Minus(const ScoreTerms& a, const ScoreTerms& b) noexcept;
[[nodiscard]] ScoreTerms Plus(const ScoreTerms& a, const ScoreTerms& b) noexcept;

class Scorer
{
public:
    // Sets up everything for `board` (which must outlive the scorer, unchanged) and scores it as placed. The
    // overlap grid covers the outline's box and the parts' boxes as placed; it and the outline test have
    // cells the size of the median part. `edgeRules` (copied): at most one per part, each with a valid part,
    // `along` in [0, 1] and no negative overhang, and only on a board with an outline (solvers' EdgeRules
    // checks a job's rules; here a broken one stops the program). `padPairs` (copied): pads of the board;
    // their lengths are the pairDistanceNm term, and a move re-measures only the pairs with a pad of the
    // moved part. `gapsNm` (copied): one gap per part, none negative (the header comment's gaps), or empty
    // for none.
    explicit Scorer(const Board& board, std::span<const EdgeRule> edgeRules = {},
                    std::span<const PadPair> padPairs = {}, std::span<const core::Nm> gapsNm = {});

    Scorer(const Scorer&) = delete;
    Scorer& operator=(const Scorer&) = delete;
    Scorer(Scorer&&) = delete;
    Scorer& operator=(Scorer&&) = delete;
    ~Scorer() = default;

    // The memory the scorer holds (kept placement and overlap grid), in bytes.
    [[nodiscard]] std::size_t GetBytes() const noexcept;

    // The terms of the kept placement.
    [[nodiscard]] const ScoreTerms& GetTermsConst() const noexcept { return m_terms; }

    // How the terms change if `part` goes to `pose` on the side `isBottom` (a side change flips its pads and
    // courtyard). The kept placement doesn't change.
    [[nodiscard]] ScoreTerms MoveChange(PartIndex part, const SearchPose& pose, bool isBottom) noexcept;

    // As MoveChange, and the move is kept: the kept terms change by what it returns. If the last call was
    // MoveChange for the same part, pose and side, its work is reused (nothing changed in between).
    ScoreTerms ApplyMove(PartIndex part, const SearchPose& pose, bool isBottom) noexcept;

    // The terms of a whole placement: one pose and one side (1: bottom) per part. It becomes the kept
    // placement.
    ScoreTerms ScoreCandidate(std::span<const SearchPose> poses,
                              std::span<const std::uint8_t> sides) noexcept;

    // For the legaliser (D1-T6), allocating nothing:
    // - whether `part`, as kept, breaks nothing itself: no overlap and its gaps kept, on the board, inside
    // its
    //   areas, touching no keepout, its edge rule met;
    [[nodiscard]] bool IsPartLegal(PartIndex part) noexcept;
    // - MoveChange's answer, and whether the part would then be legal (it can't make another part illegal:
    //   each rule is the part's own, and an overlap is between the two);
    struct MovePreview
    {
        ScoreTerms change;
        bool isPartLegal = false;
    };
    [[nodiscard]] MovePreview PreviewMove(PartIndex part, const SearchPose& pose, bool isBottom) noexcept;
    // - the part's edge rule (null: it has none);
    [[nodiscard]] const EdgeRule* FindEdgeRulePtrConst(PartIndex part) const noexcept;
    // - `pose` moved along its edge to the place its rule gives (or, with none, the nearest place it
    //   fits), then straight across so the part's outer face lies on the board edge there (for a part with
    //   an edge rule; any other pose comes back as it is).
    [[nodiscard]] SearchPose SnapToEdge(PartIndex part, const SearchPose& pose, bool isBottom) const noexcept;

    // The edge rule `part` meets where the board places it (D1-T7: a job that keeps each connector on the
    // side the engineer chose): among the sides whose board edge straight out from it is within `withinNm`
    // of its outer face (or behind it), the one its face reaches furthest toward: most past its edge, or
    // else least inside it (a corner part 0.5 mm past the bottom and 0.1 mm inside the right gets the
    // bottom; ties in the order left, right, top, bottom). Then its place along that side, what sticks out
    // past the edge as the overhang, and its angle. Nothing if no side's edge is that near, or the board has
    // no outline.
    [[nodiscard]] std::optional<EdgeRule> EdgeRuleAsPlaced(PartIndex part, core::Nm withinNm) const noexcept;

    // L1-P2, for the placement's report, never for the search (it allocates its answer; ScoreExplain.cpp):
    // why `part`, as kept, is not legal. It makes the same tests as IsPartLegal (Meet and CountRules), so its
    // answer is empty exactly when IsPartLegal is true.
    struct PartBreaks
    {
        // The other parts it meets for real: courtyard on courtyard (on its side), a courtyard over a hole,
        // or a hole under a courtyard (either way, D1-T13b). Each once, ascending.
        std::vector<PartIndex> overlaps;
        // The other parts it meets only through the gaps (D1c-T4), and not for real. Each once, ascending.
        std::vector<PartIndex> gaps;
        bool isOutside = false; // its courtyard box is not wholly on the board
        std::vector<std::uint32_t>
            areas; // its placement areas it is not wholly inside (rule areas), ascending
        std::vector<std::uint32_t>
            keepouts;              // the rule areas forbidding footprints on its side it touches, ascending
        bool isEdgeMissed = false; // its edge rule is not met

        [[nodiscard]] bool IsEmpty() const noexcept
        {
            return overlaps.empty() && gaps.empty() && !isOutside && areas.empty() && keepouts.empty() &&
                   !isEdgeMissed;
        }
    };
    [[nodiscard]] PartBreaks ExplainPart(PartIndex part);

private:
    // One part's broken rules at one box: off the board (0 or 1), placement areas, keepouts, its edge rule
    // (the distance still to go, and 1 if not met).
    struct RuleCounts
    {
        std::int32_t outside = 0;
        std::int32_t areas = 0;
        std::int32_t keepouts = 0;
        std::int32_t edgeMisses = 0;
        std::int64_t edgeDistanceNm = 0;
    };
    // Where an edge-ruled part's box stands against its rule: how far past the edge its outer face is (> 0:
    // outside, < 0: inside), the distance still to go, and the box with the allowed overhang cut off.
    struct EdgeStand
    {
        std::int64_t pastNm = 0;
        std::int64_t distanceNm = 0;
        Box cut;
    };
    // A rule area that forbids footprints: which sides it applies to, and its box (to skip it fast).
    struct Keepout
    {
        std::uint32_t area = 0; // index into the design's rule areas
        bool isOnTop = false;
        bool isOnBottom = false;
        Box box;
    };
    // A move worked out but not kept: what it was (the pose's angle folded), the change, and the part's new
    // box and rule counts.
    struct Move
    {
        PartIndex part;
        SearchPose pose;
        bool isBottom = false;
        ScoreTerms change;
        Box box;
        RuleCounts counts;
        std::int64_t overlapPairsAfter = 0; // the parts and holes it would meet
    };

    // Each part's holes (D1-T13b), listed once from the board. A hole inside its part's courtyard
    // (k_holeInsideMarginNm) is found through its part. A hole outside it is an outer hole, a grid item of
    // its own: cm5's module has mounting holes 17 mm outside its courtyard, and its box joined with them
    // would cover about 560 grid cells.
    struct HoleLists
    {
        std::vector<std::uint32_t> first;      // each part's holes, as compressed lists into the board's
        std::vector<std::uint8_t> isOuter;     // per hole, 1 if it is an outer hole
        std::vector<std::uint8_t> hasInner;    // per part, 1 if it has an inner hole
        std::vector<std::uint32_t> outerFirst; // each part's outer holes' grid items, as compressed lists
        std::size_t most = 0;                  // the most holes one part has
    };

    Scorer(const Board& board, std::span<const EdgeRule> edgeRules, std::span<const PadPair> padPairs,
           std::span<const core::Nm> gapsNm, core::Nm cellNm);

    [[nodiscard]] static HoleLists ListHoles(const Board& board);
    // The grid items' boxes in their parts' frames: every part's courtyard, then every outer hole.
    [[nodiscard]] static std::vector<Box> LibItems(const Board& board, const HoleLists& holes);

    [[nodiscard]] std::size_t AreaTestBytes() const noexcept;
    void IndexPadPairs(); // m_pairFirst and m_partPairs, from m_padPairs (in the constructor)
    void KeepGaps(std::span<const core::Nm> gapsNm); // m_halfGapsNm and m_maxHalfGapNm (in the constructor)

    [[nodiscard]] Box CourtyardAt(PartIndex part, const SearchPose& pose, bool isBottom) const noexcept;
    // Where the part's holes would be at `pose` on the side `isBottom`, as CourtyardAt puts a courtyard,
    // worked out into m_movedHoles (valid until the next call; m_movedHolesOf says whose they are).
    [[nodiscard]] std::span<const Box> HolesAt(PartIndex part, const SearchPose& pose,
                                               bool isBottom) noexcept;
    // The part's holes in the kept placement.
    [[nodiscard]] std::span<const Box> KeptHoles(PartIndex part) const noexcept;
    // Keeps `holes` (all the part's holes, in order) in m_holeBoxes, and its outer holes in their grid items.
    void KeepHoles(PartIndex part, std::span<const Box> holes) noexcept;
    // What `part` meets with courtyard box `box` on the side `isBottom` and its holes at `holes`: the
    // courtyards on its side (overlap or touch), and (D1-T13b) the holes of other parts its box is over and
    // the courtyards its holes are under, one per (courtyard, hole), the area added: across sides, and on its
    // side for outer holes. One grid query for the box, one more per outer hole of its own. No allocation.
    [[nodiscard]] OverlapResult Meet(PartIndex part, const Box& box, bool isBottom,
                                     std::span<const Box> holes) noexcept;
    // Meet across sides with `other`, a part on the other side that has inner holes, or `part` has: other's
    // inner holes under `box`, and the part's inner holes (`holes`) under other's courtyard.
    void MeetInnerHoles(OverlapResult& result, PartIndex part, const Box& box, std::span<const Box> holes,
                        std::uint32_t other) const noexcept;
    // Meet's last step: each outer hole of `part` (at `holes`) under the other parts' courtyards, on both
    // sides, a query each.
    void MeetOuterHoles(OverlapResult& result, PartIndex part, std::span<const Box> holes) noexcept;
    // ExplainPart's half for Meet (ScoreExplain.cpp), as Meet makes its tests: the other parts `part` meets
    // as kept, into `breaks`' overlaps and gaps (unsorted, with repeats), and how many meetings Meet would
    // count.
    [[nodiscard]] std::int64_t ListMeetings(PartIndex part, PartBreaks& breaks);
    // - for one item its courtyard's grid query finds (Meet's visit);
    [[nodiscard]] std::int64_t ListMeetingWith(PartIndex part, std::uint32_t item, PartBreaks& breaks) const;
    // - across sides, the inner holes of `part` and of `other` (MeetInnerHoles);
    [[nodiscard]] std::int64_t ListInnerHoleMeetings(PartIndex part, std::uint32_t other,
                                                     PartBreaks& breaks) const;
    // - its own outer holes under the other parts' courtyards (MeetOuterHoles).
    [[nodiscard]] std::int64_t ListOuterHoleMeetings(PartIndex part, PartBreaks& breaks);
    // The part that owns grid item `item` (an outer hole, at least PartCount()).
    [[nodiscard]] PartIndex OwnerOfOuterHole(std::uint32_t item) const noexcept;
    [[nodiscard]] RuleCounts CountRules(PartIndex part, const Box& box, bool isBottom) const noexcept;
    // ExplainPart's half for CountRules (in Score.cpp, beside it, with the same tests): the placement areas
    // and keepouts `part` breaks as kept, into `breaks`.
    void ListRuleAreas(PartIndex part, PartBreaks& breaks) const;
    [[nodiscard]] EdgeStand StandOf(const EdgeRule& rule, const Box& box) const noexcept;
    // `pose` with its angle folded already.
    [[nodiscard]] Move WorkOut(PartIndex part, const SearchPose& pose, bool isBottom) noexcept;
    void PlacePads(PartIndex part, const SearchPose& pose, bool isBottom) noexcept;
    // Where `pad` of `part` would be at `pose` (flipped if `isFlipped`), as PlacePads puts it.
    [[nodiscard]] Point PadAt(PadIndex pad, const SearchPose& pose, bool isFlipped) const noexcept;
    // How the pad pairs' total length changes if `part` goes to `pose` (only its own pairs). Allocates
    // nothing.
    [[nodiscard]] std::int64_t PairChange(PartIndex part, const SearchPose& pose,
                                          bool isBottom) const noexcept;

    const Board* m_board;      // never null (set from a reference)
    std::vector<Point> m_pads; // every pad of the kept placement
    HoleLists m_holes;
    std::vector<Box> m_holeBoxes;  // every hole's box in board axes, on its part's side
    std::vector<Box> m_movedHoles; // a moved part's holes at its new pose (room for the part with the most)
    PartIndex m_movedHolesOf{};    // whose holes m_movedHoles holds
    // Every grid item's box in board axes: each part's courtyard, then each outer hole (on either side).
    std::vector<Box> m_boxes;
    std::vector<std::uint8_t> m_sides;  // per part, 1 if on the bottom
    std::vector<core::Nm> m_halfGapsNm; // per part, half its gap (rounded down; all 0 with no gaps)
    core::Nm m_maxHalfGapNm{0};         // the largest of them: how far a grid query must look past a box
    std::vector<RuleCounts> m_counts;   // every part's broken rules
    OverlapGrid m_grid;
    OutlineTest m_outline;
    // Each part's placement areas (indices into the design's rule areas), as compressed lists.
    std::vector<std::uint32_t> m_areaFirst;
    std::vector<std::uint32_t> m_areas;
    // By rule area: the fast test for a placement area with one outline (the same answer as Regions.hpp's
    // IsBoxInside for it); none for the others, which take the exact test.
    std::vector<std::optional<OutlineTest>> m_areaTests;
    std::vector<Keepout> m_keepouts;
    std::vector<EdgeRule> m_edgeRules;
    std::vector<std::int32_t> m_edgeRuleOf; // by part: index into m_edgeRules, or -1
    std::vector<PadPair> m_padPairs;
    // Each part's pad pairs (indices into m_padPairs), as compressed lists: a pair once per part it touches.
    std::vector<std::uint32_t> m_pairFirst;
    std::vector<std::uint32_t> m_partPairs;
    ScoreTerms m_terms;
    Move m_lastMove;            // the last MoveChange's work
    bool m_hasLastMove = false; // and it still holds (no move kept or placement scored since)
};

} // namespace perfboard::model
