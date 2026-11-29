// License: GPL-3.0-or-later (links KiCad).
//
// PnsDrawing (M7-T4, M7-T11): DetailRouter's drawing of one connection with KiCad's push-and-shove router.
// PnsDrawing.hpp and DetailRouter.hpp say what each does and why.
//
// A little over STRUCTURE.md's ~400 lines: the checks a route must pass before it is kept read best beside
// the drawing steps that make it.

#include "perfboard/kicad/PnsDrawing.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <pad.h>
#include <pns_item.h>
#include <pns_joint.h>
#include <pns_line.h>
#include <pns_node.h>
#include <pns_placement_algo.h>
#include <pns_segment.h>
#include <pns_sizes_settings.h>
#include <pns_topology.h>
#include <pns_via.h>
#include <utility>
#include <vector>

namespace perfboard::kicad {

namespace {

using Clock = std::chrono::steady_clock;

// One call into KiCad's router (StartRouting, Move, FixRoute, SwitchLayer, CommitRouting, StopRouting): its
// time counts in the try's total and in its slowest call (DrawTry::slowestCallMs, what PNS's clock limits
// could reach).
template <typename TCall> auto TimedCall(DrawTry& attempt, TCall&& call)
{
    const Clock::time_point start = Clock::now();
    auto result = std::forward<TCall>(call)();
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    attempt.durationMs += ms;
    attempt.slowestCallMs = std::max(attempt.slowestCallMs, ms);
    return result;
}

// Our own work between those calls (checks, snapping): it counts in the try's total only.
template <typename TCall> auto TimedOwn(DrawTry& attempt, TCall&& call)
{
    const Clock::time_point start = Clock::now();
    auto result = std::forward<TCall>(call)();
    attempt.durationMs += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    return result;
}

// True if `target` is joined to `start` by copper in `node` (tracks, arcs and vias). TOPOLOGY::ConnectedItems
// is an empty stub in KiCad, so this walks ConnectedJoints.
bool IsJoined(PNS::NODE& node, PNS::ITEM& start, const PNS::ITEM& target)
{
    const PNS::JOINT* startJoint = node.FindJoint(start.Anchor(0), &start);
    if (startJoint == nullptr) {
        return false;
    }
    PNS::TOPOLOGY topology(&node);
    for (const PNS::JOINT* joint : topology.ConnectedJoints(startJoint)) {
        for (const PNS::ITEM* link : joint->LinkList()) {
            if (link == &target) {
                return true;
            }
        }
    }
    return false;
}

// True if `item` (a track, arc or via in `node`) has a loose end, as KiCad's track_dangling and via_dangling
// see it: a track or arc with an end that touches nothing, or a via that joins copper on one layer only
// (every other item at its place sits on that one layer). Used to drop a route that leaves one (ADR-0020,
// point 5).
bool HasLooseEnd(PNS::NODE& node, PNS::ITEM& item)
{
    if (item.OfKind(PNS::ITEM::VIA_T)) {
        const PNS::JOINT* joint = node.FindJoint(item.Anchor(0), &item);
        if (joint == nullptr) {
            return true;
        }
        int onlyLayer = -1;
        for (const PNS::ITEM* link : joint->LinkList()) {
            if (link == &item) {
                continue;
            }
            if (link->Layers().IsMultilayer() || (onlyLayer >= 0 && link->Layer() != onlyLayer)) {
                return false; // copper on two layers (or a through-hole pad, on all)
            }
            onlyLayer = link->Layer();
        }
        return true;
    }
    return std::ranges::any_of(std::array{0, 1}, [&node, &item](const int end) {
        const PNS::JOINT* joint = node.FindJoint(item.Anchor(end), &item);
        return joint == nullptr || joint->LinkCount() < 2;
    });
}

// True if, in `node` (what a fixed route would commit), a pair joined earlier no longer is (ADR-0020,
// point 5).
bool BreaksJoined(PNS::NODE& node, const std::vector<JoinedPads>& joined)
{
    return std::ranges::any_of(joined,
                               [&](const JoinedPads& pads) { return !IsJoined(node, *pads.from, *pads.to); });
}

// What a fixed route would commit (`node`), against PNS's root copy: the items it adds or moves, and those it
// takes away.
struct RouteChange
{
    PNS::NODE::ITEM_VECTOR removed;
    PNS::NODE::ITEM_VECTOR added;

