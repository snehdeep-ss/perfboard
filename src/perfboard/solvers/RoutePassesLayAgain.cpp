// RoutePasses' "drawn again at once" (RoutePasses.hpp; M7b-T12, the M7b plan's "T12 rule, part 2", A), apart
// from the passes themselves (RoutePasses.cpp) to keep both files short: the way a connection's copper ran
// before a take-out, and the one try that draws an opened connection again along it.

#include "perfboard/solvers/RoutePasses.hpp"
#include "perfboard/solvers/RoutePieces.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::solvers {

namespace {

// The square of the distance between two points, in nm² (doubles: only compared).
double SquareApart(const model::Point& one, const model::Point& other) noexcept
{
    const auto dx = static_cast<double>((one.x - other.x).GetValue());
    const auto dy = static_cast<double>((one.y - other.y).GetValue());
    return (dx * dx) + (dy * dy);
}

// The way a chain of copper runs from its connection's first pad to its last: each piece end to end, the
// nearer end first.
std::vector<model::Point> WayAlong(const CopperChain& chain, const Connection& pads, const RouteCopper& store,
                                   const model::Board& board)
{
    std::vector<model::Point> way = {board.GetBoardPosition(pads.from)};
    for (const PieceId id : chain.pieces) {
        const SearchCopper& piece = store.GetPiece(id);
        const bool isForward = SquareApart(way.back(), piece.a) <= SquareApart(way.back(), piece.b);
        way.push_back(isForward ? piece.a : piece.b);
        if (piece.kind == CopperKind::k_Track) {
            way.push_back(isForward ? piece.b : piece.a);
        }
    }
    way.push_back(board.GetBoardPosition(pads.to));
    return way;
}

} // namespace

// For every joined connection of the nets `inWay`'s pieces belong to: the way its copper runs now, from its
// first pad to its last (each piece of its chain end to end, the nearer end first), and that chain's vias.
// Asked before a take-out, while the copper is still in the store: which of these connections the take-out
// opens is only known after it.
std::vector<RoutePasses::OldWay> RoutePasses::OldWaysOf(const std::vector<PieceId>& inWay) const
{
    std::vector<std::uint32_t> nets;
    for (const PieceId id : inWay) {
        const std::uint32_t net = m_store->GetPiece(id).net.value_or(model::NetIndex{}).value;
        if (std::ranges::find(nets, net) == nets.end()) {
            nets.push_back(net);
        }
    }
    std::vector<OldWay> old;
    for (const std::uint32_t net : nets) {
        for (const std::uint32_t c : m_netConnections[net]) {
            const Connection& pads = m_job.connections[c];
            const std::optional<CopperChain> chain =
                m_isDone[c] != 0 ? m_store->FindChain(pads.from, pads.to) : std::nullopt;
            if (!chain) {
                continue;
            }
            old.push_back({c, WayAlong(*chain, pads, *m_store, *m_board), chain->vias});
        }
    }
    return old;
}

// One try to draw an opened connection again at once (the header): in the passes' window round its old way,
// every other net's copper a wall, nothing taken out, by the same search and the same exact check as a try.
// Kept if none of its copper is loose, its pads are joined, and the copper between its pads has no more vias
// than before the take-out; then the connection is done. If not, the store is as before. A connection that
// copper joins already (a try just before joined it) is drawn again with no search. The watcher is told with
// `told`.
bool RoutePasses::LayAgain(const OldWay& old, const TryMark told)
{
    const std::uint32_t c = old.connection;
    const Connection& pads = m_job.connections[c];
    if (m_store->AreJoined(pads.from, pads.to)) {
        m_isDone[c] = 1;
        Tell(c, told, TryOutcome::k_LaidAgain, nullptr, 0);
        return true;
    }
    // A bare pad at whose centre point no track can end now (a wall, or another net's copper, too near): no
    // path could be written, as in the first pass.
    const auto roomAt = [this, c](const model::PadIndex pad) {
        return m_store->IsPadBare(pad) ? RoomAt(c, pad, true) : LegRoom::k_Open;
    };
    if (std::max(roomAt(pads.from), roomAt(pads.to)) != LegRoom::k_Open) {
        Tell(c, told, TryOutcome::k_NotLaidAgain, nullptr, 0);
        return false;
    }
    const CopperMark mark = m_store->Save();
    std::vector<SearchCopper> closed = m_closed[c];
    const std::vector<std::int64_t> walls = Prices(pads.net, 0);
    for (std::int32_t refusals = 0; refusals < k_refusalsPerTry; ++refusals) {
        const std::optional<FoundPath> path =
            Find({c, k_passReachNm, m_job.layers, old.way, closed}, walls, nullptr);
        if (!path || path->corners.size() < 2) {
            Tell(c, told, TryOutcome::k_NotLaidAgain, nullptr, refusals);
            return false;
        }
        const FoundPath& found = *path;
        std::vector<SearchCopper> pieces = PathCopper(found, pads, *m_board, *m_facts);
        DropCopperAlreadyThere(pieces);
        const CopperInWay inWay = FindCopperInWay(pieces, *m_store, *m_facts);
        if (IsRefused(pieces, true, inWay.others, inWay.hasOwnViaClash)) {
            CloseRefused(c, pieces, told, true, found, closed); // told with the try's own pass (B418)
            continue;
        }
        SplitAtJoins(JoinsOf(found), found);
        std::vector<PieceId> written;
        written.reserve(pieces.size());
        for (const SearchCopper& piece : pieces) {
            written.push_back(m_store->Add(piece, c));
        }
        const std::optional<CopperChain> now = m_store->FindChain(pads.from, pads.to);
        const bool isLaid =
            now.has_value() && now->vias <= old.vias &&
            std::ranges::none_of(written, [this](const PieceId id) { return m_store->IsLoose(id); });
        if (isLaid) {
            m_isDone[c] = 1;
            Settle(pads.net.value);
        } else {
            m_store->PutBack(mark);
        }
        Tell(c, told, isLaid ? TryOutcome::k_LaidAgain : TryOutcome::k_NotLaidAgain, &found, refusals, {},
             isLaid ? std::span<const PieceId>(written) : std::span<const PieceId>());
        return isLaid;
    }
    Tell(c, told, TryOutcome::k_NotLaidAgain, nullptr, k_refusalsPerTry);
    return false;
}

// After a kept try of a pass: each connection it opened gets its one try to be drawn again at once, in the
// plan's order. Those drawn again leave `opened` (the others wait for their turn in the pass, as before).
void RoutePasses::LayOpenedAgain(std::vector<std::uint32_t>& opened, const std::span<const OldWay> old,
                                 const std::int32_t pass)
{
    std::vector<std::uint32_t> laid;
    for (const std::uint32_t c : InOrder(opened)) {
        const auto way = std::ranges::find(old, c, &OldWay::connection);
        if (way == old.end()) {
            continue; // (every opened connection was joined before the take-out, so it has an old way)
        }
        ++m_counts.layAgainTries;
        if (LayAgain(*way, {pass, TryMove::k_LayAgain})) {
            ++m_counts.laidAgain;
            laid.push_back(c);
        }
    }
    std::erase_if(opened,
                  [&laid](const std::uint32_t c) { return std::ranges::find(laid, c) != laid.end(); });
}

} // namespace perfboard::solvers
