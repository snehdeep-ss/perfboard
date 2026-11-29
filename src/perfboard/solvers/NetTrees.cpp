#include "perfboard/solvers/NetTrees.hpp"

#include "perfboard/core/Contracts.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <span>
#include <vector>

namespace perfboard::solvers {

namespace {

// Pads this far apart on an axis or more would overflow the squared distance: 2^31 nm, about 2.1 m.
constexpr std::int64_t k_maxSpanNm = std::int64_t{1} << 31;

std::int64_t DistanceSquared(const model::Point& a, const model::Point& b)
{
    const std::int64_t dx = a.x.GetValue() - b.x.GetValue();
    const std::int64_t dy = a.y.GetValue() - b.y.GetValue();
    PB_ASSERT_ALWAYS(std::llabs(dx) < k_maxSpanNm && std::llabs(dy) < k_maxSpanNm,
                     "NetTrees: two pads of one net are over 2.1 m apart");
    return (dx * dx) + (dy * dy); // each square below 2^62, so the sum fits
}

// One net's tree, appended to `connections`: Prim's, from the net's first pad. The next pad is the one
// nearest to the tree (ties to the lower place in the net's pad list, which is model order); its parent is
// the tree pad nearest to it (ties to the one added first).
void AddNetTree(const model::Board& board, const model::NetIndex net, std::vector<Connection>& connections)
{
    const std::span<const std::uint32_t> pads = board.GetNetPads(net);
    const std::size_t count = pads.size();
    if (count < 2) {
        return;
    }
    std::vector<model::Point> positions;
    positions.reserve(count);
    for (const std::uint32_t pad : pads) {
        positions.push_back(board.GetBoardPosition({pad}));
    }
    std::vector<bool> isInTree(count, false);
    std::vector<std::int64_t> best(count, std::numeric_limits<std::int64_t>::max());
    std::vector<std::size_t> parent(count, 0);
    std::size_t added = 0; // the pad added last; the first is pad 0
    isInTree[0] = true;
    for (std::size_t step = 1; step < count; ++step) {
        std::size_t pick = count;
        for (std::size_t i = 0; i < count; ++i) {
            if (isInTree[i]) {
                continue;
            }
            const std::int64_t distance = DistanceSquared(positions[added], positions[i]);
            if (distance < best[i]) {
                best[i] = distance;
                parent[i] = added;
            }
            if (pick == count || best[i] < best[pick]) {
                pick = i;
            }
        }
        isInTree[pick] = true;
        added = pick;
        connections.push_back({net, {pads[parent[pick]]}, {pads[pick]}});
    }
}

} // namespace

std::vector<Connection> NetTrees(const model::Board& board)
{
    std::vector<Connection> connections;
    for (std::uint32_t net = 0; net < board.NetCount(); ++net) {
        AddNetTree(board, {net}, connections);
    }
    return connections;
}

} // namespace perfboard::solvers
