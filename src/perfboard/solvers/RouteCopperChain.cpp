// RouteCopper's "joined" walk, the chain between two pads and the split of a track at a join
// (RouteCopper.hpp), apart from the store's other changes (RouteCopper.cpp) to keep both files short.

#include "perfboard/core/Contracts.hpp"
#include "perfboard/solvers/RouteCopper.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace perfboard::solvers {

namespace {

constexpr std::uint32_t k_notReached = std::numeric_limits<std::uint32_t>::max();

std::int64_t LengthNm(const SearchCopper& track) noexcept
{
    const double x = static_cast<double>((track.b.x - track.a.x).GetValue());
    const double y = static_cast<double>((track.b.y - track.a.y).GetValue());
    return std::llround(std::hypot(x, y));
}

} // namespace

bool RouteCopper::AreJoined(const model::PadIndex from, const model::PadIndex to) const
{
    return Walk(from, to, nullptr);
}

std::optional<CopperChain> RouteCopper::FindChain(const model::PadIndex from, const model::PadIndex to) const
{
    std::vector<std::uint32_t> cameFrom;
    if (!Walk(from, to, &cameFrom)) {
        return std::nullopt;
    }
    const auto pieceCount = static_cast<std::uint32_t>(m_pieces.size());
    CopperChain chain;
    for (std::uint32_t node = cameFrom[pieceCount + to.value]; node != pieceCount + from.value;
         node = cameFrom[node]) {
        if (node >= pieceCount) {
            continue; // a pad on the way
        }
        chain.pieces.push_back(PieceId{node});
        if (m_pieces[node].kind == CopperKind::k_Via) {
            ++chain.vias;
        } else {
            chain.lengthNm += LengthNm(m_pieces[node]);
        }
    }
    std::ranges::reverse(chain.pieces);
    return chain;
}

// Breadth first over pieces and pads (a pad's node is the piece count plus its index), from pad `from`, the
// neighbours in ascending order: so the first way found to `to` is the shortest, through the lowest numbers.
bool RouteCopper::Walk(const model::PadIndex from, const model::PadIndex to,
                       std::vector<std::uint32_t>* cameFrom) const
{
    PB_PRECONDITION(from.value < m_padPieces.size() && to.value < m_padPieces.size(),
                    "RouteCopper: no such pad");
    const auto pieceCount = static_cast<std::uint32_t>(m_pieces.size());
    std::vector<std::uint32_t> reachedFrom(pieceCount + m_padPieces.size(), k_notReached);
    std::vector<std::uint32_t> queue{pieceCount + from.value};
    reachedFrom[queue.front()] = queue.front();
    const std::uint32_t goal = pieceCount + to.value;
    bool isReached = from == to;
    for (std::size_t next = 0; next < queue.size() && !isReached; ++next) {
        const std::uint32_t node = queue[next];
        const auto visit = [&](const std::uint32_t neighbour) {
            if (reachedFrom[neighbour] == k_notReached) {
                reachedFrom[neighbour] = node;
                queue.push_back(neighbour);
                isReached = isReached || neighbour == goal;
            }
        };
        if (node >= pieceCount) {
            std::ranges::for_each(m_padPieces[node - pieceCount], visit);
            continue;
        }
        std::ranges::for_each(m_touching[node], visit);
        for (const std::uint32_t pad : m_touchingPads[node]) {
            visit(pieceCount + pad);
        }
    }
    if (cameFrom != nullptr) {
        *cameFrom = std::move(reachedFrom);
    }
    return isReached;
}

// Breadth first as Walk, with no pad to stop at: everything copper joins to `pad`.
std::vector<std::uint8_t> RouteCopper::LiveJoinedTo(const model::PadIndex pad) const
{
    PB_PRECONDITION(pad.value < m_padPieces.size(), "RouteCopper: no such pad");
    const auto pieceCount = static_cast<std::uint32_t>(m_pieces.size());
    std::vector<std::uint8_t> isReached(pieceCount + m_padPieces.size(), 0);
    std::vector<std::uint32_t> queue{pieceCount + pad.value};
    isReached[queue.front()] = 1;
    for (std::size_t next = 0; next < queue.size(); ++next) {
        const std::uint32_t node = queue[next];
        const auto visit = [&](const std::uint32_t neighbour) {
            if (isReached[neighbour] == 0) {
                isReached[neighbour] = 1;
                queue.push_back(neighbour);
            }
        };
        if (node >= pieceCount) {
            std::ranges::for_each(m_padPieces[node - pieceCount], visit);
            continue;
        }
        std::ranges::for_each(m_touching[node], visit);
        for (const std::uint32_t other : m_touchingPads[node]) {
            visit(pieceCount + other);
        }
    }
    std::vector<std::uint8_t> live;
    live.reserve(m_liveIds.size());
    for (const PieceId piece : m_liveIds) {
        live.push_back(isReached[piece.value]);
    }
    return live;
}

std::array<PieceId, 2> RouteCopper::Split(const PieceId track, const model::Point& at)
{
    PB_PRECONDITION(IsIn(track) && m_pieces[track.value].kind == CopperKind::k_Track,
                    "RouteCopper::Split: a track in the store");
    const SearchCopper whole = m_pieces[track.value]; // a copy: Add may move the list
    if (at == whole.a || at == whole.b) {
        return {track, track};
    }
    const std::uint32_t connection = m_connection[track.value];
    Remove(track);
    SearchCopper first = whole;
    first.b = at;
    SearchCopper second = whole;
    second.a = at;
    return {Add(first, connection), Add(second, connection)};
}

} // namespace perfboard::solvers
