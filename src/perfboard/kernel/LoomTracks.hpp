// LoomTracks (internal, M7b-T8): Loom's own copper (solvers::SearchCopper, the copper store's pieces) as
// plain tracks (kicad::TrackData: what the import takes and what KiCad's router's copy is loaded with), and
// back.
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#pragma once

#include "perfboard/kernel/LoomPlan.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/solvers/PathSearch.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace perfboard::kernel {

// One piece of our copper as a plain track: a segment on its layer, or a through via from the first to the
// last copper layer. The piece must have a net.
[[nodiscard]] kicad::TrackData ToTrack(const solvers::SearchCopper& piece, const LoomPlan& plan);

// A plain track of net `net` as a piece of our copper. Nothing for what the store can't hold: an arc, a via
// that doesn't go from the first to the last of `facts`' copper layers, or a track on a layer they haven't.
[[nodiscard]] std::optional<solvers::SearchCopper>
ToCopper(const kicad::TrackData& track, model::NetIndex net, const model::RoutingFacts& facts);

// M7b-T11 (the M7b plan's T11 rule, point 2): `tracks` (the board's, kicad::BoardEditor::ListTracks) as
// fixed pieces of our copper (SearchCopper::isLocked; FixedCopper, LoomPlan.hpp), in their order: a segment
// as one track piece, a through via as one via piece, an arc as straight pieces along its chords, as few as
// keep each chord within k_arcChordErrorNm of the arc, each k_arcWidenNm wider than the arc so the pieces
// cover its copper. An item with no net, on a layer `facts` hasn't, or a via that isn't through: `problem`
// names it and `pieces` is empty.
[[nodiscard]] FixedCopper ToFixedCopper(const std::vector<kicad::TrackData>& tracks,
                                        const model::Board& model, const model::RoutingFacts& facts);

// An arc's chords stay this close to it (1 µm, less 10 nm for rounding the points to whole nm), and its
// pieces are this much wider (both sides together) than it.
inline constexpr std::int64_t k_arcChordErrorNm = 990;
inline constexpr std::int64_t k_arcWidenNm = 2'000;

} // namespace perfboard::kernel
