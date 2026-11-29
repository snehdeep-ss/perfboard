#include "perfboard/solvers/RouteCopper.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/solvers/CopperPlaces.hpp"
#include "perfboard/solvers/CopperTouch.hpp"
#include "perfboard/solvers/WallShapes.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace perfboard::solvers {

namespace {

// Puts `value` into a sorted list (once).
void InsertSorted(std::vector<std::uint32_t>& list, const std::uint32_t value)
{
    const auto at = std::ranges::lower_bound(list, value);
    if (at == list.end() || *at != value) {
        list.insert(at, value);
    }
}

void EraseSorted(std::vector<std::uint32_t>& list, const std::uint32_t value)
{
    const auto at = std::ranges::lower_bound(list, value);
    if (at != list.end() && *at == value) {
        list.erase(at);
    }
}

// The facts' layers a pad has copper on, as a mask of layer indices (its own mask is by KiCad's numbers).
std::uint64_t PadLayerIndices(const std::uint64_t kicadLayers, const model::RoutingFacts& facts) noexcept
{
    std::uint64_t mask = 0;
    for (std::size_t i = 0; i < facts.copperLayers.size(); ++i) {
        const auto number = static_cast<unsigned>(facts.copperLayers[i].number);
        if (((kicadLayers >> number) & 1U) != 0) {
            mask |= std::uint64_t{1} << i;
        }
    }
    return mask;
}

// The layers a piece has copper on, as a mask of layer indices: a track's one, a via's all.
std::uint64_t LayersOf(const SearchCopper& piece, const std::size_t layerCount) noexcept
{
    if (piece.kind == CopperKind::k_Via) {
        return layerCount >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << layerCount) - 1;
    }
    return std::uint64_t{1} << piece.layer;
}

double DistanceNm(const model::Point& one, const model::Point& other) noexcept
{
    return std::hypot(static_cast<double>((one.x - other.x).GetValue()),
                      static_cast<double>((one.y - other.y).GetValue()));
}

// What a place index lists under the cells `box` reaches (ascending, each once).
std::vector<std::uint32_t>
ListedNear(const std::unordered_map<std::uint64_t, std::vector<std::uint32_t>>& index, const model::Box& box)
{
    std::vector<std::uint32_t> found;
    for (const std::uint64_t key : BucketsOf(box)) {
        const auto bucket = index.find(key);
        if (bucket != index.end()) {
            found.insert(found.end(), bucket->second.begin(), bucket->second.end());
        }
    }
    std::ranges::sort(found);
    found.erase(std::ranges::unique(found).begin(), found.end());
    return found;
}

} // namespace

RouteCopper::RouteCopper(const model::Board& board, const model::RoutingFacts& facts,
                         const model::RoutingWalls* const walls)
    : m_board(&board), m_facts(&facts), m_walls(walls), m_padWalls(board.PadCount()),
      m_padPieces(board.PadCount()), m_netPieces(board.NetCount())
{
    PB_PRECONDITION(facts.padLibCopper.size() == board.PadCount(),
                    "RouteCopper: the facts are not this board's");
    for (std::uint32_t pad = 0; pad < board.PadCount(); ++pad) {
        const model::PadIndex index{pad};
        m_padBox.push_back(model::BoxAt(facts.padLibCopper[pad], board.GetPose(board.GetPart(index))));
        m_padLayers.push_back(PadLayerIndices(facts.padCopperLayers[pad], facts));
    }
    if (walls != nullptr) {
        UsePadShapes(*walls);
    }
    for (std::uint32_t pad = 0; pad < board.PadCount(); ++pad) {
        if (board.GetNet(model::PadIndex{pad}).has_value()) { // only a pad with a net can be joined to
            for (const std::uint64_t key : BucketsOf(m_padBox[pad])) {
                m_padBuckets[key].push_back(pad); // ascending: the pads come in order
            }
        }
    }
}

