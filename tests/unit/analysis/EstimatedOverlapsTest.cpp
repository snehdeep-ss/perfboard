// analysis EstimatedOverlaps (M5-T8b), on hand-made boards: two parts with no courtyard put on each other
// give one overlap; parts apart, parts that only touch, parts on two sides and two KiCad courtyards give
// none; a scope keeps only its own pairs. M5-T13 (B600): a part with no courtyard that is no pad or one
// plated through pad takes no part in an overlap; a one-SMD-pad part and a bare hole still do.

#include "perfboard/analysis/EstimatedOverlaps.hpp"

#include "perfboard/model/BoardBuilder.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace perfboard;

model::Point Mm(const double x, const double y)
{
    return {core::Nm(static_cast<std::int64_t>(x * 1e6)), core::Nm(static_cast<std::int64_t>(y * 1e6))};
}

// What a part's pads are: two surface pads (the default), none, one surface pad, one plated through pad (a
// via made a footprint), one bare hole (NPTH).
enum class Pads : std::uint8_t { k_TwoSmd, k_None, k_OneSmd, k_OnePlatedHole, k_OneBareHole };

// A part at (x, y) mm; each pad of copper 2 x 2 mm at its anchor (a hole pad also a hole there). With
// `hasCourtyard`, KiCad's courtyard 2 x 2 mm round the anchor; else none, so the model estimates one: the
// pads' copper plus the margin (0.25 mm a side), 2.5 x 2.5 mm (with no pad, the margin round the anchor).
void AddPart(model::BoardBuilder& builder, const std::string& refdes, const double x, const double y,
             const bool hasCourtyard, const bool isBottom = false, const Pads pads = Pads::k_TwoSmd)
{
    model::PartInput part;
    part.id = refdes;
    part.refdes = refdes;
    part.pose = {Mm(x, y), 0.0, 1.0, 1.0};
    part.isBottom = isBottom;
    part.courtyard =
        hasCourtyard ? std::optional<model::Box>(model::Box{Mm(-1, -1), Mm(1, 1)}) : std::nullopt;
    const model::PartIndex index = builder.AddPart(part);
    int count = 1;
    if (pads == Pads::k_TwoSmd) {
        count = 2;
    } else if (pads == Pads::k_None) {
        count = 0;
    }
    for (int number = 1; number <= count; ++number) {
        model::PadInput pad{index, Mm(0, 0), std::nullopt, model::Box{Mm(-1, -1), Mm(1, 1)}};
        pad.number = std::to_string(number);
        if (pads == Pads::k_OnePlatedHole || pads == Pads::k_OneBareHole) {
            pad.libHole = model::Box{Mm(-0.5, -0.5), Mm(0.5, 0.5)};
            pad.isPlatedHole = pads == Pads::k_OnePlatedHole;
        }
        static_cast<void>(builder.AddPad(pad));
    }
}

model::Board MakeBoard(const std::vector<std::tuple<std::string, double, bool, bool>>& parts)
{
    model::BoardBuilder builder({"N"});
    for (const auto& [refdes, x, hasCourtyard, isBottom] : parts) {
        AddPart(builder, refdes, x, 0.0, hasCourtyard, isBottom);
    }
    return builder.Build();
}

TEST(EstimatedOverlapsTest, TwoPartsWithNoCourtyardOnEachOtherGiveOneOverlap)
{
    const model::Board board = MakeBoard({{"R1", 10.0, false, false}, {"R2", 11.0, false, false}});
    ASSERT_TRUE(board.IsCourtyardEstimated(model::PartIndex{0}));
    const std::vector<analysis::EstimatedOverlap> overlaps = analysis::FindEstimatedOverlaps(board);
    ASSERT_EQ(overlaps.size(), 1U);
    EXPECT_EQ(overlaps[0].first, model::PartIndex{0});
    EXPECT_EQ(overlaps[0].second, model::PartIndex{1});
    // Estimated boxes 8.75..11.25 and 9.75..12.25 mm wide, -1.25..1.25 high: 1.5 x 2.5 mm shared.
    EXPECT_EQ(overlaps[0].shared, (model::Box{Mm(9.75, -1.25), Mm(11.25, 1.25)}));
    EXPECT_EQ(overlaps[0].areaNm2, 1'500'000LL * 2'500'000LL);
}

