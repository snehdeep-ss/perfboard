// What the DetailRouter tests share (DetailRouterTest.cpp; DetailRouterRipUpTest.cpp until M7b-T8):
// multichannel's control, its connections in NetTrees' order, a long through-hole connection on it, a check
// that drawn tracks import with no copper error, and the error code a call throws.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/DetailRouter.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/Board.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

namespace perfboard::kicad::test {

// The route bar's copper error types (D1c, KiCad's DRC names).
inline constexpr std::array<const char*, 8> k_copperTypes = {
    "clearance",      "shorting_items", "tracks_crossing",       "hole_clearance",
    "track_dangling", "via_dangling",   "copper_edge_clearance", "track_width"};

// KiCad's multichannel demo as the engineer placed it: the route bar's control.
[[nodiscard]] std::filesystem::path ControlBoard();

// Every connection of the loaded board, in NetTrees' order, with no plan.
[[nodiscard]] std::vector<DrawConnection> Connections(BoardLoader& loaded);

// The tracks taken in by ImportTracks: 0 copper errors after the refill.
void ExpectCleanAfterImport(BoardLoader& loaded, const std::vector<TrackData>& tracks,
                            std::uint64_t loadHash);

// The code of the core::EngineException `call` throws; k_Ok if none.
[[nodiscard]] core::ErrorCode CodeOf(const std::function<void()>& call);

// The first connection of multichannel's control whose two pads are on both outer layers and at least 10 mm
// apart, with its pads' places.
struct ThroughHoleConnection
{
    DrawConnection connection;
    model::Point from;
    model::Point to;
};

[[nodiscard]] std::optional<ThroughHoleConnection> FirstThroughHoleConnection(BoardLoader& loaded);

} // namespace perfboard::kicad::test
