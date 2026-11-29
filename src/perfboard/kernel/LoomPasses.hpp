// LoomPasses (internal, M7b-T8; ADR-0020 point 13): Loom 2.0's drawing. The first pass, the passes and the
// via clean-up run on our own copper (solvers::RoutePasses on solvers::RouteCopper), with no KiCad: this file
// only hands them the plan's work list and turns the copper they end with into plain tracks for the import.
//
// - The work list, the order, each connection's planned way, the job's layers and the search's via price are
//   the plan's (LoomPlan). The plan is made once (the M7b plan's rule, point 4).
// - The board's fixed walls are read once from KiCad's router's own copy of `board` (kicad::ReadRoutingWalls,
//   the rule's point 2): every search marks its cells from them, and every path's pieces are checked against
//   them exactly before they are written (the rule's point 3). No DetailRouter may be alive meanwhile.
// - `stop` is asked between tries. A cancel stops the whole route (the reason is returned, nothing is given),
//   and so does the time budget running out before the first pass has tried every connection, as in Loom 1.0.
//   After the first pass, a stop for time ends the passes or the clean-up with the best drawing so far
//   (LoomStats::isRipUpCutShort).
// - With a trace (LoomTrace.hpp, null: off): a `stage` line for the first pass, the passes and the clean-up,
//   a `try` line for every try (since M7c with the numbers of the vias it wrote, `new_vias`), a `refusal`
//   line for every piece our exact check refused (the piece, why, and what it came too near), and at the end
//   the `final_via` and `final` lines (TraceEnd). L1-V2 (step 0): before the first pass, the plan of the
//   power and ground joins as `pour_join` lines and a `pour_joins` stage line (solvers/PourJoins.hpp);
//   nothing of it is placed. The trace only reads.
// - What the three steps leave goes to the fallback (LoomFallback.hpp, the rule's point 7): one try each by
//   KiCad's router, on its copy loaded with our copper. Only when the job turns it on (DrawSwitches; off by
//   default, the user's Q18 a), the steps ran to their end and something is left: on most boards the fallback
//   makes no DetailRouter. With it off the fallback makes none and its counts stay 0 (the trace's look and
//   the cross-check, when asked, still make their own after the drawing). The store's copper stays what is
//   given.
// - OwnRoute holds one such route from the plan to the tracks, and lives until they are taken in: so a
//   finished drawing can be repaired (M7b-T10b, the thermal repair, LoomThermal.hpp). A repair puts
//   keep-clear rings round pads as new walls (model::WallKind::k_ThermalRing), takes out the copper too near
//   one and draws the connections that opened again; the fallback never runs again.
// - The tracks come out in the order the copper was made: one segment for each track piece on its layer, one
//   through via (first to last copper layer) for each via piece.
// - M7b-T11 (the M7b plan's T11 rule, points 2 and 3): the store starts with the plan's fixed copper (the
//   board's own copper the route keeps), never taken out, split or drawn again, a wall for other nets. It is
//   left out of the tracks and of the via count: only Loom's new copper goes into the import.
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#pragma once

#include "perfboard/kernel/LoomDraw.hpp"
#include "perfboard/kernel/LoomPlan.hpp"
#include "perfboard/kernel/LoomPour.hpp"
#include "perfboard/kernel/LoomTrace.hpp"
#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/solvers/RoutePasses.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

class BOARD; // KiCad's

