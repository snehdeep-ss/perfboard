// model Wirelength (M4-T8): exact distances like KiCad's RoundedHypot, spanning trees against a brute-force
// check, HPWL by hand, and the one-part change equal to "full after minus full before" (also across a flip).

#include "perfboard/model/Wirelength.hpp"

#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/Pose.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <numeric>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::k_nmPerMm;
using perfboard::core::Nm;
using namespace perfboard::model;

Point P(const std::int64_t x, const std::int64_t y)
{
    return {Nm(x), Nm(y)};
}

TEST(WirelengthTest, RoundedDistanceIsTheNearestWholeNanometre)
{
    EXPECT_EQ(RoundedDistance(P(0, 0), P(3, 4)), Nm(5));
    EXPECT_EQ(RoundedDistance(P(0, 0), P(1, 1)), Nm(1)); // 1.414
    EXPECT_EQ(RoundedDistance(P(0, 0), P(1, 2)), Nm(2)); // 2.236
    EXPECT_EQ(RoundedDistance(P(0, 0), P(2, 3)), Nm(4)); // 3.606
    EXPECT_EQ(RoundedDistance(P(5, 5), P(5, 5)), Nm(0));
    EXPECT_EQ(RoundedDistance(P(-2'000'000'000, 0), P(2'000'000'000, 0)), Nm(4'000'000'000)); // the wide path
    // Both sides of the switch to the wide path (3,037,000,499: both squares still fit in 64 bits).
    const auto exactRound = [](const std::int64_t dx, const std::int64_t dy) {
        return static_cast<std::int64_t>(
            std::llround(std::sqrt(static_cast<long double>(dx) * dx + static_cast<long double>(dy) * dy)));
    };
    for (const auto& [dx, dy] :
         std::vector<std::pair<std::int64_t, std::int64_t>>{{3'037'000'499, 3'037'000'499},
                                                            {3'037'000'500, 0},
                                                            {3'037'000'500, 3'037'000'500},
                                                            {4'294'967'295, 4'294'967'295},
                                                            {3'037'000'499, 1}}) {
        EXPECT_EQ(RoundedDistance(P(0, 0), P(dx, dy)).GetValue(), exactRound(dx, dy)) << dx << " " << dy;
    }
    std::mt19937_64 rng(1); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    for (int i = 0; i < 10'000; ++i) {
        const auto dx = static_cast<std::int64_t>(rng() % 2'000'000'000);
        const auto dy = static_cast<std::int64_t>(rng() % 2'000'000'000);
        const long double exact =
            std::sqrt(static_cast<long double>(dx) * dx + static_cast<long double>(dy) * dy);
        const std::int64_t got = RoundedDistance(P(0, 0), P(dx, dy)).GetValue();
        EXPECT_LE(std::abs(static_cast<long double>(got) - exact), 0.5L) << dx << " " << dy;
    }
}

// Kruskal on every pair: slow and obviously right.
std::int64_t BruteForceTree(const std::vector<Point>& points)
{
    struct Edge
    {
        std::int64_t length;
        std::size_t a;
        std::size_t b;
    };
    std::vector<Edge> edges;
    for (std::size_t a = 0; a < points.size(); ++a) {
        for (std::size_t b = a + 1; b < points.size(); ++b) {
            edges.push_back({RoundedDistance(points[a], points[b]).GetValue(), a, b});
        }
    }
    std::ranges::sort(edges, {}, &Edge::length);
    std::vector<std::size_t> parent(points.size());
    std::iota(parent.begin(), parent.end(), std::size_t{0});
    const auto root = [&parent](std::size_t i) {
        while (parent[i] != i) {
            i = parent[i];
        }
        return i;
    };
    std::int64_t total = 0;
    for (const Edge& edge : edges) {
        if (root(edge.a) != root(edge.b)) {
            parent[root(edge.a)] = root(edge.b);
            total += edge.length;
        }
    }
    return total;
}

TEST(WirelengthTest, SpanningTreeByHandAndAgainstBruteForce)
{
    EXPECT_EQ(SpanningTreeLength({}), Nm(0));
    const std::vector<Point> one{P(1, 1)};
    EXPECT_EQ(SpanningTreeLength(one), Nm(0));
    const std::vector<Point> square{P(0, 0), P(10, 0), P(10, 10), P(0, 10)};
    EXPECT_EQ(SpanningTreeLength(square), Nm(30));
    const std::vector<Point> stacked{P(7, 7), P(7, 7), P(7, 10)}; // two pads in one place: a 0-length line
    EXPECT_EQ(SpanningTreeLength(stacked), Nm(3));
    std::mt19937_64 rng(2); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    for (int round = 0; round < 20; ++round) {
        std::vector<Point> points;
        for (std::uint64_t i = 0; i < 2 + rng() % 60; ++i) {
            points.push_back(P(static_cast<std::int64_t>(rng() % 100'000'000),
                               static_cast<std::int64_t>(rng() % 100'000'000)));
        }
        EXPECT_EQ(SpanningTreeLength(points).GetValue(), BruteForceTree(points)) << "round " << round;
    }
}

// Two nets over three parts:
//   A at (0, 0) mm, 0°: pads (-1, 0) on N0, (1, 0.5) on N1, (0, 1) on N0 (two pads on one net).
//   B at (10, 5) mm, 0°: pads (-1, 0) on N0, (1, 0) on N1.
//   C at (5, -4) mm, 90°: pad (0, 2) on N0 (at 90° it lands at (5 + 2, -4) = (7, -4) mm).
// The part `moved` (3: none) goes to `pose` on `isBottom`, its pads flipped (lib y negated) when it changes
// side.
Board Sample(const std::size_t moved = 3, const SearchPose& pose = {}, const bool isBottom = false)
{
    const auto mm = [](const double v) { return Nm(static_cast<std::int64_t>(v * k_nmPerMm)); };
    struct Part
    {
        const char* id;
        SearchPose pose;
        std::vector<std::pair<Point, std::uint32_t>> pads;
    };
    const std::vector<Part> parts{
        {"a", {{mm(0), mm(0)}, Ddeg(0)}, {{{mm(-1), mm(0)}, 0}, {{mm(1), mm(0.5)}, 1}, {{mm(0), mm(1)}, 0}}},
        {"b", {{mm(10), mm(5)}, Ddeg(0)}, {{{mm(-1), mm(0)}, 0}, {{mm(1), mm(0)}, 1}}},
        {"c", {{mm(5), mm(-4)}, Ddeg(900)}, {{{mm(0), mm(2)}, 0}}},
    };
    BoardBuilder builder({"N0", "N1"});
    for (std::size_t p = 0; p < parts.size(); ++p) {
        const bool isMoved = p == moved;
        const SearchPose at = isMoved ? pose : parts[p].pose;
        const PartIndex part = builder.AddPart({parts[p].id,
                                                parts[p].id,
                                                {at.anchor, at.angle.GetValue() / 10.0, 1.0, 1.0},
                                                isMoved && isBottom,
                                                false,
                                                Box{P(-1, -1), P(1, 1)},
                                                false,
                                                Nm(0)});
        for (const auto& [lib, net] : parts[p].pads) {
            builder.AddPad({part, isMoved && isBottom ? FlipLib(lib) : lib, NetIndex{net}, std::nullopt});
        }
    }
    return builder.Build();
}

std::vector<Point> Positions(const Board& board)
{
    std::vector<Point> pads(board.PadCount());
    ComputeSearchPadPositions(board, pads);
    return pads;
}

TEST(WirelengthTest, HpwlByHand)
{
    const Board board = Sample();
    const std::vector<Point> pads = Positions(board);
    // N0: (-1, 0), (0, 1), (9, 5), (7, -4) mm: box 10 x 9 mm.
    EXPECT_EQ(NetHpwl(board, pads, {0}), Nm(19 * k_nmPerMm));
    // N1: (1, 0.5), (11, 5) mm: box 10 x 4.5 mm.
    EXPECT_EQ(NetHpwl(board, pads, {1}), Nm(14'500'000));
    EXPECT_EQ(TotalHpwl(board, pads), Nm(33'500'000));
}

TEST(WirelengthTest, TheOnePartChangeIsFullAfterMinusFullBefore)
{
    const Board before = Sample();
    const std::vector<Point> pads = Positions(before);
    const Nm full = TotalHpwl(before, pads);
    const std::vector<std::pair<SearchPose, bool>> moves{
        {{{Nm(3 * k_nmPerMm), Nm(-2 * k_nmPerMm)}, Ddeg(0)}, false},
        {{{Nm(0), Nm(0)}, Ddeg(900)}, false},
        {{{Nm(0), Nm(0)}, Ddeg(0)}, true}, // a flip in place
        {{{Nm(12'345'678), Nm(-987'654)}, Ddeg(-1234)}, true},
        {{{Nm(-5 * k_nmPerMm), Nm(20 * k_nmPerMm)}, Ddeg(1800)}, false},
    };
    for (std::size_t part = 0; part < 3; ++part) {
        for (const auto& [pose, isBottom] : moves) {
            const Board after = Sample(part, pose, isBottom);
            const Nm expected = TotalHpwl(after, Positions(after)) - full;
            EXPECT_EQ(HpwlChange(before, pads, {static_cast<std::uint32_t>(part)}, pose, isBottom), expected)
                << "part " << part << " angle " << pose.angle.GetValue() << " bottom " << isBottom;
        }
    }
}

} // namespace
