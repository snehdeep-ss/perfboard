// model Score (M4-T9, D1-T4, D1-T6, D1-T10, D1-T13b, D1c-T4) on random boards: the one-part change equals
// "whole after minus whole before", 10,000 accepted moves keep the terms equal to a full rescore (also with
// gaps between parts), the overlap (holes across sides too, gaps too) equals checking every pair by hand, and
// the score loops allocate nothing, with and without gaps (a counting operator new for this test program).

#include "ScoreTestBoards.hpp"
#include "perfboard/model/Overlap.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/model/Regions.hpp"
#include "perfboard/model/Score.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>
#include <new>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {

// Allocations made while counting is on (the whole test program's operator new is replaced below).
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the counter the hook needs
std::atomic<std::int64_t> g_allocations{0};
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<bool> g_isCounting{false};

} // namespace

// NOLINTBEGIN(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory,misc-new-delete-overloads): a
// counting allocator for this test only
void* operator new(const std::size_t size)
{
    if (g_isCounting) {
        ++g_allocations;
    }
    if (void* memory = std::malloc(size == 0 ? 1 : size)) {
        return memory;
    }
    throw std::bad_alloc();
}

// Not inlined: GCC would then pair std::free with its own operator new and warn (-Wmismatched-new-delete).
[[gnu::noinline]] void operator delete(void* memory) noexcept
{
    std::free(memory);
}

[[gnu::noinline]] void operator delete(void* memory, std::size_t /* size */) noexcept
{
    std::free(memory);
}
// NOLINTEND(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory,misc-new-delete-overloads)

namespace {

using perfboard::core::Ddeg;
using perfboard::core::k_nmPerMm;
using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::model::test;

// Random parts on a board: 40 parts with courtyards (some estimated), 1-6 pads each on 10 nets, anywhere in
// 60 x 40 mm. Every fourth part is a through-hole part: each of its pads has a hole (D1-T13b).
void AddRandomParts(BoardBuilder& builder, std::mt19937_64& rng)
{
    const auto mm = [&rng](const std::uint64_t range) {
        return static_cast<double>(rng() % (range * 1000)) / 1000.0;
    };
    constexpr std::array<double, 5> k_angles{0.0, 90.0, 180.0, -90.0, 33.3};
    for (int i = 0; i < 40; ++i) {
        const double w = 0.5 + mm(6);
        const double h = 0.5 + mm(6);
        std::optional<Box> courtyard;
        if (rng() % 4 != 0) {
            courtyard = MmBox(-w / 2, -h / 2 - 0.3, w / 2, h / 2);
        }
        const PartIndex part =
            builder.AddPart({"p" + std::to_string(100 + i),
                             "R" + std::to_string(i),
                             {Mm(mm(60), mm(40)), k_angles.at(rng() % k_angles.size()), 1.0, 1.0},
                             rng() % 3 == 0,
                             false,
                             courtyard,
                             false,
                             Nm(0)});
        for (std::uint64_t k = 0; k < 1 + rng() % 6; ++k) {
            const Point at = Mm(mm(4) - 2, mm(4) - 2);
            PadInput pad{
                part, at, NetIndex{static_cast<std::uint32_t>(rng() % 10)},
                Box{{at.x - Nm(200'000), at.y - Nm(100'000)}, {at.x + Nm(200'000), at.y + Nm(100'000)}}};
            if (i % 4 == 0) {
                pad.libHole =
                    Box{{at.x - Nm(400'000), at.y - Nm(400'000)}, {at.x + Nm(400'000), at.y + Nm(400'000)}};
            }
            builder.AddPad(pad);
        }
    }
}

std::vector<std::string> TenNets()
{
    return {"N0", "N1", "N2", "N3", "N4", "N5", "N6", "N7", "N8", "N9"};
}

// Random parts on a 60 x 40 mm outline box.
Board RandomBoard(std::mt19937_64& rng)
{
    BoardBuilder builder(TenNets());
    builder.SetOutlineBox(MmBox(0, 0, 60, 40));
    AddRandomParts(builder, rng);
    return builder.Build();
}

// Random parts on a 60 x 40 mm board with a notch, an angled cut and a hole; the first 10 parts in a
// placement area (x 0..30, y 0..20), the next 5 in one of two outlines (the exact test's path), a keepout on
// F.Cu and one on B.Cu.
Board RuledBoard(std::mt19937_64& rng)
{
    BoardBuilder builder(TenNets());
    builder.SetOutline({{Mm(0, 0), Mm(20, 0), Mm(20, 10), Mm(30, 10), Mm(30, 0), Mm(50, 0), Mm(60, 10),
                         Mm(60, 40), Mm(0, 40)},
                        MmRing(40, 20, 50, 30)});
    AddRandomParts(builder, rng);
    RuleArea place = MmArea("P", MmRing(0, 0, 30, 20), {"F.Cu", "B.Cu"});
    place.isPlacementArea = true;
    place.parts = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    builder.AddRuleArea(place);
    RuleArea split = MmArea("Q", MmRing(35, 0, 60, 18), {"F.Cu", "B.Cu"});
    split.outlines.push_back(MmRing(0, 22, 25, 40));
    split.box = MmBox(0, 0, 60, 40);
    split.isPlacementArea = true;
    split.parts = {10, 11, 12, 13, 14};
    builder.AddRuleArea(split);
    RuleArea top = MmArea("KT", MmRing(5, 25, 20, 35), {"F.Cu"});
    top.noFootprints = true;
    builder.AddRuleArea(top);
    RuleArea bottom = MmArea("KB", MmRing(25, 25, 40, 38), {"B.Cu"});
    bottom.noFootprints = true;
    builder.AddRuleArea(bottom);
    return builder.Build();
}

struct Placement
{
    std::vector<SearchPose> poses;
    std::vector<std::uint8_t> sides;
};

Placement AsPlaced(const Board& board)
{
    Placement placement;
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        placement.poses.push_back(board.GetPose({p}));
        placement.sides.push_back(board.IsBottom({p}) ? 1 : 0);
    }
    return placement;
}

