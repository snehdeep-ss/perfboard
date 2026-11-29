// NetTrees (M7-T4): which pairs of pads a route must join. Each net's pads are joined by a shortest tree
// (Prim's, from the net's first pad in model order, ties to the lower pad index), net by net in the model's
// net order (by name): one connection per pad but the first, so a net of n pads gives n - 1 (the count
// Session::Route reports). The same model gives the same list in every process. No KiCad.
//
// Until the global router plans the order (M7-T9 to T11), the drawing step takes the connections in this
// order.

#pragma once

#include "perfboard/model/Board.hpp"

#include <vector>

namespace perfboard::solvers {

struct Connection
{
    model::NetIndex net;
    model::PadIndex from; // the pad already in the tree
    model::PadIndex to;   // the pad the tree reaches with it

    bool operator==(const Connection&) const = default;
};

// Every net with two or more pads, by net index; within a net, in the order Prim's tree adds them. Distances
// are straight lines between the pads' board positions (KiCad's pad anchors), compared exactly as whole
// squared nanometres. Ties: the next pad is the lower one in the net's pad list (model order), and its parent
// the tree pad added first. Two pads of one net more than 2.1 m apart on an axis are a bug
// (PB_ASSERT_ALWAYS): no board is that big.
[[nodiscard]] std::vector<Connection> NetTrees(const model::Board& board);

} // namespace perfboard::solvers
