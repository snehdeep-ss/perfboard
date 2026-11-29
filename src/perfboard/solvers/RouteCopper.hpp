// RouteCopper (M7b-T6; ADR-0020 point 13; the M7b plan's "The rule for T6 to T10", point 1): the copper Loom
// draws, kept by us with no KiCad. Until Loom 2.0 the copper lived in KiCad's router's copy of the board:
// every search first read all of it out, every try first copied every drawn item, and "joined or not" and
// "take out" were calls into KiCad's router. Here they are our own, and cheap.
//
// - Pieces: tracks (a straight line from `a` to `b` with a width, on one copper layer) and through vias (a
//   disc at `a`, on every layer), as the search takes them (SearchCopper). Each has a number, its PieceId:
//   the order it was made in. A number is never given twice while its piece is in the store or can still be
//   put back. Each piece knows the connection it was made for. A piece marked locked is the board's own
//   copper: fixed, never taken out.
// - Joined, as KiCad's connectivity means it (connectivity_algo.cpp, ItemsTouchOnLayer): two pieces of one
//   net are joined where their copper shapes overlap on a shared layer (a via is on every layer); a piece
//   and a pad of its net are joined where the piece's copper overlaps the pad's copper box on a layer the
//   pad has copper on. So a track that ends on another track's middle is joined to it, and so are two tracks
//   of a net that cross. Shapes that only touch at their edge (overlap by nothing) are not joined: a written
//   path's ends sit on centre lines, far from that case. Two pads are joined if a chain of such joins leads
//   from one to the other (pads of the net on the way carry it on). Pours join nothing here: they are filled
//   after the route.
// - Loose, for a track, by KiCad's own rule for a dangling track end (connectivity_data.cpp,
//   TestTrackEndpointDangling, with tracks inside pads not passed over): an end is held by each joined piece
//   or pad whose copper the end's round cap overlaps; a neighbour that reaches both ends holds only the end
//   it is nearer to (just as near to both: the track's end, never its start, as KiCad counts it); a track is
//   loose unless each of its ends is held. So a short leg lying wholly inside its
//   pad is loose once the track that went on from it is gone, as in Loom 1.0. For a via: loose if tracks and
//   pads of its net touch it on fewer than two layers (a pad counts for each layer it has copper on; another
//   via doesn't count: Loom's own writer never stacks vias).
// - Take-out is Loom 1.0's (its DetailRouter::TakeOutInWay, gone since): the named pieces go, then every
//   piece of their nets that is loose, again and again until none is (copper that was loose before goes
//   too). Fixed pieces never go.
// - Put back: every change is written to a list. Save gives a mark in it; PutBack undoes the changes made
//   after the mark, the last first, so the store is exactly as it was: the same pieces under the same
//   numbers, in the same order (BACKLOG B380: Loom 1.0's put back cost about 1.8 s a call on One-Air-Max).
//   A put back to a mark ends every later mark: using one after it is a bug the store can't see.
// - Memory: the store allocates as it changes (it is not for a search's inner loop; the search only reads
//   its list). The list of changes and the pieces taken out are kept until a put back passes them.
// - The same answers every time: pieces are kept in the order they were made, lists of neighbours are kept
//   sorted, and the place index is only ever asked by key, never walked.
//
// Distances are worked out in doubles from whole nanometres, so the same input gives the same answer in every
// process of the same build (BACKLOG B92, as for the search). Errors: a bad argument is a bug
// (PB_PRECONDITION). The board and the facts must outlive the store.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Geometry.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/PathSearch.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace perfboard::solvers {

// A piece's number in the store: the order it was made in.
struct PieceId
{
    std::uint32_t value = 0;

    bool operator==(const PieceId&) const = default;
};

// For a piece made for no connection (the board's own copper).
inline constexpr std::uint32_t k_noConnection = std::numeric_limits<std::uint32_t>::max();

// A place in the store's list of changes (RouteCopper::Save).
struct CopperMark
{
    std::size_t changes = 0;
};