// The hole is inside its part's courtyard, as the score decides it (k_holeInsideMarginNm).
bool IsHoleInside(const Board& board, const std::uint32_t part, const HoleIndex hole)
{
    const Box c = board.GetLibCourtyard({part});
    const Box h = board.GetHoleLibBox(hole);
    const Nm margin = k_holeInsideMarginNm;
    return h.min.x >= c.min.x + margin && h.min.y >= c.min.y + margin && h.max.x <= c.max.x - margin &&
           h.max.y <= c.max.y - margin;
}

// A box in a part's own frame, where a placement puts it (mirrored if the part was flipped).
Box PlacedBox(const Board& board, const Placement& placement, const std::uint32_t p, Box lib)
{
    if ((placement.sides[p] != 0) != board.IsBottom({p})) { // flipped: mirror the box (y negated)
        lib = {{lib.min.x, -lib.max.y}, {lib.max.x, -lib.min.y}};
    }
    return BoxAt(lib, {placement.poses[p].anchor, NormalizeDdeg(placement.poses[p].angle)});
}

// Every part's courtyard box in a placement.
std::vector<Box> BoxesOf(const Board& board, const Placement& placement)
{
    std::vector<Box> boxes;
    boxes.reserve(board.PartCount());
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        boxes.push_back(PlacedBox(board, placement, p, board.GetLibCourtyard({p})));
    }
    return boxes;
}

// The overlap of a placement (area and meeting pairs, MeetingOf) by checking every pair (no grid): same-side
// courtyards, each pair once, and every courtyard over another part's hole (D1-T13b): on the other side, or
// on its own side if the hole is not inside its part's courtyard.
// `box` grown by `by` on every side.
Box Grown(const Box& box, const Nm by)
{
    return {{box.min.x - by, box.min.y - by}, {box.max.x + by, box.max.y + by}};
}