// With walls: each pad's copper is its pad-copper walls; its box is the box round them and its layers theirs.
// A pad with no such wall has no copper to join to.
void RouteCopper::UsePadShapes(const model::RoutingWalls& walls)
{
    std::vector<std::uint8_t> hasShape(m_padBox.size(), 0);
    for (std::uint32_t i = 0; i < walls.walls.size(); ++i) {
        const model::Wall& wall = walls.walls[i];
        if (wall.kind != model::WallKind::k_PadCopper || !wall.pad || wall.pad->value >= m_padBox.size()) {
            continue;
        }
        const std::uint32_t pad = wall.pad->value;
        const model::Box bounds = model::BoundsOf(wall.shape);
        if (hasShape[pad] == 0) {
            m_padBox[pad] = bounds;
            m_padLayers[pad] = 0;
            hasShape[pad] = 1;
        }
        m_padBox[pad].min.x = std::min(m_padBox[pad].min.x, bounds.min.x);
        m_padBox[pad].min.y = std::min(m_padBox[pad].min.y, bounds.min.y);
        m_padBox[pad].max.x = std::max(m_padBox[pad].max.x, bounds.max.x);
        m_padBox[pad].max.y = std::max(m_padBox[pad].max.y, bounds.max.y);
        m_padLayers[pad] |= wall.layers;
        m_padWalls[pad].push_back(i);
    }
    for (std::uint32_t pad = 0; pad < hasShape.size(); ++pad) {
        if (hasShape[pad] == 0) {
            m_padLayers[pad] = 0;
        }
    }
}

bool RouteCopper::IsPadTouched(const std::uint32_t pad, const SearchCopper& piece,
                               const std::uint64_t layers) const
{
    if (m_walls == nullptr) {
        return (m_padLayers[pad] & layers) != 0 && CopperOverlapsBox(piece, m_padBox[pad]);
    }
    return std::ranges::any_of(m_padWalls[pad], [&](const std::uint32_t wall) {
        const model::Wall& copper = m_walls->walls[wall];
        return (copper.layers & layers) != 0 &&
               static_cast<double>(GapNm(copper.shape, piece.a, piece.b)) < CopperRadiusNm(piece);
    });
}

bool RouteCopper::IsPadWithin(const std::uint32_t pad, const model::Point& point, const std::uint64_t layers,
                              const double reachNm) const
{
    if (m_walls == nullptr) {
        return (m_padLayers[pad] & layers) != 0 && DistanceToBoxNm(m_padBox[pad], point) < reachNm;
    }
    return std::ranges::any_of(m_padWalls[pad], [&](const std::uint32_t wall) {
        const model::Wall& copper = m_walls->walls[wall];
        return (copper.layers & layers) != 0 &&
               static_cast<double>(GapNm(copper.shape, point, point)) < reachNm;
    });
}

PieceId RouteCopper::Add(const SearchCopper& copper, const std::uint32_t connection)
{
    PB_PRECONDITION(copper.net.has_value() && copper.net->value < m_netPieces.size(),
                    "RouteCopper::Add: a piece needs a net of the board");
    PB_PRECONDITION(copper.kind == CopperKind::k_Via || copper.layer < m_facts->copperLayers.size(),
                    "RouteCopper::Add: no such copper layer");
    const auto piece = static_cast<std::uint32_t>(m_pieces.size());
    const std::uint32_t net = copper.net.value_or(model::NetIndex{}).value;
    m_pieces.push_back(copper);
    m_net.push_back(net);
    m_connection.push_back(connection);
    m_isIn.push_back(0);
    m_touching.emplace_back();
    m_touchingPads.emplace_back();
    m_netPieces[net].push_back(piece);
    PutIn(piece);
    m_changes.push_back({piece, true});
    return PieceId{piece};
}

void RouteCopper::Remove(const PieceId piece)
{
    PB_PRECONDITION(IsIn(piece), "RouteCopper::Remove: the piece is not in the store");
    PB_PRECONDITION(!m_pieces[piece.value].isLocked || m_pieces[piece.value].isPourJoin,
                    "RouteCopper::Remove: a fixed piece never goes (a pour join's goes only by its owner)");
    TakeFrom(piece.value);
    m_changes.push_back({piece.value, false});
}

