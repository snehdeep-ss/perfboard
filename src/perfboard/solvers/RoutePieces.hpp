// RoutePieces (M7b-T8; the M7b plan's "The rule for T6 to T10", points 1 and 3): a path our search found, as
// the copper Loom writes for it, and the copper already in the store that this new copper would run into. No
// KiCad.
//
// - The pieces of a path: one track for each straight piece, on its layer, as wide as the net's tracks are
//   there; one through via at each layer change, with the net's via sizes on the layer the path leaves. The
//   path is written exactly as it was searched, corner for corner. Its first corner is a cell's centre, which
//   is not the pad's centre point (KiCad's anchor): so one short straight leg joins the first pad's centre
//   point to the first corner, and one the last corner to the last pad's centre point (at most 18 µm when the
//   path starts in the centre point's own cell, FoundPath::isFromCentre; longer when it starts elsewhere in
//   its pad). M7b-T8 found why not to move the corner onto the centre point instead, as Loom 1.0 did: that
//   shifts the whole first track by up to 18 µm, off the line the search had cleared, and at fine-pitch parts
//   it then came too near the next pad (BACKLOG B378). Pieces of no length are left out.
//   A longer leg (the path starts elsewhere in its pad, because the centre point's cell is a wall) is written
//   as two pieces: straight along the board axis it mostly runs on (across or down; a tie: across), exactly
//   level with the centre point, then a sideways step at the far end, next to the path's corner (as long as
//   the leg's smaller offset: mostly a few µm, but up to half the pad). At a fine-pitch pin a track of the
//   net's width often fits between the neighbours only exactly on the pad's axis; a slanted leg cut into a
//   neighbour's clearance by a few µm there (kit-dev-coldfire's 0.4 mm power tracks at 0.5 mm pins: 2.3 µm,
//   BACKLOG B399), and every such path was refused. The axis is the board's, taken from the leg's own
//   offsets, not the pad's: for a pad turned 45° the leg is a step along both, which is no better than the
//   slanted leg was there (B399, still open). Either way the exact check sees both pieces.
// - In the way: a piece of another net in the store is in a new piece's way if their copper is closer than
//   the larger of the two nets' clearances there and the board's minimum; a via's hole is also held to the
//   board's hole clearance from other nets' copper, and two vias' holes to the board's hole-to-hole minimum,
//   and never overlapping (also where that minimum is 0). The net's own copper is never in its way, but a
//   new via whose hole would overlap a via of its own net is told apart (BACKLOG B379).
//
// Distances are worked out in doubles from whole nanometres (RouteCopper.hpp says why that is the same every
// time). Errors: a bad argument is a bug (PB_PRECONDITION).

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/solvers/NetTrees.hpp"
#include "perfboard/solvers/PathSearch.hpp"
#include "perfboard/solvers/RouteCopper.hpp"

#include <span>
#include <vector>

namespace perfboard::solvers {

// `path`'s copper for the connection `pads` (the header's first point), in order from the first pad.
[[nodiscard]] std::vector<SearchCopper> PathCopper(const FoundPath& path, const Connection& pads,
                                                   const model::Board& board,
                                                   const model::RoutingFacts& facts);

// What new pieces would run into in the store.
struct CopperInWay
{
    std::vector<PieceId> others; // other nets' pieces closer than allowed (ascending, each once)
    bool hasOwnViaClash = false; // a new via's hole too near a via of its own net already there
};
// The copper every path to a pad ends with there: a track of the connection's net on `layer`, as wide as the
// net's tracks are there, of no length, at `at` (the pad's centre point, where the leg ends). If this can't
// stand, no path can reach the pad on that layer (BACKLOG B399).
[[nodiscard]] SearchCopper LegProbe(const Connection& pads, std::size_t layer, const model::Point& at,
                                    const model::RoutingFacts& facts);

// The facts' layers a pad has copper on, as a mask of layer indices.
[[nodiscard]] std::uint64_t PadLayerMask(model::PadIndex pad, const model::RoutingFacts& facts) noexcept;

[[nodiscard]] CopperInWay FindCopperInWay(std::span<const SearchCopper> pieces, const RouteCopper& store,
                                          const model::RoutingFacts& facts);

} // namespace perfboard::solvers
