// model Copper (M5-T15): the builder's order and rules, the stackup's heights against hand sums (KiCad's
// GetLayerDistance rule), a via's layers, arc lengths and polygon areas by hand, the copper digest, and the
// spanning tree over copper islands against a brute-force check.

#include "perfboard/model/Copper.hpp"

#include "perfboard/model/CopperBuilder.hpp"
#include "perfboard/model/Digest.hpp"
#include "perfboard/model/Wirelength.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <numbers>
#include <numeric>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;

Point P(const std::int64_t x, const std::int64_t y)
{
    return {Nm(x), Nm(y)};
}

constexpr std::int32_t k_front = 0; // KiCad's layer numbers
constexpr std::int32_t k_back = 2;
constexpr std::int32_t k_in1 = 4;
constexpr std::int32_t k_in2 = 6;

// A 4-layer stack as a board maker gives it: 35 µm outer copper, 17.5 µm inner (one with an odd nm, so the
// half is rounded down), 0.2 mm prepreg, 1.065 mm core.
Stackup FourLayers()
{
    return {{{k_front, "F.Cu", Nm(35'000), Nm(200'000)},
             {k_in1, "In1.Cu", Nm(17'501), Nm(1'065'000)},
             {k_in2, "In2.Cu", Nm(17'500), Nm(200'000)},
             {k_back, "B.Cu", Nm(35'000), Nm(0)}},
            false,
            ""};
}

CopperSegment Segment(const Point start, const Point end, const std::int32_t layer,
                      const std::optional<NetIndex> net)
{
    return {start, end, Nm(250'000), layer, net};
}

// A square ring, corners in the order given by `isClockwise`.
std::vector<Point> Square(const std::int64_t x, const std::int64_t y, const std::int64_t side,
                          const bool isClockwise)
{
    std::vector<Point> ring{P(x, y), P(x + side, y), P(x + side, y + side), P(x, y + side)};
    if (isClockwise) {
        std::ranges::reverse(ring);
    }
    return ring;
}

// A small copper set: two segments (added out of order), an arc, a via, a zone filled on two layers.
Copper SampleCopper(const bool isReversed)
{
    CopperBuilder builder(3);
    builder.SetStackup(FourLayers());
    std::vector<CopperSegment> segments{Segment(P(0, 0), P(1'000, 0), k_front, NetIndex{1}),
                                        Segment(P(5, 5), P(9, 9), k_back, std::nullopt),
                                        Segment(P(0, 0), P(1'000, 0), k_back, NetIndex{1})};
    if (isReversed) {
        std::ranges::reverse(segments);
    }
    for (const CopperSegment& segment : segments) {
        builder.AddSegment(segment);
    }
    builder.AddArc(
        {{P(1'000'000, 0), P(0, 1'000'000), P(-1'000'000, 0), P(0, 0), Nm(200'000), k_front, NetIndex{2}},
         {P(1'000'000, 0), P(0, 1'000'000), P(-1'000'000, 0)}});
    builder.AddVia({P(7, 7), Nm(600'000), Nm(300'000), k_front, k_back, ViaKind::k_Through, NetIndex{0}});
    ZoneInput zone{{"zone-b", "GND pour", NetIndex{0}, 1, false, false}, {}};
    zone.fills.push_back(
        {k_back, {{Square(0, 0, 10'000'000, false), Square(4'000'000, 4'000'000, 2'000'000, true)}}});
    zone.fills.push_back({k_front, {{Square(0, 0, 1'000, true)}}});
    if (isReversed) {
        std::ranges::reverse(zone.fills);
    }
    builder.AddZone(std::move(zone));
    builder.AddZone({{"zone-a", "", std::nullopt, 0, true, false}, {}});
    return builder.Build();
}

TEST(CopperTest, ItemsComeOutInTheirOwnOrderWhateverTheOrderTheyWentIn)
{
    const Copper copper = SampleCopper(false);
    ASSERT_EQ(copper.GetSegments().size(), 3U);
    EXPECT_FALSE(copper.GetSegments()[0].net);         // no net first
    EXPECT_EQ(copper.GetSegments()[1].layer, k_front); // then net 1: F.Cu (0) before B.Cu (2)
    EXPECT_EQ(copper.GetSegments()[2].layer, k_back);
    ASSERT_EQ(copper.GetZones().size(), 2U);
    EXPECT_EQ(copper.GetZones()[0].id, "zone-a"); // by ID
    EXPECT_TRUE(copper.GetZones()[0].isTeardrop);
    ASSERT_EQ(copper.GetFills().size(), 2U); // zone-a has none; zone-b's two by layer number
    EXPECT_EQ(copper.GetFills()[0].zone, 1U);
    EXPECT_EQ(copper.GetFills()[0].layer, k_front);
    EXPECT_EQ(copper.GetFills()[1].layer, k_back);
    EXPECT_EQ(CopperDigest(copper), CopperDigest(SampleCopper(true)));
    EXPECT_GT(copper.GetBytes(), sizeof(Copper));
}

TEST(CopperTest, AFillKeepsKicadsRingsInOrderWithTheOutlinesBox)
{
    const Copper copper = SampleCopper(false);
    const CopperFill& back = copper.GetFills()[1];
    const std::span<const FillPolygon> polygons = copper.GetFillPolygons(back);
    ASSERT_EQ(polygons.size(), 1U);
    ASSERT_EQ(polygons[0].ringCount, 2U); // the outline, then its hole
    EXPECT_EQ(polygons[0].box, (Box{P(0, 0), P(10'000'000, 10'000'000)}));
    const std::span<const CompactPoint> outline = copper.GetRing(polygons[0].firstRing);
    ASSERT_EQ(outline.size(), 4U);
    EXPECT_EQ(outline.front().ToPoint(), P(0, 0)); // KiCad's first point stays first (the ratsnest's anchor)
    EXPECT_EQ(copper.FillPointCount(), 12U);
    ASSERT_EQ(copper.GetArcPolyline(0).size(), 3U);
    EXPECT_EQ(copper.GetArcPolyline(0).back().ToPoint(), P(-1'000'000, 0));
}

TEST(CopperTest, APolygonsAreaIsItsOutlineLessItsHolesEitherWayRound)
{
    const Copper copper = SampleCopper(false);
    // 10 mm square less a 2 mm square hole: 100 - 4 = 96 mm², exactly; the hole goes the other way round.
    EXPECT_EQ(PolygonAreaNm2(copper, copper.GetFillPolygons(copper.GetFills()[1])[0]), 96e12);
    EXPECT_EQ(PolygonAreaNm2(copper, copper.GetFillPolygons(copper.GetFills()[0])[0]), 1e6); // clockwise
}

TEST(CopperTest, TheHeightBetweenLayersFollowsKicadsRule)
{
    const Stackup stack = FourLayers();
    // Outer copper whole, an inner end layer's copper half (17,501 / 2 = 8,750, rounded down), everything
    // between whole.
    EXPECT_EQ(LayerDistance(stack, k_front, k_back),
              Nm(35'000 + 200'000 + 17'501 + 1'065'000 + 17'500 + 200'000 + 35'000));
    EXPECT_EQ(LayerDistance(stack, k_front, k_in1), Nm(35'000 + 200'000 + 8'750));
    EXPECT_EQ(LayerDistance(stack, k_in1, k_in2), Nm(8'750 + 1'065'000 + 8'750));
    EXPECT_EQ(LayerDistance(stack, k_in2, k_in1), LayerDistance(stack, k_in1, k_in2));
    EXPECT_EQ(LayerDistance(stack, k_back, k_in1), Nm(8'750 + 1'065'000 + 17'500 + 200'000 + 35'000));
    EXPECT_EQ(LayerDistance(stack, k_in2, k_in2), Nm(0));
}

TEST(CopperTest, AViaIsOnEveryLayerFromItsTopToItsBottom)
{
    const Stackup stack = FourLayers();
    const CopperVia through{P(0, 0), Nm(1), Nm(1), k_front, k_back, ViaKind::k_Through, std::nullopt};
    EXPECT_EQ(ViaLayers(stack, through), (std::vector<std::int32_t>{k_front, k_in1, k_in2, k_back}));
    const CopperVia blind{P(0, 0), Nm(1), Nm(1), k_front, k_in1, ViaKind::k_Blind, std::nullopt};
    EXPECT_EQ(ViaLayers(stack, blind), (std::vector<std::int32_t>{k_front, k_in1}));
    const CopperVia buried{P(0, 0), Nm(1), Nm(1), k_in1, k_in2, ViaKind::k_Buried, std::nullopt};
    EXPECT_EQ(ViaLayers(stack, buried), (std::vector<std::int32_t>{k_in1, k_in2}));
}

TEST(CopperTest, LengthsAreTheStraightLineAndTheArcAlongItsCircle)
{
    EXPECT_EQ(SegmentLength(Segment(P(0, 0), P(3'000, 4'000), k_front, std::nullopt)), Nm(5'000));
    const double r = 1'000'000.0;
    const CopperArc half{P(1'000'000, 0), P(0, 1'000'000), P(-1'000'000, 0), P(0, 0),
                         Nm(1),           k_front,         std::nullopt};
    EXPECT_NEAR(ArcLengthNm(half), std::numbers::pi * r, 1e-6);
    const CopperArc quarter{P(1'000'000, 0), P(707'107, 707'107), P(0, 1'000'000), P(0, 0), Nm(1),
                            k_front,         std::nullopt};
    EXPECT_NEAR(ArcLengthNm(quarter), std::numbers::pi * r / 2.0, 1e-6);
    const CopperArc backwards{P(0, 1'000'000), P(707'107, 707'107), P(1'000'000, 0), P(0, 0), Nm(1),
                              k_front,         std::nullopt};
    EXPECT_NEAR(ArcLengthNm(backwards), std::numbers::pi * r / 2.0, 1e-6); // the other way round: the same
}

TEST(CopperTest, AnyChangedFieldChangesTheDigest)
{
    const std::uint64_t base = CopperDigest(SampleCopper(false));
    CopperBuilder builder(3);
    builder.SetStackup(FourLayers());
    builder.AddSegment(Segment(P(0, 0), P(1'000, 0), k_front, NetIndex{1}));
    const std::uint64_t one = CopperDigest(builder.Build());
    EXPECT_NE(one, base);
    CopperBuilder moved(3);
    moved.SetStackup(FourLayers());
    moved.AddSegment(Segment(P(0, 0), P(1'001, 0), k_front, NetIndex{1}));
    EXPECT_NE(CopperDigest(moved.Build()), one);
    CopperBuilder assumed(3);
    Stackup stack = FourLayers();
    stack.isAssumed = true;
    assumed.SetStackup(stack);
    assumed.AddSegment(Segment(P(0, 0), P(1'000, 0), k_front, NetIndex{1}));
    EXPECT_NE(CopperDigest(assumed.Build()), one);
}

// The fills' age travels with the copper (Session::GetCopperConst sets it from its PourAge), but the digest
// covers only what the copper is; an assumed stackup's reason is in the digest.
TEST(CopperTest, TheFillsAgeTravelsWithTheCopperButNotInItsDigest)
{
    const Copper fresh = SampleCopper(false);
    EXPECT_FALSE(fresh.AreFillsStale());
    CopperBuilder builder(3);
    builder.SetStackup(FourLayers());
    builder.AddSegment(Segment(P(0, 0), P(1'000, 0), k_front, NetIndex{1}));
    builder.SetFillsStale(true);
    const Copper stale = builder.Build();
    EXPECT_TRUE(stale.AreFillsStale());
    CopperBuilder same(3);
    same.SetStackup(FourLayers());
    same.AddSegment(Segment(P(0, 0), P(1'000, 0), k_front, NetIndex{1}));
    EXPECT_EQ(CopperDigest(same.Build()), CopperDigest(stale));
    Stackup why = FourLayers();
    why.isAssumed = true;
    why.whyAssumed = "a stackup section with no layer";
    CopperBuilder assumed(3);
    assumed.SetStackup(why);
    Stackup whyNot = why;
    whyNot.whyAssumed = "no stackup";
    CopperBuilder other(3);
    other.SetStackup(whyNot);
    EXPECT_NE(CopperDigest(assumed.Build()), CopperDigest(other.Build()));
}

using CopperBuilderDeathTest = ::testing::Test;

void AddSegmentOn(const std::int32_t layer)
{
    CopperBuilder builder(1);
    builder.SetStackup(FourLayers());
    builder.AddSegment(Segment(P(0, 0), P(1, 0), layer, std::nullopt));
}

void AddZoneTwice()
{
    CopperBuilder builder(1);
    builder.SetStackup(FourLayers());
    builder.AddZone({{"z", "", std::nullopt, 0, false, false}, {}});
    builder.AddZone({{"z", "", std::nullopt, 0, false, false}, {}});
    static_cast<void>(builder.Build());
}

void SetStackupOutOfOrder()
{
    Stackup stack = FourLayers();
    std::swap(stack.layers[1], stack.layers[2]);
    CopperBuilder builder(1);
    builder.SetStackup(stack);
}

TEST_F(CopperBuilderDeathTest, BrokenInputStopsTheProgram)
{
    EXPECT_DEATH(AddSegmentOn(8), "layer the stackup hasn't");
    EXPECT_DEATH(AddSegmentOn(1), "layer the stackup hasn't");
    EXPECT_DEATH(
        {
            CopperBuilder builder(1);
            builder.SetStackup(FourLayers());
            builder.AddSegment(Segment(P(0, 0), P(1, 0), k_front, NetIndex{1}));
        },
        "net index past");
    EXPECT_DEATH(AddZoneTwice(), "two zones with one ID");
    EXPECT_DEATH(SetStackupOutOfOrder(), "stack order");
    EXPECT_DEATH(
        {
            CopperBuilder builder(1);
            builder.SetStackup(FourLayers());
            builder.AddVia({P(0, 0), Nm(1), Nm(1), k_back, k_front, ViaKind::k_Through, std::nullopt});
        },
        "top layer is below");
    EXPECT_DEATH(
        {
            CopperBuilder builder(1);
            builder.SetStackup(FourLayers());
            builder.AddSegment(Segment(P(3'000'000'000, 0), P(1, 0), k_front, std::nullopt));
        },
        "32-bit range");
}

// The tree over islands by another method: Kruskal over every pair of points, the pairs inside one island
// joined before any line is laid.
std::int64_t BruteForceIslandTree(const std::vector<Point>& points, const std::vector<std::uint32_t>& islands)
{
    std::vector<std::size_t> parent(points.size());
    std::iota(parent.begin(), parent.end(), 0);
    const auto root = [&parent](std::size_t i) {
        while (parent[i] != i) {
            i = parent[i] = parent[parent[i]];
        }
        return i;
    };
    std::vector<std::tuple<std::int64_t, std::size_t, std::size_t>> pairs;
    for (std::size_t i = 0; i < points.size(); ++i) {
        for (std::size_t k = i + 1; k < points.size(); ++k) {
            if (islands[i] == islands[k]) {
                parent[root(i)] = root(k);
            } else {
                pairs.emplace_back(RoundedDistance(points[i], points[k]).GetValue(), i, k);
            }
        }
    }
    std::ranges::sort(pairs);
    std::int64_t total = 0;
    for (const auto& [length, i, k] : pairs) {
        if (root(i) != root(k)) {
            parent[root(i)] = root(k);
            total += length;
        }
    }
    return total;
}

TEST(CopperTest, TheTreeOverIslandsJoinsEachIslandByItsNearestPoints)
{
    // Island 7: two track ends 10 nm apart; island 3: a pad 5 nm from one of them; island 9: a pad far right,
    // 87 nm from island 3 (sqrt(87² + 4²) = 87.09) and 90 nm from island 7.
    const std::vector<Point> points{P(0, 0), P(10, 0), P(13, 4), P(100, 0)};
    EXPECT_EQ(IslandSpanningTreeLength(points, std::vector<std::uint32_t>{7, 7, 3, 9}), Nm(5 + 87));
    EXPECT_EQ(IslandSpanningTreeLength(points, std::vector<std::uint32_t>{1, 1, 1, 1}), Nm(0)); // joined
    EXPECT_EQ(IslandSpanningTreeLength({}, {}), Nm(0));
    // Every point its own island: the plain spanning tree.
    EXPECT_EQ(IslandSpanningTreeLength(points, std::vector<std::uint32_t>{0, 1, 2, 3}),
              SpanningTreeLength(points));

    std::mt19937 random(15); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    std::uniform_int_distribution<std::int64_t> coordinate(-50'000, 50'000);
    for (std::uint32_t round = 0; round < 200; ++round) {
        std::uniform_int_distribution<std::uint32_t> island(0, 1 + (round % 6));
        std::vector<Point> some(2 + (round % 25));
        std::vector<std::uint32_t> of(some.size());
        for (std::size_t i = 0; i < some.size(); ++i) {
            some[i] = P(coordinate(random), coordinate(random));
            of[i] = island(random);
        }
        EXPECT_EQ(IslandSpanningTreeLength(some, of).GetValue(), BruteForceIslandTree(some, of))
            << "round " << round;
    }
}

} // namespace
