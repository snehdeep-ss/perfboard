// NetTrees (M7-T4): each net's pads joined by a shortest tree, in a fixed order.

#include "perfboard/solvers/NetTrees.hpp"

#include "HandBoards.hpp"
#include "perfboard/model/BoardBuilder.hpp"

#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

using perfboard::model::BoardBuilder;
using perfboard::solvers::Connection;
using perfboard::solvers::NetTrees;
using perfboard::solvers::test::AddTwoPadPart;
using perfboard::solvers::test::Part;

// Parts in a row along x, each with its left pad on net 0 ("A") and its right pad on net 1 ("B"); a part's
// pads sit 0.5 mm either side of its centre (2 mm courtyard).
TEST(NetTrees, ARowIsJoinedNeighbourToNeighbour)
{
    BoardBuilder builder({"A", "B"});
    for (const double x : {0.0, 10.0, 20.0}) {
        AddTwoPadPart(builder, Part("P" + std::to_string(static_cast<int>(x)), x, 0.0), 0, 1);
    }
    const auto board = builder.Build();
    const std::vector<Connection> connections = NetTrees(board);
    // Net A: pads 0, 2, 4 (the left pads); net B: pads 1, 3, 5. Each net: 3 pads, 2 connections, neighbours.
    const std::vector<Connection> expected = {
        {{0}, {0}, {2}}, {{0}, {2}, {4}}, {{1}, {1}, {3}}, {{1}, {3}, {5}}};
    EXPECT_EQ(connections, expected);
}

// The tree reaches from whichever pad of the tree is nearest, not only from the last one added.
TEST(NetTrees, TheNearestTreePadIsTheParent)
{
    BoardBuilder builder({"A"});
    // Left pads on net A at x = -0.5, 9.5 and 1.5 mm (parts at 0, 10 and 2 mm); right pads have no net.
    AddTwoPadPart(builder, Part("P0", 0.0, 0.0), 0, std::nullopt);
    AddTwoPadPart(builder, Part("P10", 10.0, 0.0), 0, std::nullopt);
    AddTwoPadPart(builder, Part("P2", 2.0, 0.0), 0, std::nullopt);
    const auto board = builder.Build();
    // From pad 0 (x -0.5): the nearest is pad 4 (x 1.5); then pad 2 (x 9.5) is nearest to pad 4.
    const std::vector<Connection> expected = {{{0}, {0}, {4}}, {{0}, {4}, {2}}};
    EXPECT_EQ(NetTrees(board), expected);
}

// Equal distances go to the lower pad index, so the list never depends on anything but the model.
TEST(NetTrees, TiesGoToTheLowerPadAndRepeat)
{
    BoardBuilder builder({"A"});
    AddTwoPadPart(builder, Part("M", 0.0, 0.0), 0, std::nullopt);  // pad 0 at x -0.5
    AddTwoPadPart(builder, Part("R", 5.0, 0.0), 0, std::nullopt);  // pad 2 at x 4.5: 5 mm away
    AddTwoPadPart(builder, Part("L", -5.0, 0.0), 0, std::nullopt); // pad 4 at x -5.5: 5 mm away too
    const auto board = builder.Build();
    const std::vector<Connection> first = NetTrees(board);
    ASSERT_EQ(first.size(), 2U);
    EXPECT_EQ(first[0].to.value, 2U) << "a tie goes to the lower pad index";
    EXPECT_EQ(NetTrees(board), first);
}

// A net with one pad, or none, needs no connection.
TEST(NetTrees, LonePadsNeedNothing)
{
    BoardBuilder builder({"A", "B"});
    AddTwoPadPart(builder, Part("P", 0.0, 0.0), 0, 1);
    EXPECT_TRUE(NetTrees(builder.Build()).empty());
}

} // namespace