    explicit RouteChange(PNS::NODE& node) { node.GetUpdatedItems(removed, added); }
};

// True if a track or arc the route adds or moves has an end that touches nothing, or a via it adds joins one
// layer only: shove can leave such a stub behind (B312) even when every joined pair stays joined, by another
// path.
bool LeavesLooseEnd(PNS::NODE& node, const RouteChange& change)
{
    return std::ranges::any_of(change.added, [&node](PNS::ITEM* item) {
        return item->OfKind(PNS::ITEM::VIA_T | PNS::ITEM::SEGMENT_T | PNS::ITEM::ARC_T) &&
               HasLooseEnd(node, *item);
    });
}

// True if a track, arc or via the route adds or moves breaks PNS's clearance check, the one it draws by: too
// close to another net's copper (a short is the worst case), a hole too close to any hole, the board's edge
// or a keepout. In shove mode PNS's own last check before fixing a route looks at pads only
// (LINE_PLACER::FixRoute, "consider only solids in shove mode"), so a shoved route can break it: M7-T12 found
// such a short on One-Air-Max.
bool BreaksClearance(PNS::NODE& node, const RouteChange& change)
{
    return std::ranges::any_of(change.added, [&node](const PNS::ITEM* item) {
        return item->OfKind(PNS::ITEM::SEGMENT_T | PNS::ITEM::ARC_T | PNS::ITEM::VIA_T) &&
               node.CheckColliding(item).has_value();
    });
}

// The vias a fixed route adds, less those it takes away: in shove mode an earlier via that is pushed is taken
// away and added again, and counts nothing.
std::int32_t ViasAdded(const RouteChange& change)
{
    const auto vias = [](const PNS::NODE::ITEM_VECTOR& items) {
        return std::ranges::count_if(items,
                                     [](const PNS::ITEM* item) { return item->OfKind(PNS::ITEM::VIA_T); });
    };
    return static_cast<std::int32_t>(vias(change.added) - vias(change.removed));
}

// Starts a route at `start` (a pad's item) on `layer`, with the sizes PNS takes from the rules there. It
// starts at the item's anchor, where PNS joins the pad (a pad with an offset has its copper elsewhere),
// as KiCad's own router tool does (pns_tool_base.cpp). False if PNS refuses.
bool StartOnLayer(PNS::ROUTER& router, ScreenFreeIface& iface, DrawTry& attempt, PNS::ITEM* start,
                  const PCB_LAYER_ID layer)
{
    const VECTOR2I startPoint = start->Anchor(0);
    PNS::SIZES_SETTINGS sizes(router.Sizes());
    ImportSizesAt(iface, start, layer, sizes);
    router.UpdateSizes(sizes);
    const int pnsLayer = iface.GetPNSLayerFromBoardLayer(layer);
    return TimedCall(attempt, [&] { return router.StartRouting(startPoint, start, pnsLayer); });
}

// ROUTER::Finish's moves toward `point` (pns_router.cpp): up to 5 Move calls while the head still moves.
// True if the head ends there.
bool MoveTo(PNS::ROUTER& router, DrawTry& attempt, const VECTOR2I& point, PNS::ITEM* endItem)
{
    constexpr int k_finishMoves = 5;
    PNS::PLACEMENT_ALGO* placer = router.Placer();
    for (int move = 0; move < k_finishMoves; ++move) {
        const VECTOR2I before = placer->CurrentEnd();
        TimedCall(attempt, [&] { return router.Move(point, endItem); });
        if (placer->CurrentEnd() == before) {
            break;
        }
    }
    return placer->CurrentEnd() == point;
}

// M7-T12f: MoveTo the named end of a route that followed its plan. True if the head got there; if not, the
// try is marked stuck near its end when the head stopped within k_nearEnd of it (Loom then draws it once more
// from that end).
bool ReachEnd(PNS::ROUTER& router, DrawTry& attempt, const VECTOR2I& end, PNS::ITEM* endItem)
{
    if (MoveTo(router, attempt, end, endItem)) {
        return true;
    }
    const VECTOR2I gap = router.Placer()->CurrentEnd() - end;
    const std::int64_t nearNm = k_nearEnd.GetValue();
    attempt.isStuckNearEnd = gap.SquaredEuclideanNorm() <= nearNm * nearNm;
    return false;
}

// MoveTo the named end, then FixRoute if it got there. True if the route was fixed.
bool DriveToEnd(PNS::ROUTER& router, DrawTry& attempt, const VECTOR2I& end, PNS::ITEM* endItem)
{
    return MoveTo(router, attempt, end, endItem) &&
           TimedCall(attempt, [&] { return router.FixRoute(end, endItem, false, false); });
}

void StopRouting(PNS::ROUTER& router, DrawTry& attempt)
{
    TimedCall(attempt, [&] {
        router.StopRouting();
        return true;
    });
}

// A route fixed at its end: committed into PNS's copy unless it breaks a joined pair, leaves a loose end or
// breaks clearance (ADR-0020, point 5). True if kept; then the pair goes into `joined` if PNS
// sees it joined (so the check can rely on it).
bool KeepIfSound(PNS::ROUTER& router, DrawTry& attempt, PNS::ITEM& start, PNS::ITEM& target,
                 std::vector<JoinedPads>& joined)
{
    std::int32_t vias = 0;
    const bool isBreaking = TimedOwn(attempt, [&] {
        PNS::NODE& result = *router.Placer()->CurrentNode(true);
        const RouteChange change(result);
        vias = ViasAdded(change);
        return BreaksJoined(result, joined) || LeavesLooseEnd(result, change) ||
               BreaksClearance(result, change);
    });
    if (isBreaking) {
        ++attempt.droppedRoutes;
        return false;
    }
    TimedCall(attempt, [&] {
        router.CommitRouting();
        return true;
    });
    attempt.vias = vias;
    if (IsJoined(*router.GetWorld(), start, target)) {
        joined.push_back({&start, &target});
    }
    return true;
}

// The nearest place to `at` that `isClear` takes: `at` itself, then ring by ring (four square rings, a
// quarter of `reachNm` apart, so the last is `reachNm` out along an axis and 1.41 times that on a diagonal;
// each from east round to north-east), so the same input gives the same place. `at` if none is clear. Draw
// checks that every place stays inside KiCad's coordinates (DetailRouter.cpp, ProblemOf).
template <typename TIsClear>
VECTOR2I NearestClear(const VECTOR2I& at, const std::int64_t reachNm, const TIsClear& isClear)
{
    if (isClear(at)) {
        return at;
    }
    constexpr std::int64_t k_rings = 4;
    constexpr std::array<std::array<std::int64_t, 2>, 8> k_directions{
        {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}}};
    for (std::int64_t ring = 1; ring <= k_rings; ++ring) {
        const std::int64_t stepNm = reachNm * ring / k_rings;
        for (const std::array<std::int64_t, 2>& direction : k_directions) {
            const VECTOR2I place(static_cast<int>(at.x + (direction[0] * stepNm)),
                                 static_cast<int>(at.y + (direction[1] * stepNm)));
            if (stepNm > 0 && isClear(place)) {
                return place;
            }
        }
    }
    return at;
}

// The net of the route under way.
PNS::NET_HANDLE CurrentNet(const PNS::ROUTER& router)
{
    const std::vector<PNS::NET_HANDLE> nets = router.GetCurrentNets();
    return nets.empty() ? nullptr : nets.front();
}

// Where a track waypoint goes: clear of other nets' copper for a track of the route's width on `pnsLayer`.
VECTOR2I SnapTrack(PNS::ROUTER& router, const int pnsLayer, const VECTOR2I& at, const std::int64_t reachNm)
{
    PNS::NODE& node = *router.Placer()->CurrentNode();
    const PNS::NET_HANDLE net = CurrentNet(router);
    const int widthNm = router.Sizes().TrackWidth();
    return NearestClear(at, reachNm, [&](const VECTOR2I& place) {
        PNS::SEGMENT probe(SEG(place, place), net);
        probe.SetWidth(widthNm);
        probe.SetLayer(pnsLayer);
        return !node.CheckColliding(&probe).has_value();
    });
}

// Where a via goes: clear of other nets' copper, and of every pad (no via in a pad, even the net's own).
VECTOR2I SnapVia(PNS::ROUTER& router, const VECTOR2I& at, const std::int64_t reachNm)
{
    PNS::NODE& node = *router.Placer()->CurrentNode();
    const PNS::NET_HANDLE net = CurrentNet(router);
    const PNS::SIZES_SETTINGS& sizes = router.Sizes();
    const PNS_LAYER_RANGE layers = router.GetInterface()->GetViaLayerRange(sizes);
    PNS::COLLISION_SEARCH_OPTIONS anyPad;
    anyPad.m_differentNetsOnly = false;
    anyPad.m_kindMask = PNS::ITEM::SOLID_T;
    return NearestClear(at, reachNm, [&](const VECTOR2I& place) {
        PNS::VIA probe(place, layers, sizes.ViaDiameter(), sizes.ViaDrill(), net, sizes.ViaType());
        return !node.CheckColliding(&probe).has_value() && !node.CheckColliding(&probe, anyPad).has_value();
    });
}

// True if the route under way would end in a via.
bool EndsWithVia(PNS::ROUTER& router)
{
    const PNS::ITEM_SET traces = router.Placer()->Traces();
    return traces.Size() == 1 && traces[0]->OfKind(PNS::ITEM::LINE_T) &&
           // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): kind checked, as KiCad does
           static_cast<const PNS::LINE*>(traces[0])->EndsWithVia();
}

// A through via at `at` from `layer` to `next`, as KiCad's router tool places one (router_tool.cpp,
// handleLayerSwitch and switchLayerOnViaPlacement): the layer pair set, the via toggled on, the route moved
// there and fixed, the layer switched, and the new layer's sizes read again (PNS keeps the start layer's).
// False if the route doesn't end in a via there; then it must be stopped.
bool PlaceVia(PNS::ROUTER& router, ScreenFreeIface& iface, DrawTry& attempt, PNS::ITEM* start,
              const VECTOR2I& at, const PCB_LAYER_ID layer, const PCB_LAYER_ID next)
{
    PNS::PLACEMENT_ALGO* placer = router.Placer();
    const VECTOR2I before = placer->CurrentStart();
    if (at == before) {
        return false; // a via where the route stands would end its placement (LINE_PLACER::FixRoute)
    }
    PNS::SIZES_SETTINGS sizes(router.Sizes());
    sizes.ClearLayerPairs();
    sizes.AddLayerPair(iface.GetPNSLayerFromBoardLayer(layer), iface.GetPNSLayerFromBoardLayer(next));
    router.UpdateSizes(sizes);
    if (!router.IsPlacingVia()) {
        router.ToggleViaPlacement();
    }
    static_cast<void>(MoveTo(router, attempt, at, nullptr)); // the via may be pushed clear of other copper
    if (!TimedOwn(attempt, [&] { return EndsWithVia(router); })) {
        return false;
    }
    TimedCall(attempt, [&] { return router.FixRoute(at, nullptr, false, false); });
    if (placer->CurrentNode() == nullptr || placer->CurrentStart() == before) {
        return false; // not fixed, or the placement ended
    }
    if (!TimedCall(attempt, [&] { return router.SwitchLayer(iface.GetPNSLayerFromBoardLayer(next)); })) {
        return false;
    }
    ImportSizesAt(iface, start, next, sizes);
    router.UpdateSizes(sizes);
    return true;
}

// A track waypoint: the route moved to it and fixed there. One the route can't reach (or fix) is passed
// over: the next Move goes from the last fixed place. False if the placement ended; then it must be stopped.
bool PassWaypoint(PNS::ROUTER& router, DrawTry& attempt, const VECTOR2I& at)
{
    PNS::PLACEMENT_ALGO* placer = router.Placer();
    const VECTOR2I before = placer->CurrentStart();
    if (!MoveTo(router, attempt, at, nullptr)) {
        ++attempt.passedWaypoints;
        return true;
    }
    TimedCall(attempt, [&] { return router.FixRoute(at, nullptr, false, false); });
    if (placer->CurrentNode() == nullptr) {
        return false;
    }
    if (placer->CurrentStart() == before && before != at) {
        ++attempt.passedWaypoints; // not fixed (it would collide): the head stays and moves on
    }
    return true;
}

} // namespace