// The pieces joining two pads, in order from the first pad, with their vias and their tracks' length.
struct CopperChain
{
    std::vector<PieceId> pieces;
    std::int32_t vias = 0;
    std::int64_t lengthNm = 0;
};

// What a take-out removed: the pieces (ascending) and their nets (ascending, each once).
struct TakenOutCopper
{
    std::vector<PieceId> pieces;
    std::vector<std::uint32_t> nets;
};

class RouteCopper
{
public:
    // `facts` must be checked for `board` (model::CheckRoutingFacts). `walls` (M7b-T8, BACKLOG B384): the
    // board's walls as KiCad's router holds them; given, a pad's copper is its real shape on each layer it is
    // flashed on (its pad-copper walls), so "joined to a pad" is what KiCad's connectivity says. Null: the
    // pad's box from the facts, which can join a track that ends in a round pad's box but past its copper.
    // All three must outlive the store.
    RouteCopper(const model::Board& board, const model::RoutingFacts& facts,
                const model::RoutingWalls* walls = nullptr);

    // Puts `copper` in (it must have a net; a track's layer is an index into the facts' copper layers) and
    // says its number. `connection`: the one it was made for.
    PieceId Add(const SearchCopper& copper, std::uint32_t connection = k_noConnection);

    // Takes one piece out (it must be in the store, and not fixed; L1-V2: a pour join's piece is fixed but
    // may be taken out by the route that laid it, KiCad's fill having joined nothing to its via). Nothing
    // else goes.
    void Remove(PieceId piece);

    // M7b-T10 (join anywhere): makes two tracks of one, meeting at `at`, a point on its centre line strictly
    // between its ends: as KiCad's own router splits a track where another one joins its middle, so that
    // the join is at track ends. Without it KiCad's rule for a loose end (the header) can call the joining
    // track's end loose, when that track is short and lies nearer the old track's far end. The two halves
    // keep the old piece's connection and get new numbers (the first half first). `track` must be a track in
    // the store, not fixed. If `at` is one of its ends nothing changes and its own number is given twice.
    std::array<PieceId, 2> Split(PieceId track, const model::Point& at);

    // Takes `inWay` out (fixed pieces and pieces already out are passed over), then every loose piece of
    // their nets, until none is loose. It names the pieces and the nets: which connections are open now, the
    // caller finds by asking AreJoined for the connections of those nets (a connection can open with none of
    // its own pieces gone).
    TakenOutCopper TakeOut(std::span<const PieceId> inWay);

    // Whether copper joins these two pads of one net now.
    [[nodiscard]] bool AreJoined(model::PadIndex from, model::PadIndex to) const;

    // The chain of pieces joining the two pads in the fewest steps (a piece is a step, and so is a pad of the
    // net on the way; of two as short, the one through lower numbers first), or nothing if copper doesn't
    // join them. A chain that passes a pad on its way holds the pieces on both sides of it.
    [[nodiscard]] std::optional<CopperChain> FindChain(model::PadIndex from, model::PadIndex to) const;

    // Whether no piece in the store touches `pad`'s copper (then nothing is joined to it).
    [[nodiscard]] bool IsPadBare(model::PadIndex pad) const noexcept
    {
        return m_padPieces[pad.value].empty();
    }

    // M7b-T10 (join anywhere): one flag per piece in the store, in GetLive's order: whether copper joins it
    // to `pad` now (through other pieces and pads of the net, as AreJoined walks).
    [[nodiscard]] std::vector<std::uint8_t> LiveJoinedTo(model::PadIndex pad) const;

    // A mark to put the store back to, and the putting back: every change made after `mark` is undone.
    [[nodiscard]] CopperMark Save() const noexcept;
    void PutBack(CopperMark mark);

    // The pieces in the store, in the order they were made, as the search reads them, and their numbers
    // (the same length, the same order). Both hold until the next change.
    [[nodiscard]] std::span<const SearchCopper> GetLive() const noexcept { return m_live; }
    [[nodiscard]] std::span<const PieceId> GetLiveIds() const noexcept { return m_liveIds; }

