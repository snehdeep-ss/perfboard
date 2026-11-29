// RoutePasses' checks round a try (RoutePasses.hpp), apart from the passes themselves (RoutePasses.cpp) to
// keep both files short: the exact check and which pieces failed it, the room for a leg at a pad's centre
// point, the copper joined to a connection's pads (join anywhere), and the split of a track where a path
// joins its middle.

#include "perfboard/core/Contracts.hpp"
#include "perfboard/solvers/RoutePasses.hpp"
#include "perfboard/solvers/RoutePieces.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace perfboard::solvers {

namespace {

// The other piece of a two-piece leg (RoutePieces.hpp) that `piece` is one piece of, among `pieces`: the
// axis piece's step or the step's axis piece, at the first pad (centre point `first`, the path's first
// corner) or at the last. Nothing if `piece` is no such piece, or its partner isn't among them.
std::optional<SearchCopper> LegPartner(const SearchCopper& piece, const std::span<const SearchCopper> pieces,
                                       const FoundPath& path, const Connection& pads,
                                       const model::Board& board)
{
    const model::Point first = board.GetBoardPosition(pads.from);
    const model::Point last = board.GetBoardPosition(pads.to);
    const model::Point firstCorner = path.corners.front().at;
    const model::Point lastCorner = path.corners.back().at;
    // What the partner's two ends must be.
    std::optional<std::pair<model::Point, model::Point>> ends;
    if (piece.kind != CopperKind::k_Track) {
        return std::nullopt;
    }
    if (piece.a == first && !(piece.b == firstCorner)) {
        ends = {piece.b, firstCorner}; // the first leg's axis piece: its step
    } else if (piece.b == firstCorner && !(piece.a == first)) {
        ends = {first, piece.a}; // the first leg's step: its axis piece
    } else if (piece.b == last && !(piece.a == lastCorner)) {
        ends = {lastCorner, piece.a}; // the last leg's axis piece: its step
    } else if (piece.a == lastCorner && !(piece.b == last)) {
        ends = {piece.b, last}; // the last leg's step: its axis piece
    }
    if (!ends) {
        return std::nullopt;
    }
    const auto partner = std::ranges::find_if(pieces, [&](const SearchCopper& other) {
        return other.kind == CopperKind::k_Track && other.layer == piece.layer && other.a == ends->first &&
               other.b == ends->second;
    });
    return partner != pieces.end() ? std::optional<SearchCopper>(*partner) : std::nullopt;
}

// Whether `at` lies on `track`'s centre line, strictly between its ends (whole numbers: exact).
bool IsInsideTrack(const SearchCopper& track, const model::Point& at) noexcept
{
    const std::int64_t dx = (track.b.x - track.a.x).GetValue();
    const std::int64_t dy = (track.b.y - track.a.y).GetValue();
    const std::int64_t px = (at.x - track.a.x).GetValue();
    const std::int64_t py = (at.y - track.a.y).GetValue();
    const std::int64_t along = (px * dx) + (py * dy);
    return px * dy == py * dx && along > 0 && along < (dx * dx) + (dy * dy);
}

} // namespace

// The exact check (the header): the board's walls; where other nets' copper is a wall (`isCopperAWall`), any
// other net's piece too near; always, a new via's hole too near a via of its own net.
bool RoutePasses::IsRefused(const std::span<const SearchCopper> pieces, const bool isCopperAWall,
                            const std::vector<PieceId>& inWay, const bool hasOwnViaClash)
{
    std::int64_t* reason = nullptr;
    if (m_walls != nullptr &&
        !std::ranges::all_of(pieces, [this](const SearchCopper& piece) { return m_walls->IsClear(piece); })) {
        reason = &m_counts.refusedByWalls;
    } else if (isCopperAWall && !inWay.empty()) {
        reason = &m_counts.refusedByCopper;
    } else if (hasOwnViaClash) {
        reason = &m_counts.refusedByOwnVia;
    }
    if (reason == nullptr) {
        return false;
    }
    ++*reason;
    ++m_counts.ownCheckRefused;
    return true;
}

