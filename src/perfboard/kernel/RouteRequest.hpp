// RouteRequest (D1-T13, D1-T14): a route job as a caller asks for it (the command line's `route`, the Route
// RPC) and what the Session gives back. Field names follow the proto's RouteJob.
//
// No KiCad: part of perfboard_kernel.

#pragma once

#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kicad/LoomCrossCheck.hpp"
#include "perfboard/kicad/SpecctraRouter.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace perfboard::kernel {

// The routers a route job can name.
inline constexpr const char* k_freeroutingName = kicad::k_routerName; // "freerouting"
inline constexpr const char* k_loomName = "loom";
// Loom's version in its journal entries: it changes when Loom draws differently for the same board, so a
// journal says which Loom drew it (replay never draws again).
// 0.2 (M7-T11): the global plan steers the drawing (waypoints, vias), with one shove retry. 0.3 (M7-T12): the
// plan's tuned settings (a step across 300, half the room, the shortest first) and a route that breaks
// clearance is dropped. 0.4 (M7-T12b, T12c): one rip-up try for each connection still left, and the journal
// says whether a clock limit may have fired. 0.5 (M7-T12e): the plan changes layer only where a through via
// fits (solvers::ViaSites), and the drawing places the via there. 0.6 (M7-T12f): tight pads' connections
// first, other nets' paths pay to pass them, and a try stuck near its end pad is drawn again from that end.
// 0.7 (M7-T12g): rip-up and reroute in passes (only the copper in the way taken out, a try kept if no worse).
// 0.8 (M7-T12p): KiCad patch 0011, so a via the passes take out no longer leaves its layers joined.
// 0.9 (M7-T12h): our own search finds each path in the passes (they replace T12g's), and the walk-around's
// clock is off. 1.0 (M7-T12i): the search looks 10 mm round the plan from the start, runs coarse first, and
// starts and ends at the pads' centre points; Loom writes the paths it finds itself, and KiCad's router draws
// only a path with a piece that collides. 2.0 (M7b-T8, ADR-0020 point 13): every pass on our own copper
// (solvers::RouteCopper): the first pass by our own search too, no shove retry, our own exact check before a
// path is written; KiCad's router only tries what the passes leave (the fallback).
inline constexpr const char* k_loomVersion = "2.0";

// M7b-T8: whether Loom's fallback (KiCad's router tries what Loom's own passes leave) runs when the job
// doesn't say. Off (the user's Q18 a, from gate G2's sheet made both ways): on three of four boards it drew
// nothing and cost time; a job that wants it turns it on.
inline constexpr bool k_isLoomFallbackOnByDefault = false;

struct RouteRequest
{
    std::string branchId; // empty or "main", as for a transaction
    std::optional<std::uint64_t> expectRevision;
    std::string intent;         // the journal entry's
    std::int32_t maxPasses = 0; // Freerouting's pass budget (-mp); 0: its own (100)
    // A safety stop (ROUTER_TIMEOUT, nothing changed); 0: none. Loom (M7-T12g): past it during its rip-up
    // passes, the drawing so far is taken in instead (LoomStats::isRipUpCutShort).
    std::int32_t timeBudgetMs = 0;
    // The board's own tracks (D1-T14, the user's answer to B153): kept exactly unless one of these says
    // otherwise; clear_existing wins over allow_rip_up.
    bool clearExisting = false; // route from an empty board, replacing the unlocked tracks
    bool allowRipUp = false;    // Freerouting may move the board's unlocked tracks
    // M7-T5 (B84): which router; "loom" (ours, ADR-0020; the default since M7b-T16, the user's Q26 a; it
    // keeps the board's tracks or clears them, and refuses allow_rip_up) or "freerouting" (by name). The
    // proto's RouteJob.router (M7-T6; empty there means this default).
    std::string router = k_loomName;
    // Loom only: the copper layers it may draw on, as KiCad numbers them (empty: every layer the board allows
    // each net, M7-T11, B315). The global plan picks among them; a connection drawn with no plan tries them
    // in this order.
    std::vector<std::int32_t> allowedLayers;
    // Loom only (M7b-T8, the user's Q18 a): the fallback on or off; unset: the default, off
    // (k_isLoomFallbackOnByDefault, read only through IsLoomFallbackOn). Off: KiCad's router draws nothing,
    // and what Loom's passes leave stays left (the trace's look and the cross-check, when asked, still use
    // KiCad's router, but change no route).
    std::optional<bool> loomFallback;

