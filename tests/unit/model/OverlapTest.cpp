// model Overlap (M4-T9): touching vs overlapping boxes (touching still meets, D1-T13b), and the grid's visit
// finds what checking every pair finds, each item once (also after moves).

#include "perfboard/model/Overlap.hpp"

#include "ScoreTestBoards.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <random>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::k_nmPerMm;
using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::model::test;

// What the grid's visit near `item`'s box finds on its side: its meetings with the other items there. Fails
// the test if the visit met an item twice.
OverlapResult MeetingsOnSide(OverlapGrid& grid, const std::uint32_t item, const std::vector<Box>& boxes,
                             const std::vector<std::uint8_t>& sides)
{
    OverlapResult result;
    std::vector<int> visits(boxes.size(), 0);
    grid.ForEachNear(boxes[item], [&](const std::uint32_t other) {
        ++visits[other];
        if (other != item && sides[other] == sides[item]) {
            const OverlapResult meeting = MeetingOf(boxes[item], boxes[other]);
            result.areaNm2 += meeting.areaNm2;
            result.parts += meeting.parts;
        }
    });
    EXPECT_LE(std::ranges::max(visits), 1) << "an item visited twice, near item " << item;
    return result;
}

TEST(OverlapTest, TouchingIsNotOverlapping)
{
    EXPECT_EQ(OverlapAreaNm2(MmBox(0, 0, 1, 1), MmBox(1, 0, 2, 1)), 0); // side by side
    EXPECT_EQ(OverlapAreaNm2(MmBox(0, 0, 1, 1), MmBox(1, 1, 2, 2)), 0); // corner to corner
    EXPECT_EQ(OverlapAreaNm2(MmBox(0, 0, 1, 1), MmBox(3, 3, 4, 4)), 0); // apart
    EXPECT_EQ(OverlapAreaNm2(MmBox(0, 0, 2, 2), MmBox(1, 1, 3, 3)), k_nmPerMm * k_nmPerMm);     // 1 x 1 mm
    EXPECT_EQ(OverlapAreaNm2(MmBox(0, 0, 4, 4), MmBox(1, 1, 2, 3)), 2 * k_nmPerMm * k_nmPerMm); // inside
    EXPECT_EQ(OverlapAreaNm2(MmBox(0, 0, 1, 1), Box{Point{Nm(k_nmPerMm - 1), Nm(0)}, Mm(2, 1)}), k_nmPerMm);
}

TEST(OverlapTest, TouchingStillMeets)
{
    // KiCad's courtyard check flags courtyards that touch: they meet, with no area.
    EXPECT_EQ(MeetingOf(MmBox(0, 0, 1, 1), MmBox(1, 0, 2, 1)), (OverlapResult{0, 1})); // side by side
    EXPECT_EQ(MeetingOf(MmBox(0, 0, 1, 1), MmBox(1, 1, 2, 2)), (OverlapResult{0, 1})); // corner to corner
    EXPECT_EQ(MeetingOf(MmBox(0, 0, 1, 1), Box{Point{Nm(k_nmPerMm + 1), Nm(0)}, Mm(2, 1)}),
              (OverlapResult{0, 0})); // 1 nm apart
    EXPECT_EQ(MeetingOf(MmBox(0, 0, 2, 2), MmBox(1, 1, 3, 3)), (OverlapResult{k_nmPerMm * k_nmPerMm, 1}));
}

TEST(OverlapTest, TheGridFindsWhatCheckingEveryPairFinds)
{
    std::mt19937_64 rng(3); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    const auto mm = [&rng](const std::uint64_t range) {
        return static_cast<double>(rng() % (range * 1000)) / 1000.0;
    };
    std::vector<Box> lib;
    std::vector<Box> boxes;
    std::vector<std::uint8_t> sides;
    for (int i = 0; i < 300; ++i) {
        const double w = 0.2 + mm(8);
        const double h = 0.2 + mm(8);
        const double x = mm(70) - 10; // some parts reach past the grid's area
        const double y = mm(50) - 10;
        lib.push_back(MmBox(-w / 2, -h / 2, w / 2, h / 2));
        boxes.push_back(MmBox(x - w / 2, y - h / 2, x + w / 2, y + h / 2));
        sides.push_back(rng() % 4 == 0 ? 1 : 0);
    }
    OverlapGrid grid(MmBox(0, 0, 50, 30), Nm(2 * k_nmPerMm), lib);
    grid.Build(boxes);
    for (std::uint32_t p = 0; p < boxes.size(); ++p) {
        OverlapResult expected;
        for (std::uint32_t q = 0; q < boxes.size(); ++q) {
            if (q != p && sides[q] == sides[p]) {
                const OverlapResult meeting = MeetingOf(boxes[p], boxes[q]);
                expected.areaNm2 += meeting.areaNm2;
                expected.parts += meeting.parts;
            }
        }
        EXPECT_EQ(MeetingsOnSide(grid, p, boxes, sides), expected) << "part " << p;
    }
}

TEST(OverlapTest, AfterMovesTheGridStillFindsWhatCheckingEveryPairFinds)
{
    std::mt19937_64 rng(4); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    const auto mm = [&rng](const std::uint64_t range) {
        return static_cast<double>(rng() % (range * 1000)) / 1000.0;
    };
    const auto boxAt = [](const double x, const double y) { return MmBox(x - 1, y - 1, x + 1, y + 1); };
    std::vector<Box> lib(100, MmBox(-1, -1, 1, 1));
    std::vector<Box> boxes;
    boxes.reserve(100);
    const std::vector<std::uint8_t> sides(100, 0);
    for (int i = 0; i < 100; ++i) {
        boxes.push_back(boxAt(mm(50), mm(30)));
    }
    OverlapGrid grid(MmBox(0, 0, 50, 30), Nm(2 * k_nmPerMm), lib);
    grid.Build(boxes);
    for (int move = 0; move < 500; ++move) { // more moves than the list holds: the grid is built again
        const auto part = static_cast<std::uint32_t>(rng() % boxes.size());
        boxes[part] = boxAt(mm(50), mm(30));
        grid.Move(part, boxes);
        const auto probe = static_cast<std::uint32_t>(rng() % boxes.size());
        OverlapResult expected;
        for (std::uint32_t q = 0; q < boxes.size(); ++q) {
            const OverlapResult meeting = q == probe ? OverlapResult{} : MeetingOf(boxes[probe], boxes[q]);
            expected.areaNm2 += meeting.areaNm2;
            expected.parts += meeting.parts;
        }
        ASSERT_EQ(MeetingsOnSide(grid, probe, boxes, sides), expected) << "move " << move;
    }
}

} // namespace