// The pieces of a refused path that fail the exact check by themselves, each with why (walls first, as the
// counts go), and the watcher told of each with `mark` (the try's own pass and move, BACKLOG B418). IsRefused
// found the path refused piece by piece against the same walls and store, with the same `isCopperAWall`, so
// at least one piece is here. With a piece of a two-piece leg comes the leg's other piece, for the same
// reason: only the step's line holds the path's corner cell, and without it closed the next search would give
// the very same path.
std::vector<RoutePasses::Failing> RoutePasses::FailingPieces(const std::uint32_t c,
                                                             const std::span<const SearchCopper> pieces,
                                                             const TryMark mark, const bool isCopperAWall,
                                                             const FoundPath& path) const
{
    std::vector<Failing> failing;
    for (const SearchCopper& piece : pieces) {
        const CopperInWay inWay = FindCopperInWay(std::span(&piece, 1), *m_store, *m_facts);
        const bool isByWalls = m_walls != nullptr && !m_walls->IsClear(piece);
        const bool isByCopper = !isByWalls && isCopperAWall && !inWay.others.empty();
        if (!isByWalls && !isByCopper && !inWay.hasOwnViaClash) {
            continue;
        }
        RefusalReason reason = RefusalReason::k_OwnVia;
        if (isByWalls) {
            reason = RefusalReason::k_Walls;
        } else if (isByCopper) {
            reason = RefusalReason::k_Copper;
        }
        failing.push_back({piece, reason});
        if (m_observer != nullptr) {
            std::vector<SearchCopper> tooNear;
            if (isByCopper) {
                for (const PieceId other : inWay.others) {
                    tooNear.push_back(m_store->GetPiece(other));
                }
            }
            m_observer->OnRefusal({c, mark.pass, mark.move, reason, piece, tooNear});
        }
    }
    PB_INVARIANT(!failing.empty(), "RoutePasses: a refused path with no piece that fails by itself");
    const std::size_t failedAlone = failing.size();
    for (std::size_t i = 0; i < failedAlone; ++i) {
        const std::optional<SearchCopper> partner =
            LegPartner(failing[i].piece, pieces, path, m_job.connections[c], *m_board);
        const bool isNew = partner && std::ranges::none_of(failing, [&](const Failing& known) {
                               return known.piece.a == partner->a && known.piece.b == partner->b;
                           });
        if (isNew) {
            failing.push_back({partner.value_or(SearchCopper{}), failing[i].reason});
        }
    }
    return failing;
}

// Whether a track of connection c's net can end at `pad`'s centre point (the header): on one of the pad's
// layers that are the job's, clear of the board's walls and, with `isWithCopper`, of other nets' copper. A
// pad with no layer of the job's is called open: the search says "no path" itself.
RoutePasses::LegRoom RoutePasses::RoomAt(const std::uint32_t c, const model::PadIndex pad,
                                         const bool isWithCopper)
{
    const Connection& pads = m_job.connections[c];
    const std::uint64_t layers = PadLayerMask(pad, *m_facts) & m_job.layers;
    const model::Point at = m_board->GetBoardPosition(pad);
    const auto isOn = [](const std::uint64_t mask, const std::size_t layer) {
        return ((mask >> layer) & 1U) != 0;
    };
    std::optional<std::uint64_t>& known = m_legLayers[(2 * c) + (pad == pads.to ? 1U : 0U)];
    if (!known) {
        std::uint64_t clear = 0;
        for (std::size_t layer = 0; layer < m_facts->copperLayers.size(); ++layer) {
            if (isOn(layers, layer) &&
                (m_walls == nullptr || m_walls->IsClear(LegProbe(pads, layer, at, *m_facts)))) {
                clear |= std::uint64_t{1} << layer;
            }
        }
        // 0 means walled off; a pad with no layer to ask about is not that.
        known = layers == 0 ? ~std::uint64_t{0} : clear;
    }
    const std::uint64_t clearOfWalls = known.value_or(0);
    if (clearOfWalls == 0) {
        return LegRoom::k_Walled;
    }
    if (!isWithCopper || layers == 0) {
        return LegRoom::k_Open;
    }
    for (std::size_t layer = 0; layer < m_facts->copperLayers.size(); ++layer) {
        if (isOn(clearOfWalls & layers, layer)) {
            const SearchCopper probe = LegProbe(pads, layer, at, *m_facts);
            if (FindCopperInWay(std::span(&probe, 1), *m_store, *m_facts).others.empty()) {
                return LegRoom::k_Open;
            }
        }
    }
    return LegRoom::k_Crowded;
}