    bool operator==(const RouteRequest&) const = default;
};

// Whether a Loom job's fallback runs: the job's choice, or the default (off).
[[nodiscard]] inline bool IsLoomFallbackOn(const RouteRequest& request) noexcept
{
    return request.loomFallback.value_or(k_isLoomFallbackOnByDefault);
}

// What a request does with the board's own tracks.
[[nodiscard]] inline kicad::ExistingTracks ExistingTracksOf(const RouteRequest& request) noexcept
{
    if (request.clearExisting) {
        return kicad::ExistingTracks::k_Clear;
    }
    return request.allowRipUp ? kicad::ExistingTracks::k_RipUp : kicad::ExistingTracks::k_Keep;
}

// At most this many passes and this time budget (the proto's int32 fields allow more).
inline constexpr std::int32_t k_maxRoutePasses = 10'000;
inline constexpr std::int32_t k_maxRouteBudgetMs = 24 * 60 * 60 * 1000; // a day

// What a route did, without times (the same request on the same board gives the same report, unless Loom's
// rip-up passes were cut short by the time budget: LoomStats::isRipUpCutShort).
struct RouteReport
{
    kicad::RouterRun run;                 // also in the journal entry
    std::int64_t createdItems = 0;        // tracks, arcs and vias the session brought in
    std::int64_t removedItems = 0;        // the board's own unlocked tracks and vias it replaced
    std::int64_t sessionItemsSkipped = 0; // session items KiCad's import could not use
    // D1-T14: the board's connections (each net's pads less one, added up), the unrouted ones before and
    // after (KiCad's ratsnest, zones refilled after), and the copper after.
    std::int64_t connections = 0;
    std::int64_t unroutedBefore = 0;
    std::int64_t unroutedAfter = 0;
    core::Nm
        routedLength{}; // NOLINT(readability-redundant-member-init): "{}" for GCC, as in SessionTypes.hpp
    std::int64_t vias = 0;
    // M7b-T4 (BACKLOG B363): the vias after the route whose hole overlaps an earlier via hole of their own
    // net (kicad::BoardEditor::CountStackedVias), for any router; KiCad's own checks miss them where the
    // board's hole-to-hole minimum is 0.
    std::int64_t stackedVias = 0;
};

// The share of the board's connections routed after the route, 0 to 1 (1 for a board with none).
[[nodiscard]] inline double Completion(const RouteReport& report) noexcept
{
    if (report.connections <= 0) {
        return 1.0;
    }
    const std::int64_t routed = std::max<std::int64_t>(report.connections - report.unroutedAfter, 0);
    return static_cast<double>(routed) / static_cast<double>(report.connections);
}