namespace perfboard::kernel {

// What the job and the session ask of the drawing beside the plan.
struct DrawSwitches
{
    bool isFallbackOn = false;         // the job's: IsLoomFallbackOn (the caller always sets it)
    bool isCountingTimeLimits = false; // the session's (SessionOptions::isCountingTimeLimits)
};

// M7b-T10b: a keep-clear ring to put round a pad: other nets' copper must then stay `reachNm` from the pad's
// copper on `layer` (KiCad's layer number). The pad's own net passes it.
struct KeepClearRing
{
    model::PadIndex pad;
    std::int32_t layer = 0;
    core::Nm reachNm;
};

// One Loom route on our own copper (the header), from the plan to plain tracks. It lives until the tracks
// are taken into the board, so that a finished drawing can still be repaired (M7b-T10b) and read again.
// `board`, `plan` and `trace` (null: off) must outlive it. Making it reads the board's walls.
class OwnRoute
{
public:
    // L1-V2: `joins` says whether the power and ground joins are planned and placed (LoomPour.hpp); the
    // default: neither.
    OwnRoute(BOARD& board, const LoomPlan& plan, LoomTrace* trace = nullptr, const JoinSwitches& joins = {});
    ~OwnRoute();
    OwnRoute(const OwnRoute&) = delete;
    OwnRoute& operator=(const OwnRoute&) = delete;
    OwnRoute(OwnRoute&&) = delete;
    OwnRoute& operator=(OwnRoute&&) = delete;

    // The first pass, the passes, the via clean-up and, if the job leaves it on, the fallback. The reason to
    // stop the whole route, if a cancel came or the time ran out before the first pass was done.
    [[nodiscard]] std::optional<ErrorInfo> Draw(const StopCheck& stop, const DrawSwitches& switches);

    // M7b-T10b: puts up a ring round each pad of `rings` that has none yet, takes out the copper too near one
    // of those new rings and draws the connections that opened again (solvers::RoutePasses::RunRepair).
    // With no new ring, or no copper too near one, nothing is touched. `counts` says what was taken out.
    // The reason to stop the whole route, if a cancel came; a stop for time only cuts the work short
    // (IsCutShort), before anything is taken out if it has come already.
    [[nodiscard]] std::optional<ErrorInfo> Repair(std::span<const KeepClearRing> rings, const StopCheck& stop,
                                                  solvers::RoutePasses::RepairCounts& counts);

    // The copper as it stands, as plain tracks in the order it was made, and the tried connections not
    // joined (ascending).
    [[nodiscard]] std::vector<kicad::TrackData> Tracks() const;
    [[nodiscard]] std::vector<std::uint32_t> Left() const;
    // L1-V2 (LoomPour.hpp): the joins' vias in the store not asked yet, as plain tracks (for the pour check;
    // empty: none); the check's answer for them, in that order (kernel::ApplyPourCheck: what the fill did not
    // join is taken out or cut back, never left with a free end); or no check, and why (SkipPourCheck).
    [[nodiscard]] std::vector<kicad::TrackData> PourVias() const;
    void ApplyPourCheck(const std::vector<std::uint8_t>& isJoined, double ms, std::string_view note);
    void SkipPourCheck(const char* why) const;
    // M7c (BACKLOG B438): the trace's last lines of the drawing, once every repair is done: a `final_via`
    // line for each via of the copper as it stands, then a `final` line for each connection of the plan, the
    // tried or not (LoomTrace.hpp). It only reads.
    void TraceEnd(LoomTrace& trace) const;
    // Whether a stop for time cut the passes, the clean-up, the fallback or a repair short.
    [[nodiscard]] bool IsCutShort() const noexcept;
    // Whether a clock limit of KiCad's router may have fired in the fallback (kicad::RouterRun).
    [[nodiscard]] bool MayHaveHitTimeLimit() const noexcept;

    // Everything done so far as the route's counts and times: the counts into `stats` (KiCad's router's
    // clock limits fired in the fallback too, if the switches asked; else -1; and of the connections the
    // repairs opened, those not joined now), Draw's time into `timing.routerMs` (the first pass's, with
    // reading the walls, in `firstPassMs`; the fallback's in `retryMs`; the rest, the passes and the
    // clean-up, in `ripUpMs`), and the repairs' time, which is no part of that, into `thermalRepairMs`.
    void Count(LoomStats& stats, RouteTiming& timing) const;

private:
    struct State; // the work list, the walls, the store, the passes (LoomPasses.cpp)
    std::unique_ptr<State> m_state;
};

} // namespace perfboard::kernel