DrawTry DrawFree(PNS::ROUTER& router, ScreenFreeIface& iface, const PadPair& pads,
                 const std::vector<PCB_LAYER_ID>& layers, std::vector<JoinedPads>& joined)
{
    const PAD& fromPad = *pads.from;
    DrawTry attempt;
    PNS::NODE& world = *router.GetWorld();
    PNS::ITEM* start = world.FindItemByParent(&fromPad);
    PNS::ITEM* target = world.FindItemByParent(pads.to);
    if (start == nullptr || target == nullptr) {
        attempt.outcome = DrawOutcome::k_NotStarted;
        return attempt;
    }
    if (TimedOwn(attempt, [&] { return IsJoined(world, *start, *target); })) {
        attempt.outcome = DrawOutcome::k_Joined;
        joined.push_back({start, target});
        return attempt;
    }
    bool isStarted = false;
    for (const PCB_LAYER_ID layer : layers) {
        const int pnsLayer = iface.GetPNSLayerFromBoardLayer(layer);
        if (!fromPad.IsOnLayer(layer) || !start->Layers().Overlaps(pnsLayer) ||
            !target->Layers().Overlaps(pnsLayer) || !StartOnLayer(router, iface, attempt, start, layer)) {
            continue;
        }
        isStarted = true;
        if (DriveToEnd(router, attempt, target->Anchor(0), target) &&
            KeepIfSound(router, attempt, *start, *target, joined)) {
            attempt.outcome = DrawOutcome::k_Drawn;
            attempt.layer = static_cast<std::int32_t>(layer);
            return attempt;
        }
        StopRouting(router, attempt);
    }
    attempt.outcome = isStarted ? DrawOutcome::k_Failed : DrawOutcome::k_NotStarted;
    return attempt;
}