TakenOutCopper RouteCopper::TakeOut(const std::span<const PieceId> inWay)
{
    TakenOutCopper out;
    for (const PieceId piece : inWay) {
        PB_PRECONDITION(piece.value < m_pieces.size(), "RouteCopper::TakeOut: no such piece");
        if (m_isIn[piece.value] == 0 || m_pieces[piece.value].isLocked) {
            continue;
        }
        out.nets.push_back(m_net[piece.value]);
        Remove(piece);
        out.pieces.push_back(piece);
    }
    std::ranges::sort(out.nets);
    out.nets.erase(std::ranges::unique(out.nets).begin(), out.nets.end());
    for (const std::uint32_t net : out.nets) {
        RemoveLooseOf(net, out.pieces);
    }
    std::ranges::sort(out.pieces, {}, &PieceId::value);
    return out;
}

void RouteCopper::RemoveLooseOf(const std::uint32_t net, std::vector<PieceId>& removed)
{
    bool isFound = true;
    while (isFound) {
        isFound = false;
        for (const std::uint32_t piece : m_netPieces[net]) {
            if (m_isIn[piece] != 0 && !m_pieces[piece].isLocked && IsLoose(piece)) {
                Remove(PieceId{piece});
                removed.push_back(PieceId{piece});
                isFound = true;
            }
        }
    }
}

bool RouteCopper::IsLoose(const PieceId piece) const
{
    PB_PRECONDITION(IsIn(piece), "RouteCopper::IsLoose: the piece is not in the store");
    return IsLoose(piece.value);
}

bool RouteCopper::IsLoose(const std::uint32_t piece) const
{
    const SearchCopper& copper = m_pieces[piece];
    if (copper.kind == CopperKind::k_Via) {
        std::uint64_t layers = 0; // the layers on which a track or a pad of its net touches it
        for (const std::uint32_t other : m_touching[piece]) {
            if (m_pieces[other].kind == CopperKind::k_Track) {
                layers |= std::uint64_t{1} << m_pieces[other].layer;
            }
        }
        for (const std::uint32_t pad : m_touchingPads[piece]) {
            layers |= m_padLayers[pad];
        }
        return std::popcount(layers) < 2;
    }
    return IsLooseTrack(piece);
}

// KiCad's rule (the header): each neighbour whose copper an end's round cap overlaps holds that end; one that
// reaches both ends holds only the end nearer to it (to a track's nearer end point, to a via's or a pad's
// centre: KiCad's getMinDist; just as near to both: the track's end, never its start, as KiCad counts it). So
// two tracks on the same line can't hold each other's free end: KiCad calls both dangling, and so do we
// (M7b-T8 found such stubs).
bool RouteCopper::IsLooseTrack(const std::uint32_t piece) const
{
    const SearchCopper& track = m_pieces[piece];
    const double reach = CopperRadiusNm(track);
    std::int32_t atStart = 0;
    std::int32_t atEnd = 0;
    const auto count = [&](const bool isAtStart, const bool isAtEnd, const double toStart,
                           const double toEnd) {
        if (isAtStart && isAtEnd) {
            ++(toStart < toEnd ? atStart : atEnd); // just as near to both: the end, as KiCad does
        } else {
            atStart += isAtStart ? 1 : 0;
            atEnd += isAtEnd ? 1 : 0;
        }
    };
    for (const std::uint32_t other : m_touching[piece]) {
        const SearchCopper& near = m_pieces[other];
        count(DistanceToCopperNm(near, track.a) < reach, DistanceToCopperNm(near, track.b) < reach,
              std::min(DistanceNm(near.a, track.a), DistanceNm(near.b, track.a)),
              std::min(DistanceNm(near.a, track.b), DistanceNm(near.b, track.b)));
    }
    for (const std::uint32_t pad : m_touchingPads[piece]) {
        const model::Point centre = m_board->GetBoardPosition(model::PadIndex{pad});
        const std::uint64_t layer = std::uint64_t{1} << track.layer;
        count(IsPadWithin(pad, track.a, layer, reach), IsPadWithin(pad, track.b, layer, reach),
              DistanceNm(centre, track.a), DistanceNm(centre, track.b));
    }
    return atStart == 0 || atEnd == 0;
}

CopperMark RouteCopper::Save() const noexcept
{
    return {m_changes.size()};
}

