// The step-by-step drawing's search for a place that rules 5b and 5d share (M8b2-T8b, T8d, T8e; T2.11): the
// wiring search from the end of a pin's stub to the nearest free place of a list, on a copy of the page's
// grid whose start is opened where only a rounding of a box closes it, and the test that no wire it found
// meets a wall of the page as it is (B929 item 3, M8b2-T8f). Split out of TidyStepRoom.cpp for its length at
// M8b2-T8f. See TidyStepRoom.hpp.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/TidyStepRoom.hpp"
#include "perfboard/schematic/TidyWiring.hpp"
#include "perfboard/schematic/WireRouter.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::tidy_detail {

namespace {

// The way a wire along x or y runs from its first end to its second (y down on the page).
Direction WayOf(const WireNm& wire)
{
    if (wire.aNm.xNm == wire.bNm.xNm) {
        return wire.aNm.yNm < wire.bNm.yNm ? Direction::k_Down : Direction::k_Up;
    }
    return wire.aNm.xNm < wire.bNm.xNm ? Direction::k_Right : Direction::k_Left;
}

// The wiring search from the end of the pin's stub, leaving it each of the ways `leaves`, to the nearest of
// `spots` (their entries are the goals): a net of two pieces, the spots first (the tree), the pin second (it
// searches). Each spot is a stub from its entry to its point, closed to the search but where it is a terminal
// (another spot's entry). The tree's one pin is at the end of the label's own pin, which the search may not
// enter anyway: a pin at each spot would close every spot that is another spot's entry (a pin end is closed
// even where a terminal is), and in step 3 every point near the pin is one, so the search would reach
// nothing. The spot reached and the search's wires, or nullopt when no spot is reached within the router's
// limits. `grid` is taken by value: the router draws its wires and the net's pin ends into the grid it is
// given, and the page's grid must stay as it is for the next try.
std::optional<std::pair<LabelSpot, std::vector<WireNm>>>
SearchToSpots(RoutingGrid grid, const std::string& net, const PinPlace& pin,
              const std::vector<LabelSpot>& spots, const std::vector<Direction>& leaves)
{
    NetToRoute route;
    route.name = net;
    NetPiece goals;
    goals.pins.push_back(PiecePin{PinRef{"#label", {}}, pin.atNm, {}});
    for (const LabelSpot& spot : spots) {
        goals.stubs.push_back({EntryOf(spot), spot.atNm});
        goals.terminals.push_back({EntryOf(spot), Opposite(spot.runs)});
    }
    NetPiece own;
    const PointNm start = Step(pin.atNm, pin.outward, k_stubSteps * k_gridNm);
    own.pins.push_back(PiecePin{pin.pin, pin.atNm, {}});
    own.stubs.push_back({pin.atNm, start});
    for (const Direction leave : leaves) {
        own.terminals.push_back({start, leave});
    }
    own.id = 1;
    route.pieces = {std::move(goals), std::move(own)};
    WireRouter router; // its own prices and limits (the wire's length, the detour rule, the crossings)
    const RoutedNet routed = router.RouteNet(grid, route);
    const JoinAttempt& attempt = routed.attempts.front();
    if (attempt.failure || attempt.wires.empty()) {
        return std::nullopt;
    }
    const WireNm& last = attempt.wires.back();
    const PointNm entry = last.bNm;
    const Direction arrives = WayOf(last);
    const auto spot = std::ranges::find_if(spots, [&](const LabelSpot& candidate) {
        return EntryOf(candidate) == entry && arrives != Opposite(candidate.runs);
    });
    if (spot == spots.end()) {
        return std::nullopt;
    }
    return std::make_pair(*spot, attempt.wires);
}

// Whether the straight wire `wire` has a point in `box` (its edges included), anywhere along it.
bool Crosses(const Box& box, const WireNm& wire) noexcept
{
    return std::min(wire.aNm.xNm, wire.bNm.xNm) <= box.maxNm.xNm &&
           std::max(wire.aNm.xNm, wire.bNm.xNm) >= box.minNm.xNm &&
           std::min(wire.aNm.yNm, wire.bNm.yNm) <= box.maxNm.yNm &&
           std::max(wire.aNm.yNm, wire.bNm.yNm) >= box.minNm.yNm;
}

// Whether the straight wire `wire` passes inside `box`, its edges left out: a wire may run along the edge of
// its own part's body, where A3's margin puts the pins' ends and the first point out of it.
bool Enters(const Box& box, const WireNm& wire) noexcept
{
    return std::min(wire.aNm.xNm, wire.bNm.xNm) < box.maxNm.xNm &&
           std::max(wire.aNm.xNm, wire.bNm.xNm) > box.minNm.xNm &&
           std::min(wire.aNm.yNm, wire.bNm.yNm) < box.maxNm.yNm &&
           std::max(wire.aNm.yNm, wire.bNm.yNm) > box.minNm.yNm;
}

// Whether `point` lies on the pin's own lane: on the line out of its end the way it points, at its end or
// past it.
bool IsOnOwnLane(const PinPlace& pin, const PointNm point) noexcept
{
    const PointNm way = Step(PointNm{0, 0}, pin.outward, 1);
    const std::int64_t xNm = point.xNm - pin.atNm.xNm;
    const std::int64_t yNm = point.yNm - pin.atNm.yNm;
    return xNm * way.yNm == yNm * way.xNm && (xNm * way.xNm) + (yNm * way.yNm) >= 0;
}

// The grid the search runs on (B919, M8b2-T8e; TidyStepRoom.hpp, SearchPlaces): `grid` with the points at the
// search's start opened that only a rounding of a box, or the pin's own unit's body along its own lane,
// closes. A point is opened only when the step to it meets no other wall as it is either (B929 item 3,
// M8b2-T8f): a box narrower than a grid step between two points, which the grid rounds out over both, still
// closes the way between them.
RoutingGrid OpenAtStart(RoutingGrid grid, const StartWalls& walls, const PinPlace& pin,
                        const std::vector<Direction>& leaves)
{
    const auto isHeldBy = [](const std::optional<Box>& wall, const PointNm point) {
        return wall.has_value() && Holds(*wall, point);
    };
    const auto isFreeOfOthers = [&walls](const WireNm& step) {
        return std::ranges::none_of(walls.others, [&step](const Box& wall) { return Crosses(wall, step); });
    };
    PointNm before = pin.atNm;
    for (std::int32_t step = 1; step <= k_stubSteps + k_placeScanSteps; ++step) {
        const PointNm point = Step(pin.atNm, pin.outward, step * k_gridNm);
        if (step > k_stubSteps && !isHeldBy(walls.ownBody, point)) {
            break;
        }
        if (isFreeOfOthers({before, point})) {
            grid.OpenWall(point);
        }
        before = point;
    }
    const PointNm start = Step(pin.atNm, pin.outward, k_stubSteps * k_gridNm);
    for (const Direction leave : leaves) {
        const PointNm point = Step(start, leave, k_gridNm);
        if (isFreeOfOthers({start, point}) && !isHeldBy(walls.ownBody, point)) {
            grid.OpenWall(point);
        }
    }
    return grid;
}

} // namespace