DrawTry DrawPlanned(PNS::ROUTER& router, ScreenFreeIface& iface, const PadPair& pads,
                    const DrawConnection& connection, std::vector<JoinedPads>& joined)
{
    DrawTry attempt;
    attempt.isPlanned = true;
    PNS::NODE& world = *router.GetWorld();
    PNS::ITEM* start = world.FindItemByParent(pads.from);
    PNS::ITEM* target = world.FindItemByParent(pads.to);
    const auto startLayer = static_cast<PCB_LAYER_ID>(connection.layer);
    const auto endLayer = static_cast<PCB_LAYER_ID>(
        connection.waypoints.empty() ? connection.layer : connection.waypoints.back().layer);
    const bool isOnEnds = start != nullptr && target != nullptr && pads.from->IsOnLayer(startLayer) &&
                          start->Layers().Overlaps(iface.GetPNSLayerFromBoardLayer(startLayer)) &&
                          target->Layers().Overlaps(iface.GetPNSLayerFromBoardLayer(endLayer));
    if (!isOnEnds) {
        attempt.outcome = DrawOutcome::k_NotStarted;
        return attempt;
    }
    if (TimedOwn(attempt, [&] { return IsJoined(world, *start, *target); })) {
        attempt.outcome = DrawOutcome::k_Joined;
        joined.push_back({start, target});
        return attempt;
    }
    if (!StartOnLayer(router, iface, attempt, start, startLayer)) {
        attempt.outcome = DrawOutcome::k_NotStarted;
        return attempt;
    }
    const std::int64_t reachNm = connection.snapReach.GetValue();
    PCB_LAYER_ID layer = startLayer;
    bool isFollowing = true;
    for (const DrawWaypoint& waypoint : connection.waypoints) {
        const VECTOR2I at(static_cast<int>(waypoint.at.x.GetValue()),
                          static_cast<int>(waypoint.at.y.GetValue()));
        const auto next = static_cast<PCB_LAYER_ID>(waypoint.layer);
        if (next != layer) {
            const VECTOR2I place = TimedOwn(attempt, [&] { return SnapVia(router, at, reachNm); });
            isFollowing = PlaceVia(router, iface, attempt, start, place, layer, next);
            layer = next;
        } else {
            const int pnsLayer = iface.GetPNSLayerFromBoardLayer(layer);
            const VECTOR2I place =
                TimedOwn(attempt, [&] { return SnapTrack(router, pnsLayer, at, reachNm); });
            isFollowing = PassWaypoint(router, attempt, place);
        }
        if (!isFollowing) {
            break;
        }
    }
    const VECTOR2I end = target->Anchor(0);
    const bool isAtEnd = isFollowing && ReachEnd(router, attempt, end, target);
    if (isAtEnd && TimedCall(attempt, [&] { return router.FixRoute(end, target, false, false); }) &&
        KeepIfSound(router, attempt, *start, *target, joined)) {
        attempt.outcome = DrawOutcome::k_Drawn;
        attempt.layer = static_cast<std::int32_t>(startLayer);
        return attempt;
    }
    StopRouting(router, attempt);
    attempt.outcome = DrawOutcome::k_Failed;
    return attempt;
}

} // namespace perfboard::kicad