TEST(EstimatedOverlapsTest, OneEstimatedCourtyardIsEnoughButTwoOfKicadsAreKicadsToJudge)
{
    const model::Board mixed = MakeBoard({{"R1", 10.0, true, false}, {"R2", 11.0, false, false}});
    EXPECT_EQ(analysis::FindEstimatedOverlaps(mixed).size(), 1U);
    const model::Board kicads = MakeBoard({{"R1", 10.0, true, false}, {"R2", 11.0, true, false}});
    EXPECT_TRUE(analysis::FindEstimatedOverlaps(kicads).empty());
}

TEST(EstimatedOverlapsTest, PartsApartTouchingOrOnTwoSidesGiveNone)
{
    // 2.5 mm apart: the estimated boxes touch, sharing no area.
    EXPECT_TRUE(
        analysis::FindEstimatedOverlaps(MakeBoard({{"R1", 10.0, false, false}, {"R2", 12.5, false, false}}))
            .empty());
    EXPECT_TRUE(
        analysis::FindEstimatedOverlaps(MakeBoard({{"R1", 10.0, false, false}, {"R2", 20.0, false, false}}))
            .empty());
    EXPECT_TRUE(
        analysis::FindEstimatedOverlaps(MakeBoard({{"R1", 10.0, false, false}, {"R2", 10.0, false, true}}))
            .empty());
}

TEST(EstimatedOverlapsTest, AScopeKeepsOnlyItsOwnPairsEachOnce)
{
    // R1 on R2, and R3 on R4 far away.
    const model::Board board = MakeBoard({{"R1", 10.0, false, false},
                                          {"R2", 11.0, false, false},
                                          {"R3", 30.0, false, false},
                                          {"R4", 31.0, true, false}});
    EXPECT_EQ(analysis::FindEstimatedOverlaps(board).size(), 2U);
    const std::vector<model::PartIndex> scope{model::PartIndex{3}};
    const std::vector<analysis::EstimatedOverlap> scoped = analysis::FindEstimatedOverlaps(board, scope);
    ASSERT_EQ(scoped.size(), 1U);
    EXPECT_EQ(scoped[0].first, model::PartIndex{2});
    EXPECT_EQ(scoped[0].second, model::PartIndex{3});
    const std::vector<model::PartIndex> both{model::PartIndex{0}, model::PartIndex{1}};
    EXPECT_EQ(analysis::FindEstimatedOverlaps(board, both).size(), 1U); // the pair once, not twice
}

// B600's rule, one side: a part with no courtyard of its own that is no pad at all (a logo) or one plated
// through pad (a via made a footprint) takes no part in an estimated overlap, on either side of a pair, also
// against a part with KiCad's courtyard. Fails if the rule goes.
TEST(EstimatedOverlapsTest, AViaMadeAFootprintOrAPartWithNoPadIsLeftOut)
{
    for (const Pads pads : {Pads::k_None, Pads::k_OnePlatedHole}) {
        model::BoardBuilder builder({"N"});
        AddPart(builder, "VIA1", 10.0, 0.0, false, false, pads); // under R1 (no courtyard) and C1 (KiCad's)
        AddPart(builder, "R1", 11.0, 0.0, false);
        AddPart(builder, "C1", 9.0, 0.0, true);
        const model::Board board = builder.Build();
        ASSERT_TRUE(board.IsCourtyardEstimated(model::PartIndex{0}));
        EXPECT_TRUE(analysis::IsLeftOutOfEstimatedOverlaps(board, model::PartIndex{0}));
        const std::vector<analysis::EstimatedOverlap> overlaps = analysis::FindEstimatedOverlaps(board);
        ASSERT_EQ(overlaps.size(), 1U); // R1 on C1 only
        EXPECT_EQ(overlaps[0].first, model::PartIndex{1});
        EXPECT_EQ(overlaps[0].second, model::PartIndex{2});
    }
}

// B600's rule, the other side: a one-pad SMD part (a test point, a fiducial) and a bare mounting hole (NPTH)
// keep their estimate and still warn, and so does any part with a courtyard of its own. Fails if the rule
// takes every part of one pad.
TEST(EstimatedOverlapsTest, AOneSmdPadPartOrABareHoleStillWarns)
{
    for (const Pads pads : {Pads::k_OneSmd, Pads::k_OneBareHole}) {
        model::BoardBuilder builder({"N"});
        AddPart(builder, "TP1", 10.0, 0.0, false, false, pads);
        AddPart(builder, "R1", 11.0, 0.0, true);
        const model::Board board = builder.Build();
        EXPECT_FALSE(analysis::IsLeftOutOfEstimatedOverlaps(board, model::PartIndex{0}));
        EXPECT_EQ(analysis::FindEstimatedOverlaps(board).size(), 1U);
    }
}

} // namespace
