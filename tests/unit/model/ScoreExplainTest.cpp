// model Score's "why" (L1-P2, Scorer::ExplainPart) on hand-made boards: each rule is found with the right
// other part or rule area; a part met only through the gaps is apart from one met for real; a courtyard over
// another part's hole counts as an overlap, from both parts; and on random boards with holes, both sides,
// gaps, placement areas and keepouts, ExplainPart finds something exactly when IsPartLegal says the part is
// not legal, and every meeting it names is named from the other part too.

#include "ScoreTestBoards.hpp"
#include "perfboard/model/Score.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <random>
#include <string>
#include <vector>

namespace {

using perfboard::core::k_nmPerMm;
using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::model::test;

using Parts = std::vector<PartIndex>;

// On a 30 x 20 mm board: A at 5, 5; B at 6, 5 (overlapping A); C at 8.5, 5 (0.5 mm from B); D at 29.5, 10
// (a quarter off the board); all 2 x 2 mm, on the top.
Board FourParts()
{
    BoardBuilder builder({});
    builder.SetOutlineBox(MmBox(0, 0, 30, 20));
    static_cast<void>(builder.AddPart(Square("A", Mm(5, 5), false)));
    static_cast<void>(builder.AddPart(Square("B", Mm(6, 5), false)));
    static_cast<void>(builder.AddPart(Square("C", Mm(8.5, 5), false)));
    static_cast<void>(builder.AddPart(Square("D", Mm(29.5, 10), false)));
    return builder.Build();
}

TEST(ScoreExplainTest, OverlapsGapsAndTheBoardEdgeNameTheirParts)
{
    const Board board = FourParts();
    const std::vector<Nm> gaps(4, Nm(k_nmPerMm)); // 1 mm: C and B meet through it, B and A for real
    Scorer scorer(board, {}, {}, gaps);
    const Scorer::PartBreaks b = scorer.ExplainPart({1});
    EXPECT_EQ(b.overlaps, (Parts{{0}}));
    EXPECT_EQ(b.gaps, (Parts{{2}}));
    EXPECT_FALSE(b.isOutside);
    const Scorer::PartBreaks c = scorer.ExplainPart({2});
    EXPECT_TRUE(c.overlaps.empty());
    EXPECT_EQ(c.gaps, (Parts{{1}}));
    const Scorer::PartBreaks d = scorer.ExplainPart({3});
    EXPECT_TRUE(d.isOutside);
    EXPECT_TRUE(d.overlaps.empty() && d.gaps.empty());
    Scorer noGaps(board);
    EXPECT_TRUE(noGaps.ExplainPart({2}).IsEmpty()); // without the gap C breaks nothing
    EXPECT_TRUE(noGaps.IsPartLegal({2}));
}

TEST(ScoreExplainTest, PlacementAreasAndKeepoutsNameTheirAreas)
{
    BoardBuilder builder({});
    builder.SetOutlineBox(MmBox(0, 0, 30, 20));
    static_cast<void>(builder.AddPart(Square("A", Mm(5, 5), false)));   // outside its area P
    static_cast<void>(builder.AddPart(Square("B", Mm(20, 10), false))); // in the keepout K
    static_cast<void>(
        builder.AddPart(Square("C", Mm(20, 10), true))); // under K, on the bottom: K is F.Cu only
    RuleArea place = MmArea("P", MmRing(10, 0, 30, 20), {"F.Cu", "B.Cu"});
    place.isPlacementArea = true;
    place.parts = {0};
    builder.AddRuleArea(place);
    RuleArea keepout = MmArea("K", MmRing(18, 8, 22, 12), {"F.Cu"});
    keepout.noFootprints = true;
    builder.AddRuleArea(keepout);
    const Board board = builder.Build();
    const auto indexOf = [&board](const std::string& name) { // the design keeps its rule areas by name
        const std::vector<RuleArea>& areas = board.GetDesignConst().ruleAreas;
        return static_cast<std::uint32_t>(std::ranges::find(areas, name, &RuleArea::name) - areas.begin());
    };
    Scorer scorer(board);
    EXPECT_EQ(scorer.ExplainPart({0}).areas, (std::vector<std::uint32_t>{indexOf("P")}));
    EXPECT_EQ(scorer.ExplainPart({1}).keepouts, (std::vector<std::uint32_t>{indexOf("K")}));
    EXPECT_TRUE(scorer.ExplainPart({1}).areas.empty());
    EXPECT_TRUE(scorer.ExplainPart({2}).IsEmpty()); // B and C are on two sides with no holes: they never meet
}

TEST(ScoreExplainTest, ACourtyardOverAHoleIsAnOverlapFromBothParts)
{
    // J (top, 4 x 2 mm) has a pin with a hole at its middle; S (bottom, 1 x 1 mm) sits under it: the pin
    // comes through the board.
    BoardBuilder builder({});
    builder.SetOutlineBox(MmBox(0, 0, 30, 20));
    PartInput j = Square("J", Mm(10, 10), false);
    j.courtyard = MmBox(-2, -1, 2, 1);
    const PartIndex jIndex = builder.AddPart(j);
    PadInput pin{jIndex, Mm(0, 0), std::nullopt, MmBox(-0.5, -0.5, 0.5, 0.5)};
    pin.libHole = MmBox(-0.4, -0.4, 0.4, 0.4);
    builder.AddPad(pin);
    PartInput s = Square("S", Mm(10, 10), true);
    s.courtyard = MmBox(-0.5, -0.5, 0.5, 0.5);
    static_cast<void>(builder.AddPart(s));
    const Board board = builder.Build();
    Scorer scorer(board);
    EXPECT_EQ(scorer.ExplainPart({0}).overlaps, (Parts{{1}}));
    EXPECT_EQ(scorer.ExplainPart({1}).overlaps, (Parts{{0}}));
    EXPECT_FALSE(scorer.IsPartLegal({1}));
}

// Random parts on a 40 x 30 mm board with a placement area and a keepout on each side: 60 parts with
// courtyards (some estimated), 1 to 4 pads, every third part through-hole, a third on the bottom.
Board RandomBoard(std::mt19937_64& rng)
{
    const auto mm = [&rng](const std::uint64_t range) {
        return static_cast<double>(rng() % (range * 1000)) / 1000.0;
    };
    constexpr std::array<double, 4> k_angles{0.0, 90.0, -90.0, 33.3};
    BoardBuilder builder({"N0", "N1"});
    builder.SetOutlineBox(MmBox(0, 0, 40, 30));
    for (int i = 0; i < 60; ++i) {
        PartInput part = Square("p" + std::to_string(i), Mm(mm(42) - 1, mm(32) - 1), rng() % 3 == 0);
        part.pose.angleDegrees = k_angles.at(rng() % k_angles.size());
        if (rng() % 4 == 0) {
            part.courtyard.reset();
        } else {
            const double w = 0.5 + mm(4);
            part.courtyard = MmBox(-w / 2, -0.6, w / 2, 0.6);
        }
        const PartIndex index = builder.AddPart(part);
        for (std::uint64_t k = 0; k < 1 + rng() % 4; ++k) {
            const Point at = Mm(mm(4) - 2, mm(2) - 1);
            PadInput pad{
                index, at, NetIndex{static_cast<std::uint32_t>(rng() % 2)},
                Box{{at.x - Nm(200'000), at.y - Nm(200'000)}, {at.x + Nm(200'000), at.y + Nm(200'000)}}};
            if (i % 3 == 0) {
                pad.libHole =
                    Box{{at.x - Nm(150'000), at.y - Nm(150'000)}, {at.x + Nm(150'000), at.y + Nm(150'000)}};
            }
            builder.AddPad(pad);
        }
    }
    RuleArea place = MmArea("P", MmRing(0, 0, 20, 15), {"F.Cu", "B.Cu"});
    place.isPlacementArea = true;
    place.parts = {0, 1, 2, 3, 4, 5, 6, 7};
    builder.AddRuleArea(place);
    RuleArea top = MmArea("KT", MmRing(25, 5, 35, 12), {"F.Cu"});
    top.noFootprints = true;
    builder.AddRuleArea(top);
    RuleArea bottom = MmArea("KB", MmRing(5, 18, 15, 28), {"B.Cu"});
    bottom.noFootprints = true;
    builder.AddRuleArea(bottom);
    return builder.Build();
}

TEST(ScoreExplainTest, OnRandomBoardsItFindsARuleExactlyWhenThePartIsNotLegalAndMeetingsGoBothWays)
{
    std::mt19937_64 rng(20261120); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    std::int64_t illegal = 0;
    for (int round = 0; round < 40; ++round) {
        const Board board = RandomBoard(rng);
        // Every other round with gaps (some parts' own, some none), so gap-only meetings are seen too.
        std::vector<Nm> gaps;
        if (round % 2 == 1) {
            for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
                gaps.emplace_back(static_cast<std::int64_t>(rng() % 3) * 500'000);
            }
        }
        Scorer scorer(board, {}, {}, gaps);
        std::vector<Scorer::PartBreaks> all;
        for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
            SCOPED_TRACE(testing::Message() << "round " << round << ", part " << p);
            all.push_back(scorer.ExplainPart({p}));
            EXPECT_EQ(all.back().IsEmpty(), scorer.IsPartLegal({p}));
            illegal += all.back().IsEmpty() ? 0 : 1;
        }
        for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
            for (const PartIndex q : all[p].overlaps) {
                EXPECT_TRUE(std::ranges::find(all[q.value].overlaps, PartIndex{p}) !=
                            all[q.value].overlaps.end())
                    << "round " << round << ": " << p << " overlaps " << q.value << " but not back";
            }
            for (const PartIndex q : all[p].gaps) {
                EXPECT_TRUE(std::ranges::find(all[q.value].gaps, PartIndex{p}) != all[q.value].gaps.end())
                    << "round " << round << ": " << p << " is too close to " << q.value << " but not back";
            }
        }
    }
    EXPECT_GT(illegal, 400); // the boards are crowded: most rounds have many illegal parts
}

} // namespace