void RouteCopper::PutBack(const CopperMark mark)
{
    PB_PRECONDITION(mark.changes <= m_changes.size(), "RouteCopper::PutBack: the mark is from a later time");
    while (m_changes.size() > mark.changes) {
        const Change change = m_changes.back();
        m_changes.pop_back();
        if (!change.isAdd) {
            PutIn(change.piece);
            continue;
        }
        // Its later changes are undone already, so it is in the store and the last piece made.
        PB_INVARIANT(change.piece + 1 == m_pieces.size(), "RouteCopper::PutBack: changes out of order");
        TakeFrom(change.piece);
        m_netPieces[m_net.back()].pop_back();
        m_pieces.pop_back();
        m_net.pop_back();
        m_connection.pop_back();
        m_isIn.pop_back();
        m_touching.pop_back();
        m_touchingPads.pop_back();
    }
}

bool RouteCopper::IsIn(const PieceId piece) const noexcept
{
    return piece.value < m_isIn.size() && m_isIn[piece.value] != 0;
}

const SearchCopper& RouteCopper::GetPiece(const PieceId piece) const noexcept
{
    PB_PRECONDITION(piece.value < m_pieces.size(), "RouteCopper::GetPiece: no such piece");
    return m_pieces[piece.value];
}

std::uint32_t RouteCopper::GetConnection(const PieceId piece) const noexcept
{
    PB_PRECONDITION(piece.value < m_connection.size(), "RouteCopper::GetConnection: no such piece");
    return m_connection[piece.value];
}

std::vector<PieceId> RouteCopper::FindNear(const model::Box& box) const
{
    std::vector<PieceId> near;
    for (const std::uint32_t piece : ListedNear(m_buckets, box)) {
        if (CopperOverlapsBox(m_pieces[piece], box)) {
            near.push_back(PieceId{piece});
        }
    }
    return near;
}

void RouteCopper::PutIn(const std::uint32_t piece)
{
    const SearchCopper& copper = m_pieces[piece];
    const model::Box box = CopperBox(copper);
    const std::uint64_t layers = LayersOf(copper, m_facts->copperLayers.size());
    for (const std::uint32_t other : ListedNear(m_buckets, box)) {
        const SearchCopper& near = m_pieces[other];
        if (m_net[other] == m_net[piece] && (LayersOf(near, m_facts->copperLayers.size()) & layers) != 0 &&
            CopperOverlaps(copper, near)) {
            InsertSorted(m_touching[piece], other);
            InsertSorted(m_touching[other], piece);
        }
    }
    for (const std::uint32_t pad : ListedNear(m_padBuckets, box)) {
        const std::optional<model::NetIndex> padNet = m_board->GetNet(model::PadIndex{pad});
        if (padNet.has_value() && padNet->value == m_net[piece] && IsPadTouched(pad, copper, layers)) {
            InsertSorted(m_touchingPads[piece], pad);
            InsertSorted(m_padPieces[pad], piece);
        }
    }
    for (const std::uint64_t key : BucketsOf(copper)) {
        InsertSorted(m_buckets[key], piece);
    }
    const auto at = std::ranges::lower_bound(m_liveIds, piece, {}, &PieceId::value);
    m_live.insert(m_live.begin() + (at - m_liveIds.begin()), copper);
    m_liveIds.insert(at, PieceId{piece});
    m_isIn[piece] = 1;
    m_viaCount += copper.kind == CopperKind::k_Via ? 1 : 0;
}

void RouteCopper::TakeFrom(const std::uint32_t piece)
{
    const SearchCopper& copper = m_pieces[piece];
    for (const std::uint32_t other : m_touching[piece]) {
        EraseSorted(m_touching[other], piece);
    }
    m_touching[piece].clear();
    for (const std::uint32_t pad : m_touchingPads[piece]) {
        EraseSorted(m_padPieces[pad], piece);
    }
    m_touchingPads[piece].clear();
    for (const std::uint64_t key : BucketsOf(copper)) {
        EraseSorted(m_buckets[key], piece);
    }
    const auto at = std::ranges::lower_bound(m_liveIds, piece, {}, &PieceId::value);
    m_live.erase(m_live.begin() + (at - m_liveIds.begin()));
    m_liveIds.erase(at);
    m_isIn[piece] = 0;
    m_viaCount -= copper.kind == CopperKind::k_Via ? 1 : 0;
}

} // namespace perfboard::solvers