// Whether a try of connection c in `pass` can go on to search: no path can be written whose leg can't stand
// at a pad's centre point (the header, B399). A pad that already has copper needs no leg, since the path may
// end on that copper (join anywhere), so only a bare pad is checked. If not, the watcher is told why.
bool RoutePasses::HasRoomForLegs(const std::uint32_t c, const TryMark mark)
{
    const Connection& pads = m_job.connections[c];
    const LegRoom room =
        std::max(m_store->IsPadBare(pads.from) ? RoomAt(c, pads.from, mark.pass == 0) : LegRoom::k_Open,
                 m_store->IsPadBare(pads.to) ? RoomAt(c, pads.to, mark.pass == 0) : LegRoom::k_Open);
    if (room == LegRoom::k_Open) {
        return true;
    }
    Tell(c, mark, room == LegRoom::k_Walled ? TryOutcome::k_NoAccess : TryOutcome::k_PadCrowded, nullptr, 0);
    return false;
}

// A refused path's failing pieces go onto the try's closed lines (`closed`), and those that failed against a
// wall onto the connection's lines closed for the rest of the route (the rule's point 3).
void RoutePasses::CloseRefused(const std::uint32_t c, const std::span<const SearchCopper> pieces,
                               const TryMark mark, const bool isCopperAWall, const FoundPath& path,
                               std::vector<SearchCopper>& closed)
{
    for (const Failing& failed : FailingPieces(c, pieces, mark, isCopperAWall, path)) {
        closed.push_back(failed.piece);
        if (failed.reason == RefusalReason::k_Walls) {
            m_closed[c].push_back(failed.piece);
        }
    }
}

std::int64_t RoutePasses::GetNoAccess() const noexcept
{
    std::int64_t count = 0;
    for (std::size_t c = 0; c < m_isDone.size(); ++c) {
        // A pad found walled off that has copper by now was searched for after all: not counted.
        const bool isWalledOff =
            (m_legLayers[2 * c] == 0U && m_store->IsPadBare(m_job.connections[c].from)) ||
            (m_legLayers[(2 * c) + 1] == 0U && m_store->IsPadBare(m_job.connections[c].to));
        count += m_job.isTried[c] != 0 && m_isDone[c] == 0 && isWalledOff ? 1 : 0;
    }
    return count;
}

// M7b-T10, join anywhere: by piece of the store's list, whether copper joins it to the connection's first pad
// (k_joinedToFrom), to its last (k_joinedToTo), or to neither (0). Asked only while the two pads aren't
// joined, so no piece is joined to both.
std::vector<std::uint8_t> RoutePasses::JoinMarks(const Connection& pads) const
{
    static_assert(k_joinedToFrom == 1, "LiveJoinedTo's flag for a joined piece is the first pad's mark");
    std::vector<std::uint8_t> marks = m_store->LiveJoinedTo(pads.from);
    const std::vector<std::uint8_t> toLast = m_store->LiveJoinedTo(pads.to);
    for (std::size_t i = 0; i < marks.size(); ++i) {
        if (toLast[i] != 0) {
            marks[i] = k_joinedToTo;
        }
    }
    return marks;
}

// The pieces of the store `path` starts and ends on (join anywhere), by number: asked before anything
// changes the store's list, which `path` names them by.
RoutePasses::Joins RoutePasses::JoinsOf(const FoundPath& path) const
{
    const std::span<const PieceId> ids = m_store->GetLiveIds();
    Joins joins;
    if (path.fromCopper) {
        joins.first = ids[*path.fromCopper];
    }
    if (path.toCopper) {
        joins.last = ids[*path.toCopper];
    }
    return joins;
}

// Where `path` starts or ends on the middle of a track, that track is made two that meet there
// (RouteCopper::Split: the join is then at track ends, as KiCad's own router makes it, and the path's end
// there is held whatever its last piece's length). A via, a track's own end, or a piece gone meanwhile:
// nothing to split.
void RoutePasses::SplitAtJoins(const Joins& joins, const FoundPath& path)
{
    const auto split = [this](const std::optional<PieceId>& piece, const model::Point& at) {
        // (A fixed piece, the board's own copper once Loom keeps it, is never split: BACKLOG B401.)
        if (piece && m_store->IsIn(*piece) && m_store->GetPiece(*piece).kind == CopperKind::k_Track &&
            !m_store->GetPiece(*piece).isLocked && IsInsideTrack(m_store->GetPiece(*piece), at)) {
            static_cast<void>(m_store->Split(*piece, at));
        }
    };
    split(joins.first, path.corners.front().at);
    split(joins.last, path.corners.back().at);
}

} // namespace perfboard::solvers