    [[nodiscard]] bool IsIn(PieceId piece) const noexcept;
    // L1-V2: the pieces of its net a piece in the store is joined to (their numbers, ascending), and the
    // pads.
    [[nodiscard]] std::span<const std::uint32_t> GetTouching(PieceId piece) const noexcept
    {
        return m_touching[piece.value];
    }
    [[nodiscard]] std::span<const std::uint32_t> GetTouchingPads(PieceId piece) const noexcept
    {
        return m_touchingPads[piece.value];
    }
    // Whether a piece in the store is loose (the header's rule): after writing a path, none of its pieces may
    // be.
    [[nodiscard]] bool IsLoose(PieceId piece) const;
    [[nodiscard]] const SearchCopper& GetPiece(PieceId piece) const noexcept;
    [[nodiscard]] std::uint32_t GetConnection(PieceId piece) const noexcept;
    [[nodiscard]] std::int64_t GetViaCount() const noexcept { return m_viaCount; }

    // The pieces in the store whose copper overlaps `box` (ascending), on any layer.
    [[nodiscard]] std::vector<PieceId> FindNear(const model::Box& box) const;

private:
    struct Change
    {
        std::uint32_t piece = 0;
        bool isAdd = false;
    };

    void UsePadShapes(const model::RoutingWalls& walls);
    void PutIn(std::uint32_t piece);    // into the live lists, the place index and the joins
    void TakeFrom(std::uint32_t piece); // out of them
    [[nodiscard]] bool IsLooseTrack(std::uint32_t piece) const;
    // Whether a piece's copper overlaps pad `pad`'s copper on one of `layers` (a mask of layer indices), and
    // whether `point`'s cap of radius `reachNm` does, on those layers.
    [[nodiscard]] bool IsPadTouched(std::uint32_t pad, const SearchCopper& piece, std::uint64_t layers) const;
    [[nodiscard]] bool IsPadWithin(std::uint32_t pad, const model::Point& point, std::uint64_t layers,
                                   double reachNm) const;
    [[nodiscard]] bool IsLoose(std::uint32_t piece) const;
    void RemoveLooseOf(std::uint32_t net, std::vector<PieceId>& removed);
    // The pieces by which a search from `from` first reached each piece and pad (PadIndex + piece count),
    // until `to` is reached; whether it was.
    [[nodiscard]] bool Walk(model::PadIndex from, model::PadIndex to,
                            std::vector<std::uint32_t>* cameFrom) const;

    const model::Board* m_board; // never null
    const model::RoutingFacts* m_facts;
    const model::RoutingWalls* m_walls; // may be null: the pads' boxes then
    // By pad, with walls: its pad-copper walls (indices into m_walls->walls).
    std::vector<std::vector<std::uint32_t>> m_padWalls;
    // By pad: the box round its copper on the board and its layers as a mask of the facts' layer indices.
    std::vector<model::Box> m_padBox;
    std::vector<std::uint64_t> m_padLayers;
    // By piece number, for every piece ever made and not put back before its making.
    std::vector<SearchCopper> m_pieces;
    std::vector<std::uint32_t> m_net; // its net's index
    std::vector<std::uint32_t> m_connection;
    std::vector<std::uint8_t> m_isIn;
    std::vector<std::vector<std::uint32_t>> m_touching;     // the pieces of its net it is joined to, sorted
    std::vector<std::vector<std::uint32_t>> m_touchingPads; // the pads of its net it is joined to, sorted
    std::vector<std::vector<std::uint32_t>> m_padPieces;    // by pad: the pieces joined to it, sorted
    std::vector<std::vector<std::uint32_t>> m_netPieces;    // by net: every piece ever made for it, ascending
    std::vector<SearchCopper> m_live;
    std::vector<PieceId> m_liveIds;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> m_buckets;    // by place: pieces, sorted
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> m_padBuckets; // by place: pads, sorted
    std::vector<Change> m_changes;
    std::int64_t m_viaCount = 0;
};

} // namespace perfboard::solvers
