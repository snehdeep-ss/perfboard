#include "perfboard/model/Wirelength.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Pose.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace perfboard::model {

namespace {

// A box that grows point by point.
struct Extent
{
    std::int64_t minX = std::numeric_limits<std::int64_t>::max();
    std::int64_t minY = std::numeric_limits<std::int64_t>::max();
    std::int64_t maxX = std::numeric_limits<std::int64_t>::lowest();
    std::int64_t maxY = std::numeric_limits<std::int64_t>::lowest();
    int count = 0;

    void Add(const Point& p) noexcept
    {
        minX = std::min(minX, p.x.GetValue());
        minY = std::min(minY, p.y.GetValue());
        maxX = std::max(maxX, p.x.GetValue());
        maxY = std::max(maxY, p.y.GetValue());
        ++count;
    }

    [[nodiscard]] core::Nm HalfPerimeter() const noexcept
    {
        return count < 2 ? core::Nm(0) : core::Nm((maxX - minX) + (maxY - minY));
    }
};

// The board position of a pad if its part were at `pose`, flipped to the other side if `isFlipped`.
Point MovedPad(const Board& board, const PadIndex pad, const SearchPose& pose, const bool isFlipped) noexcept
{
    const Point lib = board.GetLibPosition(pad);
    return ApplySearch(isFlipped ? FlipLib(lib) : lib, pose);
}

// 128-bit unsigned integers (a GCC and Clang extension; `__extension__` keeps -Wpedantic quiet), for KiCad's
// wide path.
__extension__ using Uint128 = unsigned __int128;

// KiCad's RoundedHypotWide (libs/kimath/src/math/util.cpp): the floor root bit by bit in 128 bits, then the
// same rounding test as the narrow path.
std::uint64_t RoundedHypotWide(const std::uint64_t dx, const std::uint64_t dy) noexcept
{
    const Uint128 n = Uint128{dx} * dx + Uint128{dy} * dy;
    std::uint64_t root = 0;
    for (int bit = 63; bit >= 0; --bit) {
        const std::uint64_t candidate = root | (std::uint64_t{1} << bit);
        if (Uint128{candidate} * candidate <= n) {
            root = candidate;
        }
    }
    return root + (n - Uint128{root} * root > Uint128{root} ? 1 : 0);
}

std::uint64_t IntegerSqrt(const std::uint64_t n) noexcept
{
    auto root = static_cast<std::uint64_t>(std::sqrt(static_cast<double>(n)));
    while (root * root > n) {
        --root;
    }
    while ((root + 1) * (root + 1) <= n) {
        ++root;
    }
    return root;
}

} // namespace

void ComputeSearchPadPositions(const Board& board, const std::span<Point> out) noexcept
{
    PB_PRECONDITION(out.size() == board.PadCount(), "ComputeSearchPadPositions: one point per pad");
    for (std::uint32_t pad = 0; pad < board.PadCount(); ++pad) {
        const PartIndex part = board.GetPart({pad});
        out[pad] = ApplySearch(board.GetLibPosition({pad}), board.GetPose(part));
    }
}

core::Nm NetHpwl(const Board& board, const std::span<const Point> pads, const NetIndex net) noexcept
{
    PB_PRECONDITION(pads.size() == board.PadCount(), "NetHpwl: one point per pad");
    Extent extent;
    for (const std::uint32_t pad : board.GetNetPads(net)) {
        extent.Add(pads[pad]);
    }
    return extent.HalfPerimeter();
}

core::Nm TotalHpwl(const Board& board, const std::span<const Point> pads) noexcept
{
    core::Nm total(0);
    for (std::uint32_t net = 0; net < board.NetCount(); ++net) {
        total += NetHpwl(board, pads, {net});
    }
    return total;
}

core::Nm HpwlChange(const Board& board, const std::span<const Point> pads, const PartIndex part,
                    const SearchPose& pose, const bool isBottom) noexcept
{
    PB_PRECONDITION(pads.size() == board.PadCount(), "HpwlChange: one point per pad");
    // A part's pads are one block, so a pad is the part's if it falls in it (no board call per pad: the
    // search's hot loop).
    const std::uint32_t firstPad = board.GetFirstPad(part).value;
    const std::uint32_t padCount = board.GetPadCount(part);
    const bool isFlipped = isBottom != board.IsBottom(part);
    core::Nm change(0);
    for (const std::uint32_t net : board.GetPartNets(part)) {
        Extent before;
        Extent after;
        for (const std::uint32_t pad : board.GetNetPads({net})) {
            before.Add(pads[pad]);
            after.Add(pad - firstPad < padCount ? MovedPad(board, {pad}, pose, isFlipped) : pads[pad]);
        }
        change += after.HalfPerimeter() - before.HalfPerimeter();
    }
    return change;
}

core::Nm RoundedDistance(const Point a, const Point b) noexcept
{
    const std::uint64_t dx = static_cast<std::uint64_t>(std::abs((a.x - b.x).GetValue()));
    const std::uint64_t dy = static_cast<std::uint64_t>(std::abs((a.y - b.y).GetValue()));
    constexpr std::uint64_t k_narrowMax = 3'037'000'499ULL; // floor(sqrt(2^63 - 1)): both squares fit
    if (dx > k_narrowMax || dy > k_narrowMax) {
        return core::Nm(static_cast<std::int64_t>(RoundedHypotWide(dx, dy)));
    }
    const std::uint64_t n = dx * dx + dy * dy;
    const std::uint64_t root = IntegerSqrt(n);
    return core::Nm(static_cast<std::int64_t>(root + (n - root * root > root ? 1 : 0))); // n >= (root + ½)²
}

// Prim's algorithm on the complete graph: the same total as KiCad's Kruskal on the Delaunay edges.
core::Nm SpanningTreeLength(const std::span<const Point> points)
{
    if (points.size() < 2) {
        return core::Nm(0);
    }
    constexpr std::int64_t k_far = std::numeric_limits<std::int64_t>::max();
    std::vector<std::int64_t> nearest(points.size(), k_far); // to the tree so far
    std::vector<bool> isInTree(points.size(), false);
    std::size_t next = 0;
    std::int64_t total = 0;
    for (std::size_t added = 0; added < points.size(); ++added) {
        isInTree[next] = true;
        total += nearest[next] == k_far ? 0 : nearest[next];
        std::size_t best = next;
        std::int64_t bestLength = k_far;
        for (std::size_t i = 0; i < points.size(); ++i) {
            if (isInTree[i]) {
                continue;
            }
            nearest[i] = std::min(nearest[i], RoundedDistance(points[next], points[i]).GetValue());
            if (nearest[i] < bestLength) {
                bestLength = nearest[i];
                best = i;
            }
        }
        next = best;
    }
    return core::Nm(total);
}

} // namespace perfboard::model