// What Loom did, connection by connection (M7-T11): the same for the same board and job (unless the time
// budget cut the rip-up passes short), but not in the journal (replay never draws). Over gRPC: RouteReport's
// LoomCounts (M7b-T9, api/RouteMapping.cpp).
//
// M7b-T9 (BACKLOG B396): which fields Loom 2.0 fills. Loom 1.0's only, always 0 now: drawnFree, joined,
// drawnRetry, pathsWritten, pathsFellBack, stackedViasDropped, passedWaypoints. Kept, so the journal lines of
// both versions read alike. Some mean a little else in Loom 2.0: drawnPlanned is the first pass's, drawnRipUp
// the passes', and ripUpTries, searches, searchRefused and searchKept count the first pass's tries too.
struct LoomStats
{
    std::int64_t planned = 0;      // connections the global plan found a path for
    std::int32_t planRounds = 0;   // the plan's rounds
    std::int64_t planOverflow = 0; // tracks over room after its last round (0: settled)
    std::int64_t drawnPlanned = 0; // drawn along their plan, first time (Loom 2.0: by the first pass)
    std::int64_t drawnFree = 0;    // Loom 1.0 only: drawn with no plan, first time
    std::int64_t joined = 0;       // Loom 1.0 only: already joined by copper drawn for others
    std::int64_t drawnRetry = 0;   // Loom 1.0 only: drawn by the shove retry, on a new plan
    // M7-T12g: how many more connections are joined after the rip-up passes than before them. M7b-T10b: less
    // one for each connection a thermal repair opened and left open (thermalRedrawnLeft), so the counts
    // still add up; it can so go below 0.
    std::int64_t drawnRipUp = 0;
    std::int64_t failed = 0;      // not drawn
    std::int64_t notTried = 0;    // the layer rules leave no way (RouterRun::netsNotTried)
    std::int64_t ripUpTries = 0;  // M7-T12c: rip-up tries, kept or put back (Loom 2.0: the first pass's too)
    std::int32_t ripUpPasses = 0; // M7-T12g: rip-up passes run
    // M7-T12g: the job's time budget ran out during the rip-up passes, so they stopped there and the best
    // drawing so far was taken in (BACKLOG B334).
    bool isRipUpCutShort = false;
    // M7-T12h: the passes use our own search (solvers::PathSearch); ripUpTries, ripUpPasses, drawnRipUp and
    // isRipUpCutShort count its tries and passes as they counted T12g's (isRipUpCutShort also when the via
    // clean-up stopped for time). Also: the searches run (the passes' and the clean-up's), the tries whose
    // path didn't go in or didn't join its pads, the tries kept, and the vias the clean-up after the passes
    // took out.
    std::int64_t searches = 0;
    std::int64_t searchRefused = 0;
    std::int64_t searchKept = 0;
    // M7-T12i, Loom 1.0 only: the paths Loom wrote into KiCad's router's copy itself (the passes' and the
    // clean-up's), and the paths that went to KiCad's router instead because a piece of them collided there
    // (or the path had no piece at all), whether it then drew them or not.
    std::int64_t pathsWritten = 0;
    std::int64_t pathsFellBack = 0;
    // M7-T12j, Loom 1.0 only: the vias taken out because they stood exactly on an earlier via of their net
    // (after the first pass, the retry, and the passes with the clean-up; Loom 1.0's DropStackedVias).
    // viasCleaned (both versions): the vias the via clean-up took out.
    std::int64_t stackedViasDropped = 0;
    std::int64_t viasCleaned = 0;
    // M7b-T8 (Loom 2.0, the M7b plan's rule, point 3): the paths our own exact check refused before they were
    // written.
    std::int64_t ownCheckRefused = 0;
    // Of those, by what refused them: a wall of the board, another net's copper (the first pass and the
    // clean-up), or a via of the path's own net too near its new via.
    std::int64_t refusedByWalls = 0;
    std::int64_t refusedByCopper = 0;
    std::int64_t refusedByOwnVia = 0;
    // BACKLOG B399: of the connections the passes left, those with a pad at whose centre point no track of
    // their net's width can end (a wall stands too near it on every layer of the pad). No search was run for
    // them. A narrower track at the pad, or joining the pad away from its centre, might still do it (B400).
    std::int64_t noAccess = 0;
    // M7b-T8 (the rule's point 7): the connections left after the passes that KiCad's router tried in the
    // fallback, and how many more connections are joined after it than before. `failed` counts what is left
    // after it.
    std::int64_t fallbackTries = 0;
    std::int64_t drawnFallback = 0;
    // M7b-T10b (the thermal repair, kernel/LoomThermal.hpp): the pads (each with its layer) whose thermal
    // relief KiCad found starved before any repair, and those still starved at the last check; both -1 when
    // no check was made (no pad on the board joins a pour by a thermal relief, the repair is off, or the
    // drawing was cut short for time). Then the repairs that took copper out (at most 3), the connections
    // they opened (by what they took out, or by a try of their own), and how many of those are not joined in
    // the drawing Loom ends with (they are in `failed` too).
    std::int64_t thermalStarved = 0;
    std::int64_t thermalLeft = 0;
    std::int32_t thermalRounds = 0;
    std::int64_t thermalRedrawn = 0;
    std::int64_t thermalRedrawnLeft = 0;
    // L1-V2 (the M7c plan's T6a design, point 10; kernel/LoomPour.hpp): the power and ground joins.
    // - pourWalledIn: pads of nets with a pour that no track of their net's width can leave (walled in).
    // - pourNoSite: of them, those with no via site (nothing placed; the trace names why).
    // - pourJoined: joins that stand: the pour check found their via joined to the fill. pourVias: those vias
    //   (one a join: the same number, named apart as the vias down to a pour).
    // - pourThinStubs: of the joins that stand, those whose stub is thinner than the net's track width.
    // - pourUnjoined: join vias the pour check found not joined; of them pourViasKeptUnjoined stay as plain
    //   routing copper (another via of the net, or a track of the net from another layer, ends on the via),
    //   and pourDropped had their via taken out. Of the dropped, pourTrimmed kept the stub cut back to where
    //   other copper of the net ends; the others kept the whole stub (other copper touches its end) or lost
    //   it.
    // - pourViasUnchecked: placed join vias no pour check answered (a cancel came first, or the trial import
    //   refused the tracks).
    // - pourPlanFailed: the plan threw, so no join was placed.
    std::int64_t pourWalledIn = 0;
    std::int64_t pourNoSite = 0;
    std::int64_t pourJoined = 0;
    std::int64_t pourVias = 0;
    std::int64_t pourThinStubs = 0;
    std::int64_t pourUnjoined = 0;
    std::int64_t pourViasKeptUnjoined = 0;
    std::int64_t pourDropped = 0;
    std::int64_t pourTrimmed = 0;
    std::int64_t pourViasUnchecked = 0;
    bool pourPlanFailed = false;
    std::int64_t vias = 0; // in the drawing Loom ends with (the joins' vias too)
    // Loom 1.0 only: waypoints a route couldn't reach, so went on from (in kept routes and dropped ones).
    std::int64_t passedWaypoints = 0;
    // M7-T12b: the times KiCad's router stopped a step at a clock limit, counted from its own messages, only
    // when the session asks (SessionOptions::isCountingTimeLimits: check runs; it costs 6-13 % of Loom's
    // time). -1: not counted. Every route's journal entry says instead whether one may have fired
    // (kicad::RouterRun::mayHaveHitTimeLimit).
    std::int64_t walkaroundLimitsFired = -1;
    std::int64_t shoveLimitsFired = -1;
    // M7b-T7: KiCad's router's check of every piece of the finished route, only when the session asks
    // (SessionOptions::isCrossCheckingLoom); none: not checked.
    std::optional<kicad::CrossCheck> crossCheck;

