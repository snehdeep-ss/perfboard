// LoomThermal (internal, M7b-T10b; the M7b plan's "T10b rule"): the repair of pads whose thermal relief a
// finished Loom drawing starves. A pad that joins a pour of its own net by a thermal relief needs the pour to
// reach its spokes; Loom draws tracks only and the pours are filled after, so another net's track or via run
// tightly round such a pad leaves KiCad's DRC a `starved_thermal` error.
//
// - The check is not ours: the caller's StarvedCheck takes the drawing as plain tracks and says which pads
//   KiCad itself finds starved, each as the keep-clear ring to put round it (the session imports the tracks
//   on trial, asks KiCad's own count, and undoes the trial).
// - A round: check; if a pad is starved, the rings go up as walls and the copper now too near one is taken
//   out and drawn again (OwnRoute::Repair). Then the next round checks again. At most k_thermalRounds
//   repairs.
// - It ends early when a check finds no pad starved; when a repair finds no copper of ours too near a new
//   ring (then the board's own parts starve the pad, or its ring is up already, and drawing again can't
//   help); or when the time budget ran out in a repair (then the last check's count stands, though the
//   drawing changed after it).
// - The fallback never runs again here. Nothing of this runs on a board with no such pad (the caller gives
//   no check then), so its routes are as before.
// - The same route every time: the check's order is KiCad's count in the model's pad order; no clock steers.
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#pragma once

#include "perfboard/kernel/LoomDraw.hpp"
#include "perfboard/kernel/LoomPasses.hpp"
#include "perfboard/kernel/LoomTrace.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace perfboard::kernel {

// The rule's number (its point 5), written before any run.
inline constexpr std::int32_t k_thermalRounds = 3;

// Which pads KiCad finds starved for a drawing, as the rings to put round them; in a fixed order.
using StarvedCheck = std::function<std::vector<KeepClearRing>(const std::vector<kicad::TrackData>&)>;

struct ThermalCounts
{
    std::int32_t rounds = 0;       // repairs that took copper out
    std::int64_t starvedFirst = 0; // pads (with their layer) starved before any repair
    std::int64_t starvedLeft = 0;  // still starved at the last check
    // Connections the repairs opened, by what they took out or by a try of their own (one opened in two
    // repairs counts twice; OwnRoute::Count says how many stay open).
    std::int64_t redrawn = 0;
    std::int64_t piecesTakenOut = 0; // pieces too near a ring, with what they left loose
    double checkMs = 0.0;            // the checks' time (the trial imports and KiCad's count)
};

// L1-V2 (B693's count; the trace only): what one repair did to the connections, called by OwnRoute::Repair
// with the route's walls (every ring up now) and this round's new rings. A `repair_round` line: the rings put
// up in it (`rings`, by pad), the connections its take-out opened (`taken_out`), how many opened in all
// (`opened`, its own tries' too), how many of those it drew again (`redrawn`) and those it lost (`lost`, not
// joined when it ended). Then one `repair_lost` line for each lost connection: `rings_at_ends`, every ring of
// any round that a track's end at either of its pads runs into (the pad, the ring's pad and net, the layer,
// how many nm short), as the passes' leg check asks it; empty when the ends are clear (the path is what
// fails).
void TraceRepairRound(LoomTrace& trace, const LoomPlan& plan, const model::RoutingWalls& walls,
                      const model::RoutingWalls& added, const solvers::RoutePasses::RepairCounts& counts);

// The repair (the header). `counts` says what it did. The reason to stop the whole route, if a cancel came.
[[nodiscard]] std::optional<ErrorInfo> RepairStarvedPads(OwnRoute& route, const StarvedCheck& check,
                                                         const StopCheck& stop, ThermalCounts& counts,
                                                         LoomTrace* trace = nullptr);

} // namespace perfboard::kernel