// Two courtyards on one side, each grown by its half gap, added to `total` (gapParts: met only so).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): each courtyard, then its half gap
void AddCourtyards(OverlapResult& total, const Box& a, const Nm halfA, const Box& b, const Nm halfB)
{
    const OverlapResult meeting = MeetingOf(Grown(a, halfA), Grown(b, halfB));
    total.areaNm2 += meeting.areaNm2;
    total.parts += meeting.parts;
    total.gapParts += meeting.parts != 0 && MeetingOf(a, b).parts == 0 ? 1 : 0;
}

// Every pair checked by hand: courtyards on one side (each grown by half its part's gap, rounded down, if
// `gaps` has one per part; gapParts counts the pairs that meet only so), and every courtyard over another
// part's hole as the score's header says.
OverlapResult AllPairsOverlap(const Board& board, const Placement& placement,
                              const std::vector<Nm>& gaps = {})
{
    const std::vector<Box> boxes = BoxesOf(board, placement);
    OverlapResult total;
    const auto add = [&total](const Box& a, const Box& b) {
        const OverlapResult meeting = MeetingOf(a, b);
        total.areaNm2 += meeting.areaNm2;
        total.parts += meeting.parts;
    };
    const auto half = [&gaps](const std::uint32_t p) {
        return gaps.empty() ? Nm(0) : Nm(gaps[p].GetValue() / 2);
    };
    for (std::uint32_t p = 0; p < boxes.size(); ++p) {
        for (std::uint32_t q = p + 1; q < boxes.size(); ++q) {
            if (placement.sides[p] == placement.sides[q]) {
                AddCourtyards(total, boxes[p], half(p), boxes[q], half(q));
            }
        }
        for (std::uint32_t q = 0; q < boxes.size(); ++q) {
            if (q == p) {
                continue;
            }
            for (std::uint32_t h = 0; h < board.GetHoleCount({q}); ++h) {
                const HoleIndex hole{board.GetFirstHole({q}).value + h};
                if (placement.sides[p] != placement.sides[q] || !IsHoleInside(board, q, hole)) {
                    add(boxes[p], PlacedBox(board, placement, q, board.GetHoleLibBox(hole)));
                }
            }
        }
    }
    return total;
}