    bool operator==(const LoomStats&) const = default;
};

// The times of a route, apart from its report.
struct RouteTiming
{
    // Freerouting: KiCad's DSN export and our edits to it. Loom 1.0: PNS's copy of the board. Loom 2.0: 0
    // (reading the board's walls is inside firstPassMs).
    double exportMs = 0.0;
    double routerMs = 0.0; // Freerouting, or Loom's drawing
    double importMs = 0.0; // KiCad's session or track import, the refill and the journal entry
    double refillMs = 0.0; // the zone refill, a part of importMs (M7-T6)
    double planMs = 0.0;   // Loom (M7-T11): reading the routing facts, the grid, the plan and the re-plan
    // Loom 1.0 (M7-T11): the shove retry's drawing; Loom 2.0 (M7b-T8): the fallback's. A part of routerMs.
    double retryMs = 0.0;
    double ripUpMs = 0.0; // Loom (M7-T12c, T12g, T12h): the passes and the via clean-up, a part of routerMs
    // Loom (M7-T12h): our own search's time, the clean-up's too, added up. Loom 1.0: a part of ripUpMs; Loom
    // 2.0 (M7b-T9, B396): the first pass's searches too, so a part of routerMs. A steady clock round each
    // search; never part of a result.
    double searchMs = 0.0;
    // Loom (M7-T12): the slowest single call into KiCad's router in each mode, for exit check 3: under 10 %
    // of that mode's clock limit (kicad::DrawLimits), so no limit changed a route.
    double slowestWalkaroundCallMs = 0.0;
    double slowestShoveCallMs = 0.0;
    // Loom 2.0 (M7b-T9): the first pass, reading the board's walls before it included; a part of routerMs.
    double firstPassMs = 0.0;
    // Loom (M7b-T10b): the thermal repair's checks (reading the board's thermal joins before the drawing,
    // then each check: a trial import with its refill, KiCad's count of the spokes, and the undo), and its
    // repairs (taking copper out and drawing again). Neither is a part of routerMs. Both 0 on a board with no
    // pad joined by a thermal relief.
    double thermalCheckMs = 0.0;
    double thermalRepairMs = 0.0;
    // L1-V2 (kernel/LoomPour.hpp): the pour check after the drawing (a trial import, KiCad's answer, the
    // undo, and taking out what it did not join); 0 when no join has a via. Not a part of routerMs.
    double pourCheckMs = 0.0;
};

struct RouteResult
{
    ApplyResult apply; // the ROUTE entry's revision, or the refusal
    std::optional<RouteReport>
        report; // set when the router gave a route (Freerouting's session, Loom's tracks)
    RouteTiming timing;
    std::optional<LoomStats> loom; // Loom's, when it drew (M7-T11)
};

} // namespace perfboard::kernel
