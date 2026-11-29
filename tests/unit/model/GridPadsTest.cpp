// model GridPads (L1-T4): the "BGA-class parts" rule of the warnings at open. A ball grid's inner pads are
// under the body; a QFN's edge pads, a thermal pad cut in pieces, a through-hole header and two staggered
// rows of a USB-C socket are not BGA-class.

#include "perfboard/model/GridPads.hpp"

#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;

constexpr std::int64_t k_umNm = 1'000;

GridPad Pad(const std::int64_t xUm, const std::int64_t yUm, const std::int32_t net,
            const bool isSurface = true)
{
    return GridPad{Point{Nm(xUm * k_umNm), Nm(yUm * k_umNm)}, isSurface, net};
}

struct GridSize
{
    int rows = 0;
    int columns = 0;
};

// A ball grid of `size` at 0.8 mm, each ball on a net of its own.
std::vector<GridPad> BallGrid(const GridSize size, const bool isSurface = true)
{
    std::vector<GridPad> pads;
    for (int row = 0; row < size.rows; ++row) {
        for (int column = 0; column < size.columns; ++column) {
            pads.push_back(Pad(std::int64_t{column} * 800, std::int64_t{row} * 800,
                               (row * size.columns) + column, isSurface));
        }
    }
    return pads;
}

TEST(GridPadsTest, ABallGridsInnerPadsAreUnderTheBody)
{
    EXPECT_EQ(CountPadsUnder(BallGrid({4, 4})), (PadsUnder{4, 4}));
    EXPECT_TRUE(CountPadsUnder(BallGrid({4, 4})).IsBgaClass());
    EXPECT_EQ(CountPadsUnder(BallGrid({5, 7})), (PadsUnder{15, 15}));
    // One inner ball (3 by 3) is not enough.
    EXPECT_EQ(CountPadsUnder(BallGrid({3, 3})), (PadsUnder{1, 1}));
    EXPECT_FALSE(CountPadsUnder(BallGrid({3, 3})).IsBgaClass());
}

TEST(GridPadsTest, PadsOfOneNetCountOnceAndPadsWithNoNetNotAtAll)
{
    std::vector<GridPad> pads = BallGrid({4, 4});
    pads[5].net = 100; // the four inner balls: (1,1), (1,2), (2,1), (2,2)
    pads[6].net = 100;
    EXPECT_EQ(CountPadsUnder(pads), (PadsUnder{4, 3}));
    EXPECT_FALSE(CountPadsUnder(pads).IsBgaClass());
    pads[9].net = -1;
    EXPECT_EQ(CountPadsUnder(pads), (PadsUnder{4, 2}));
}

// An LGA with 5 pads under it: 2 on GND and 3 unconnected pins (the caller gives those -1: no other pad is on
// their nets). One way out, not BGA-class.
TEST(GridPadsTest, UnconnectedPinsUnderTheBodyNeedNoWayOut)
{
    std::vector<GridPad> pads = BallGrid({3, 7}); // the middle row's 5 inner pads, 8 to 12
    for (std::size_t i = 8; i <= 12; ++i) {
        pads[i].net = i < 10 ? 100 : -1;
    }
    EXPECT_EQ(CountPadsUnder(pads), (PadsUnder{5, 1}));
    EXPECT_FALSE(CountPadsUnder(pads).IsBgaClass());
}

TEST(GridPadsTest, DrilledPadsNeverCount)
{
    // A 3-row through-hole header (VME's DIN 41612): every pin on every layer.
    EXPECT_EQ(CountPadsUnder(BallGrid({3, 32}, false)), (PadsUnder{0, 0}));
    // A 4 by 4 grid whose outer ring is drilled: the four surface pads inside have no neighbour that counts.
    std::vector<GridPad> pads = BallGrid({4, 4});
    for (std::size_t i = 0; i < pads.size(); ++i) {
        pads[i].isSurface = i == 5 || i == 6 || i == 9 || i == 10;
    }
    EXPECT_EQ(CountPadsUnder(pads), (PadsUnder{0, 0}));
}

// A QFN-20 (5 pads a side at 0.5 mm, odd, so a side pad lines up with the centre) and its thermal pad on GND.
std::vector<GridPad> Qfn20()
{
    std::vector<GridPad> pads;
    std::int32_t net = 0;
    for (const std::int64_t along : {-1000, -500, 0, 500, 1000}) {
        pads.push_back(Pad(along, -2500, net++)); // top
        pads.push_back(Pad(along, 2500, net++));  // bottom
        pads.push_back(Pad(-2500, along, net++)); // left
        pads.push_back(Pad(2500, along, net++));  // right
    }
    return pads;
}

TEST(GridPadsTest, AQfnsThermalPadIsOneWayOut)
{
    constexpr std::int32_t k_gnd = 50;
    std::vector<GridPad> pads = Qfn20();
    EXPECT_EQ(CountPadsUnder(pads), (PadsUnder{0, 0}));
    std::vector<GridPad> whole = pads;
    whole.push_back(Pad(0, 0, k_gnd));
    EXPECT_EQ(CountPadsUnder(whole), (PadsUnder{1, 1}));
    // The thermal pad cut in 3 by 3 pieces, all on GND: 9 pads under the body, one net.
    for (const std::int64_t x : {-1000, 0, 1000}) {
        for (const std::int64_t y : {-1000, 0, 1000}) {
            pads.push_back(Pad(x, y, k_gnd));
        }
    }
    EXPECT_EQ(CountPadsUnder(pads), (PadsUnder{9, 1}));
    EXPECT_FALSE(CountPadsUnder(pads).IsBgaClass());
}

TEST(GridPadsTest, TwoStaggeredRowsAndShellPinsAreNotAGrid)
{
    // A USB-C socket: 12 pads in a row, 12 more offset by half a pitch behind them, four drilled shell pins.
    std::vector<GridPad> pads;
    for (std::int32_t i = 0; i < 12; ++i) {
        pads.push_back(Pad(-2750 + (i * 500), 0, i));
        pads.push_back(Pad(-2500 + (i * 500), 700, 12 + i));
    }
    for (const std::int64_t x : {-4300, 4300}) {
        pads.push_back(Pad(x, -1000, 30, false));
        pads.push_back(Pad(x, 3000, 30, false));
    }
    EXPECT_EQ(CountPadsUnder(pads), (PadsUnder{0, 0}));
}

TEST(GridPadsTest, PadsInLineWithin1UmAndNoFurther)
{
    std::vector<GridPad> pads = BallGrid({4, 4});
    for (std::size_t i = 0; i < pads.size(); i += 2) { // KiCad's rounding: a nanometre or so
        pads[i].lib.x = pads[i].lib.x + Nm(1);
        pads[i].lib.y = pads[i].lib.y - Nm(1);
    }
    EXPECT_EQ(CountPadsUnder(pads), (PadsUnder{4, 4}));
    std::vector<GridPad> broken = BallGrid({4, 4});
    for (std::size_t i = 0; i < broken.size(); i += 2) { // 2 um off: no longer in line
        broken[i].lib.y = broken[i].lib.y + Nm(2 * k_umNm);
    }
    EXPECT_EQ(CountPadsUnder(broken), (PadsUnder{0, 0}));
}

} // namespace