TEST(ScorePropertyTest, TheOnePartChangeIsTheWholeAfterMinusTheWholeBefore)
{
    std::mt19937_64 rng(5); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    const Board board = RandomBoard(rng);
    // Both ways the score finds a hole (D1-T13b) are used: holes inside their part's courtyard box (found
    // through the part) and holes outside it (grid items of their own).
    std::array<int, 2> holeKinds{0, 0};
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        for (std::uint32_t h = 0; h < board.GetHoleCount({p}); ++h) {
            ++holeKinds.at(IsHoleInside(board, p, {board.GetFirstHole({p}).value + h}) ? 0 : 1);
        }
    }
    ASSERT_GT(holeKinds[0], 0);
    ASSERT_GT(holeKinds[1], 0);
    Scorer scorer(board);
    Placement placement = AsPlaced(board);
    constexpr std::array<std::int32_t, 6> k_angles{0, 900, 1800, -900, 333, -1234};
    for (int i = 0; i < 300; ++i) {
        const auto part = static_cast<std::uint32_t>(rng() % board.PartCount());
        const SearchPose pose{Mm(static_cast<double>(rng() % 70'000) / 1000.0 - 5,
                                 static_cast<double>(rng() % 50'000) / 1000.0 - 5),
                              Ddeg(k_angles.at(rng() % k_angles.size()))};
        const bool isBottom = rng() % 3 == 0;
        const ScoreTerms before = scorer.GetTermsConst();
        const ScoreTerms change = scorer.MoveChange({part}, pose, isBottom);
        const OverlapResult overlapBefore = AllPairsOverlap(board, placement);
        placement.poses[part] = pose;
        placement.sides[part] = isBottom ? 1 : 0;
        const ScoreTerms after = scorer.ScoreCandidate(placement.poses, placement.sides); // keep the move
        EXPECT_EQ(change, Minus(after, before)) << "move " << i;
        // And without the grid: checking every pair gives the same change.
        const OverlapResult overlapAfter = AllPairsOverlap(board, placement);
        EXPECT_EQ(change.overlapNm2, overlapAfter.areaNm2 - overlapBefore.areaNm2) << "move " << i;
        EXPECT_EQ(change.overlapPairs, overlapAfter.parts - overlapBefore.parts) << "move " << i;
    }
}

// A move as the search makes them: mostly a shift of up to 2 mm, sometimes a jump anywhere (off the board
// too), a turn (by 90° or to an odd angle) or a flip.
void RandomMove(std::mt19937_64& rng, SearchPose& pose, std::uint8_t& side)
{
    const auto mm = [&rng](const double low, const double high) {
        return low + (high - low) * static_cast<double>(rng() % 100'001) / 100'000.0;
    };
    if (rng() % 8 == 0) {
        pose.anchor = Mm(mm(-5, 65), mm(-5, 45));
    } else {
        pose.anchor = {pose.anchor.x + Mm(mm(-2, 2), 0).x, pose.anchor.y + Mm(0, mm(-2, 2)).y};
    }
    if (rng() % 4 == 0) {
        pose.angle =
            rng() % 2 == 0 ? pose.angle + Ddeg(900) : Ddeg(static_cast<std::int32_t>(rng() % 3600) - 1799);
    }
    if (rng() % 10 == 0) {
        side = side != 0 ? 0 : 1;
    }
}

// The terms a placement breaks, each part tested alone with the exact tests (no grid, no fast outline test).
ScoreTerms RulesByHand(const Board& board, const Placement& placement)
{
    const std::vector<Box> boxes = BoxesOf(board, placement);
    ScoreTerms terms;
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        terms.partsOutside += IsBoxInsideRings(board.GetOutlineRings(), boxes[p]) ? 0 : 1;
    }
    for (const RuleArea& area : board.GetDesignConst().ruleAreas) {
        for (const std::uint32_t p : area.isPlacementArea ? area.parts : std::vector<std::uint32_t>{}) {
            terms.areaViolations += IsBoxInside(area, boxes[p]) ? 0 : 1;
        }
        for (std::uint32_t p = 0; p < board.PartCount() && area.noFootprints; ++p) {
            const std::string side = placement.sides[p] != 0 ? "B.Cu" : "F.Cu";
            const bool isOnSide = std::ranges::find(area.layers, side) != area.layers.end();
            terms.keepoutViolations += isOnSide && Touches(area, boxes[p]) ? 1 : 0;
        }
    }
    return terms;
}

// Edge rules for three of RuledBoard's random parts: one at a place along the bottom with an overhang, one
// anywhere on the left, one anywhere on the top (where the notch and the angled cut are).
std::vector<EdgeRule> RandomBoardEdgeRules()
{
    return {{PartIndex{15}, BoardEdge::k_Bottom, 0.3, Nm(500'000), std::nullopt},
            {PartIndex{16}, BoardEdge::k_Left, std::nullopt, Nm(0), std::nullopt},
            {PartIndex{17}, BoardEdge::k_Top, std::nullopt, Nm(0), std::nullopt}};
}

// Pad pairs on RuledBoard: the first pad of parts 0-9 with the first pad of parts 10-19; parts 21-24 each
// with part 25's first pad (an IC with four capacitors); last, two pads of the first part from 26 on that has
// two (a pair inside one part hardly changes length: by the rounding after a turn).
std::vector<PadPair> RandomBoardPadPairs(const Board& board)
{
    std::vector<PadPair> pairs;
    for (std::uint32_t p = 0; p < 10; ++p) {
        pairs.push_back({board.GetFirstPad({p}), board.GetFirstPad({p + 10})});
    }
    for (std::uint32_t cap = 21; cap < 25; ++cap) {
        pairs.push_back({board.GetFirstPad({cap}), board.GetFirstPad({25})});
    }
    for (std::uint32_t p = 26; p < board.PartCount(); ++p) {
        if (board.GetPadCount({p}) >= 2) {
            const PadIndex first = board.GetFirstPad({p});
            pairs.push_back({first, {first.value + 1}});
            break;
        }
    }
    return pairs;
}

TEST(ScorePropertyTest, AfterTenThousandAcceptedMovesTheKeptTermsEqualAFullRescore)
{
    std::mt19937_64 rng(7); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    const Board board = RuledBoard(rng);
    const std::vector<EdgeRule> edgeRules = RandomBoardEdgeRules();
    const std::vector<PadPair> pairs = RandomBoardPadPairs(board);
    ASSERT_EQ(board.GetPart(pairs.back().a), board.GetPart(pairs.back().b)); // the pair inside one part
    Scorer scorer(board, edgeRules, pairs);
    Scorer full(board, edgeRules, pairs); // rescores whole placements
    Placement placement = AsPlaced(board);
    std::set<std::int64_t> outside;
    std::set<std::int64_t> areas;
    std::set<std::int64_t> keepouts;
    std::set<std::int64_t> pairLengths;
    for (int i = 0; i < 10'000; ++i) {
        const auto part = static_cast<std::uint32_t>(rng() % board.PartCount());
        RandomMove(rng, placement.poses[part], placement.sides[part]);
        const bool isBottom = placement.sides[part] != 0;
        const ScoreTerms preview = scorer.MoveChange({part}, placement.poses[part], isBottom);
        if (i % 3 == 1) { // another try in between: ApplyMove must work the move out again
            static_cast<void>(scorer.MoveChange({(part + 1) % static_cast<std::uint32_t>(board.PartCount())},
                                                placement.poses[part], !isBottom));
        }
        ASSERT_EQ(scorer.ApplyMove({part}, placement.poses[part], isBottom), preview) << "move " << i;
        if ((i + 1) % 100 == 0) {
            const ScoreTerms& kept = scorer.GetTermsConst();
            ASSERT_EQ(kept, full.ScoreCandidate(placement.poses, placement.sides)) << "after move " << i;
            const ScoreTerms rules = RulesByHand(board, placement);
            ASSERT_EQ(kept.partsOutside, rules.partsOutside) << "after move " << i;
            ASSERT_EQ(kept.areaViolations, rules.areaViolations) << "after move " << i;
            ASSERT_EQ(kept.keepoutViolations, rules.keepoutViolations) << "after move " << i;
            const OverlapResult overlap = AllPairsOverlap(board, placement);
            ASSERT_EQ(kept.overlapNm2, overlap.areaNm2) << "after move " << i;
            ASSERT_EQ(kept.overlapPairs, overlap.parts) << "after move " << i;
            outside.insert(kept.partsOutside);
            areas.insert(kept.areaViolations);
            keepouts.insert(kept.keepoutViolations);
            pairLengths.insert(kept.pairDistanceNm);
        }
    }
    EXPECT_GT(pairLengths.size(), 50U); // the pad-pair term too
    EXPECT_GT(outside.size(), 2U);      // every rule term kept changing on the way
    EXPECT_GT(areas.size(), 2U);
    EXPECT_GT(keepouts.size(), 2U);
}

// D1c-T4: random gaps, 0 to 1.5 mm in steps of 0.25 mm (every fourth part none).
std::vector<Nm> RandomGaps(std::mt19937_64& rng, const Board& board)
{
    std::vector<Nm> gaps;
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        gaps.emplace_back(p % 4 == 0 ? 0 : static_cast<std::int64_t>(rng() % 7) * 250'000);
    }
    return gaps;
}

TEST(ScorePropertyTest, WithGapsTheKeptTermsEqualAFullRescoreAndAHandCount)
{
    std::mt19937_64 rng(8); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    const Board board = RuledBoard(rng);
    const std::vector<EdgeRule> edgeRules = RandomBoardEdgeRules();
    const std::vector<PadPair> pairs = RandomBoardPadPairs(board);
    const std::vector<Nm> gaps = RandomGaps(rng, board);
    Scorer scorer(board, edgeRules, pairs, gaps);
    Scorer full(board, edgeRules, pairs, gaps);
    Placement placement = AsPlaced(board);
    std::set<std::int64_t> gapPairs;
    for (int i = 0; i < 10'000; ++i) {
        const auto part = static_cast<std::uint32_t>(rng() % board.PartCount());
        RandomMove(rng, placement.poses[part], placement.sides[part]);
        const bool isBottom = placement.sides[part] != 0;
        const ScoreTerms preview = scorer.MoveChange({part}, placement.poses[part], isBottom);
        ASSERT_EQ(scorer.ApplyMove({part}, placement.poses[part], isBottom), preview) << "move " << i;
        if ((i + 1) % 100 == 0) {
            const ScoreTerms& kept = scorer.GetTermsConst();
            ASSERT_EQ(kept, full.ScoreCandidate(placement.poses, placement.sides)) << "after move " << i;
            const OverlapResult overlap = AllPairsOverlap(board, placement, gaps);
            ASSERT_EQ(kept.overlapNm2, overlap.areaNm2) << "after move " << i;
            ASSERT_EQ(kept.overlapPairs, overlap.parts) << "after move " << i;
            ASSERT_EQ(kept.gapPairs, overlap.gapParts) << "after move " << i;
            gapPairs.insert(kept.gapPairs);
        }
    }
    EXPECT_GT(gapPairs.size(), 2U); // the gaps were met and cleared on the way
}

// The score's loops (MoveChange, ApplyMove, ScoreCandidate, the legaliser's questions) on `scorer` count no
// allocation.
void ExpectNoAllocations(const Board& board, Scorer& scorer, std::mt19937_64& rng)
{
    const Placement placement = AsPlaced(board);
    std::vector<SearchPose> moves;
    moves.reserve(10'000);
    for (int i = 0; i < 10'000; ++i) {
        moves.push_back(
            {Mm(static_cast<double>(rng() % 60'000) / 1000.0, static_cast<double>(rng() % 40'000) / 1000.0),
             Ddeg(static_cast<std::int32_t>(rng() % 3600) - 1799)});
    }
    std::int64_t sink = 0;
    g_allocations = 0;
    g_isCounting = true;
    std::vector<SearchPose> probe(moves.begin(), moves.begin() + 3); // the counter itself works
    g_isCounting = false;
    ASSERT_EQ(g_allocations.load(), 1);
    sink += probe.back().angle.GetValue();
    g_allocations = 0;
    g_isCounting = true;
    for (std::uint32_t i = 0; i < moves.size(); ++i) {
        sink += scorer.MoveChange({i % static_cast<std::uint32_t>(board.PartCount())}, moves[i], i % 2 == 0)
                    .hpwlNm;
    }
    for (std::uint32_t i = 0; i < moves.size(); ++i) { // accepted: more than the grid's moved list holds
        sink += scorer.ApplyMove({i % static_cast<std::uint32_t>(board.PartCount())}, moves[i], i % 3 == 0)
                    .overlapNm2;
    }
    for (int i = 0; i < 100; ++i) {
        sink += scorer.ScoreCandidate(placement.poses, placement.sides).overlapNm2;
    }
    for (std::uint32_t i = 0; i < moves.size(); ++i) { // the legaliser's questions
        const PartIndex part{i % static_cast<std::uint32_t>(board.PartCount())};
        const SearchPose snapped = scorer.SnapToEdge(part, moves[i], false);
        sink += scorer.PreviewMove(part, snapped, false).change.edgeDistanceNm;
        sink += scorer.IsPartLegal(part) ? 1 : 0;
    }
    g_isCounting = false;
    EXPECT_EQ(g_allocations.load(), 0);
    EXPECT_NE(sink, 0);
}

TEST(ScorePropertyTest, TheScoreLoopsAllocateNothing)
{
    for (const bool hasGaps : {false, true}) {
        SCOPED_TRACE(hasGaps ? "with gaps" : "without gaps");
        std::mt19937_64 rng(6); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
        const Board board = RuledBoard(rng);
        const std::vector<EdgeRule> rules = RandomBoardEdgeRules();
        const std::vector<Nm> gaps = hasGaps ? RandomGaps(rng, board) : std::vector<Nm>{};
        Scorer scorer(board, rules, RandomBoardPadPairs(board), gaps);
        ExpectNoAllocations(board, scorer, rng);
    }
}

} // namespace