namespace {

// One place the search reached, with its wires: its drawing when `tests.keep` keeps it, else nullopt with
// `why` said. B929 item 3 (M8b2-T8f): a wire that meets a wall as it is is never kept, though the grid let it
// through (a body box between two grid points closes neither); the review of M8b2-T8f: that has its own
// words, k_WireMeetsAWall, unless a place before failed the page's checks. Either way the caller counts a
// try.
std::optional<std::vector<DrawnItem>> TryPlace(const StartWalls& walls, const PinPlace& pin,
                                               const SpotTests& tests, const LabelSpot& spot,
                                               const std::vector<WireNm>& wires, LabelNotMoved& why)
{
    const bool meetsAWall =
        MeetsAWall(walls, pin, {EntryOf(spot), spot.atNm}) ||
        std::ranges::any_of(wires, [&](const WireNm& wire) { return MeetsAWall(walls, pin, wire); });
    if (meetsAWall) {
        why = why == LabelNotMoved::k_FailsChecks ? why : LabelNotMoved::k_WireMeetsAWall;
        return std::nullopt;
    }
    std::optional<std::vector<DrawnItem>> kept = tests.keep(spot, wires);
    if (!kept.has_value()) {
        why = LabelNotMoved::k_FailsChecks;
    }
    return kept;
}

} // namespace

bool MeetsAWall(const StartWalls& walls, const PinPlace& pin, const WireNm& wire)
{
    if (std::ranges::any_of(walls.others, [&wire](const Box& wall) { return Crosses(wall, wire); })) {
        return true;
    }
    const bool isOwnWayOut = IsOnOwnLane(pin, wire.aNm) && IsOnOwnLane(pin, wire.bNm);
    return walls.ownBody.has_value() && Enters(*walls.ownBody, wire) && !isOwnWayOut;
}

StartWalls StartWallsOf(const PageDrawing& drawing, const std::vector<DrawnItem>& rest, const PinPlace& pin)
{
    StartWalls walls;
    for (const PartDrawing& part : drawing.parts) {
        for (const auto& [unit, box] : part.bodyBoxes) {
            if (part.refdes == pin.pin.refdes && unit == pin.unit) {
                walls.ownBody = box;
            } else {
                walls.others.push_back(box);
            }
        }
    }
    for (const DrawnItem& item : rest) {
        if (const std::optional<Box> wall = ExactWallOf(item)) {
            walls.others.push_back(*wall);
        }
    }
    return walls;
}

std::optional<std::vector<DrawnItem>> SearchPlaces(const RoutingGrid& grid, const StartWalls& walls,
                                                   const std::string& net, const PinPlace& pin,
                                                   const std::vector<SpotPass>& passes,
                                                   const SpotTests& tests, LabelNotMoved& why)
{
    const std::vector<Direction> leaves =
        tests.leaves.empty() ? std::vector<Direction>{pin.outward} : tests.leaves;
    const RoutingGrid open = OpenAtStart(grid, walls, pin, leaves);
    why = LabelNotMoved::k_NoPlace;
    std::set<LabelSpot> failed; // the places whose drawing was not kept, by any pass
    std::int32_t tries = 0;
    for (const SpotPass& pass : passes) {
        tries = pass.isNewStep ? 0 : tries;
        std::vector<LabelSpot> spots;
        std::ranges::copy_if(pass.spots, std::back_inserter(spots), [&](const LabelSpot& spot) {
            return !failed.contains(spot) && tests.quickLook(spot);
        });
        bool isOnCanvas = false;
        while (tries < k_labelPlaceTries && !spots.empty()) {
            const auto found = SearchToSpots(open, net, pin, spots, leaves);
            if (!isOnCanvas && (!found.has_value() || !tests.isFree(found->first))) {
                // A place the canvas finds taken also closes its points to the search: drop every such place.
                std::erase_if(spots, [&](const LabelSpot& spot) { return !tests.isFree(spot); });
                isOnCanvas = true;
                continue;
            }
            if (!found.has_value()) {
                break;
            }
            std::erase(spots, found->first);
            if (std::optional<std::vector<DrawnItem>> kept =
                    TryPlace(walls, pin, tests, found->first, found->second, why)) {
                return kept;
            }
            failed.insert(found->first);
            ++tries;
        }
    }
    return std::nullopt;
}

} // namespace perfboard::schematic::tidy_detail
