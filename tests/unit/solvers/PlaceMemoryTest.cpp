// M7b-T12: Loom's memory of crowded places (solvers::PlaceMemory; the M7b plan's "T12 rule, part 1", point
// 1): every count starts at 0; a raise changes one cell on one layer only; the cells' edges lie on whole
// millimetres, also left of and above the board's zero point; a via's count is the highest over the layers;
// the total adds every raise up; and the preconditions (in a build with them on).

#include "perfboard/solvers/PlaceMemory.hpp"

#include "HandBoards.hpp"

#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;
using perfboard::solvers::test::Mm;

constexpr std::size_t k_front = 0;
constexpr std::size_t k_back = 1;

// A point given in nm, for the cells' edges.
Point At(const std::int64_t xNm, const std::int64_t yNm)
{
    return {Nm(xNm), Nm(yNm)};
}

TEST(PlaceMemory, EveryCountStartsAtNothing)
{
    const PlaceMemory memory(2);
    EXPECT_EQ(memory.GetLayerCount(), 2U);
    EXPECT_EQ(memory.GetTotal(), 0);
    EXPECT_EQ(memory.CountAt(Mm(10, 5), k_front), 0U);
    EXPECT_EQ(memory.CountAt(Mm(-3, -7), k_back), 0U);
    EXPECT_EQ(memory.HighestAt(Mm(10, 5)), 0U);
}

TEST(PlaceMemory, ARaiseChangesOneCellOnOneLayerOnly)
{
    PlaceMemory memory(2);
    memory.Raise(Mm(10.3, 5.6), k_front);
    EXPECT_EQ(memory.CountAt(Mm(10.3, 5.6), k_front), 1U);
    EXPECT_EQ(memory.CountAt(Mm(10.9, 5.1), k_front), 1U) << "the same cell, another point in it";
    EXPECT_EQ(memory.CountAt(Mm(10.3, 5.6), k_back), 0U) << "the other layer";
    for (const Point& neighbour : {Mm(9.5, 5.5), Mm(11.5, 5.5), Mm(10.5, 4.5), Mm(10.5, 6.5), Mm(9.5, 4.5)}) {
        EXPECT_EQ(memory.CountAt(neighbour, k_front), 0U);
    }
    memory.Raise(Mm(10.0, 5.0), k_front);
    EXPECT_EQ(memory.CountAt(Mm(10.5, 5.5), k_front), 2U);
    EXPECT_EQ(memory.GetTotal(), 2);
}

TEST(PlaceMemory, TheCellsEdgesLieOnWholeMillimetres)
{
    PlaceMemory memory(1);
    memory.Raise(At(999'999, 0), k_front);
    EXPECT_EQ(memory.CountAt(At(0, 0), k_front), 1U);
    EXPECT_EQ(memory.CountAt(At(1'000'000, 0), k_front), 0U) << "1 mm is the next cell's first nm";

    // Left of the zero point: -1 nm is in the cell from -1 mm to 0, not in the one from 0 to 1 mm.
    PlaceMemory left(1);
    left.Raise(At(-1, 0), k_front);
    EXPECT_EQ(left.CountAt(At(0, 0), k_front), 0U);
    EXPECT_EQ(left.CountAt(At(-1'000'000, 0), k_front), 1U) << "-1 mm and -1 nm share a cell";
    EXPECT_EQ(left.CountAt(At(-1'000'001, 0), k_front), 0U);

    // The same along y.
    PlaceMemory above(1);
    above.Raise(At(0, -1), k_front);
    EXPECT_EQ(above.CountAt(At(0, 0), k_front), 0U);
    EXPECT_EQ(above.CountAt(At(0, -1'000'000), k_front), 1U);
}

TEST(PlaceMemory, IsSameCellFollowsTheSameEdges)
{
    EXPECT_TRUE(PlaceMemory::IsSameCell(At(0, 0), At(999'999, 999'999)));
    EXPECT_FALSE(PlaceMemory::IsSameCell(At(999'999, 0), At(1'000'000, 0)));
    EXPECT_FALSE(PlaceMemory::IsSameCell(At(-1, 0), At(0, 0)));
    EXPECT_TRUE(PlaceMemory::IsSameCell(At(-1'000'000, 0), At(-1, 0)));
    EXPECT_FALSE(PlaceMemory::IsSameCell(At(0, -1), At(0, 0)));
    EXPECT_FALSE(PlaceMemory::IsSameCell(At(0, 0), At(0, 1'000'000)));
}

TEST(PlaceMemory, AViaPaysTheHighestCountOverTheLayers)
{
    PlaceMemory memory(2);
    memory.Raise(Mm(3.5, 3.5), k_front);
    memory.Raise(Mm(3.5, 3.5), k_back);
    memory.Raise(Mm(3.5, 3.5), k_back);
    memory.Raise(Mm(3.5, 3.5), k_back);
    EXPECT_EQ(memory.HighestAt(Mm(3.5, 3.5)), 3U) << "the highest, not the sum (4)";
    EXPECT_EQ(memory.HighestAt(Mm(4.5, 3.5)), 0U);
    EXPECT_EQ(memory.GetTotal(), 4);
}

TEST(PlaceMemory, RaiseOnEveryLayerRaisesTheCellOnceOnEachLayer)
{
    PlaceMemory memory(4);
    memory.RaiseOnEveryLayer(Mm(7.2, 1.1));
    for (std::size_t layer = 0; layer < 4; ++layer) {
        EXPECT_EQ(memory.CountAt(Mm(7.2, 1.1), layer), 1U) << layer;
    }
    EXPECT_EQ(memory.GetTotal(), 4);
    EXPECT_EQ(memory.HighestAt(Mm(7.2, 1.1)), 1U);
}

TEST(PlaceMemory, ALayerTheMapDoesNotHaveCountsNothingWhenAsked)
{
    PlaceMemory memory(2);
    memory.RaiseOnEveryLayer(Mm(1, 1));
    EXPECT_EQ(memory.CountAt(Mm(1, 1), 2), 0U);
    EXPECT_EQ(memory.CountAt(Mm(1, 1), 63), 0U);
    EXPECT_EQ(memory.CountAt(Mm(1, 1), 64),
              0U); // past the key's 6 bits: still nothing, no other cell's count
}

// The preconditions are PB_PRECONDITION: on only in a Debug build (core/Contracts.hpp). The tests' build is
// Release, so there this test is skipped.
TEST(PlaceMemoryDeathTest, BrokenInputStopsTheProgram)
{
#ifdef NDEBUG
    GTEST_SKIP() << "Release build: PB_PRECONDITION is off";
#endif
    EXPECT_DEATH(static_cast<void>(PlaceMemory(0)), "1 to 64 copper layers");
    EXPECT_DEATH(static_cast<void>(PlaceMemory(65)), "1 to 64 copper layers");
    EXPECT_DEATH(
        {
            PlaceMemory memory(2);
            memory.Raise(Mm(1, 1), 2);
        },
        "a layer the map doesn't have");
}

} // namespace
