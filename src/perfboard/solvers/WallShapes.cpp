#include "perfboard/solvers/WallShapes.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/solvers/WallDistance.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::solvers {

namespace {

namespace wd = wall_distance;

// The distance from the line a-b to `shape`'s core (its width left out), and that width.
wd::SquaredDistance CoreDistance(const model::WallShape& shape, const model::Point a,
                                 const model::Point b) noexcept
{
    switch (shape.kind) {
    case model::WallShapeKind::k_Circle:
        return wd::LineToPoint(a, b, shape.a);
    case model::WallShapeKind::k_Line:
        return wd::LineToLine(a, b, shape.a, shape.b);
    case model::WallShapeKind::k_Box:
        return wd::LineToBox(a, b, shape.box);
    case model::WallShapeKind::k_Polygon:
        return wd::LineToPolygon(a, b, shape.points);
    case model::WallShapeKind::k_Chain:
        return wd::LineToChain(a, b, shape.points);
    }
    return wd::LineToBox(a, b, shape.box);
}

// The shape's width that counts beyond its core: a circle's, a line's or a chain's; 0 for a filled area.
std::int64_t CoreWidthNm(const model::WallShape& shape) noexcept
{
    switch (shape.kind) {
    case model::WallShapeKind::k_Circle:
    case model::WallShapeKind::k_Line:
    case model::WallShapeKind::k_Chain:
        return shape.widthNm.GetValue();
    case model::WallShapeKind::k_Box:
    case model::WallShapeKind::k_Polygon:
        return 0;
    }
    return 0;
}

bool IsOnLayer(const model::Wall& wall, const std::size_t layer) noexcept
{
    return ((wall.layers >> layer) & 1U) != 0;
}

// The search's clearance between `net` and `other` (none: no net) on copper layer `layer` (PathSearch's
// ClearanceWithNm).
std::int64_t ClearanceWithNm(const model::RoutingFacts& facts, const model::NetIndex net,
                             const std::optional<model::NetIndex> other, const std::size_t layer) noexcept
{
    const std::int64_t own = facts.SizesFor(net, layer).clearance.GetValue();
    const std::int64_t theirs = other ? facts.SizesFor(*other, layer).clearance.GetValue() : 0;
    return std::max({own, theirs, facts.minimums.clearance.GetValue()});
}

// The largest copper clearance over the wall's layers (a via meets the wall on all of them).
std::int64_t ViaClearanceNm(const model::RoutingFacts& facts, const model::Wall& wall,
                            const model::NetIndex net) noexcept
{
    std::int64_t largest = 0;
    for (std::size_t layer = 0; layer < facts.copperLayers.size(); ++layer) {
        if (IsOnLayer(wall, layer)) {
            largest = std::max(largest, ClearanceWithNm(facts, net, wall.net, layer));
        }
    }
    return largest;
}

bool IsOwnNet(const model::Wall& wall, const model::NetIndex net) noexcept
{
    return wall.net && wall.net->value == net.value;
}

bool IsTiedTo(const model::Wall& wall, const model::NetIndex net) noexcept
{
    return std::ranges::any_of(wall.tiedPads,
                               [net](const model::TiedPad& tied) { return tied.net.value == net.value; });
}

// What a wall asks of a piece (the header's point 2): a clearance from its shape, and for a via against a
// hole the hole-to-hole distance from its hole; either may be none.
struct Asks
{
    std::optional<std::int64_t> clearanceNm;
    std::optional<std::int64_t> holeToHoleNm;
};

// The clearance a piece keeps from the wall's copper (a hole's: its hole and copper clearance), before the
// wall's own clearance is taken in; nothing if the wall doesn't stop it.
std::optional<std::int64_t> RuleClearanceNm(const model::Wall& wall, const SearchCopper& piece,
                                            const model::NetIndex net,
                                            const model::RoutingFacts& facts) noexcept
{
    const bool isVia = piece.kind == CopperKind::k_Via;
    if (isVia ? wall.layers == 0 : !IsOnLayer(wall, piece.layer)) {
        return std::nullopt;
    }
    const std::int64_t copperNm =
        isVia ? ViaClearanceNm(facts, wall, net) : ClearanceWithNm(facts, net, wall.net, piece.layer);
    switch (wall.kind) {
    case model::WallKind::k_Keepout:
        if (isVia ? wall.noVias : wall.noTracks) {
            return 0;
        }
        return std::nullopt;
    case model::WallKind::k_Edge:
        return facts.minimums.copperEdgeClearance.GetValue();
    case model::WallKind::k_Hole:
        if (IsOwnNet(wall, net)) {
            return std::nullopt; // its own net's pad's hole: KiCad's same-net rule (hole to hole apart)
        }
        return std::max(facts.minimums.holeClearance.GetValue(), copperNm); // KiCad asks both
    case model::WallKind::k_PadCopper:
        if (isVia) {
            return copperNm; // no via in a pad, its own net's too
        }
        break;
    case model::WallKind::k_Text:
    case model::WallKind::k_DrawnCopper:
    case model::WallKind::k_Barcode:
    case model::WallKind::k_Dimension:
    case model::WallKind::k_Other:
    case model::WallKind::k_ThermalRing: // as copper of the pad's net: its own net passes, a via of it too
    case model::WallKind::k_PourRing:    // L1-V2: as a join via's copper: its own net passes
        break;
    }
    if (IsOwnNet(wall, net)) {
        return std::nullopt;
    }
    return copperNm;
}

// `isTieFree`: a net tie's items ask nothing of the nets they tie (the search's marking); else they ask as
// any other wall does (the exact check, outside the tied pads).
Asks AsksOf(const model::Wall& wall, const SearchCopper& piece, const model::RoutingFacts& facts,
            const bool isTieFree) noexcept
{
    PB_PRECONDITION(piece.net.has_value(), "CentreReachNm: a piece with no net");
    const model::NetIndex net = piece.net.value_or(model::NetIndex{});
    Asks asks;
    if (isTieFree && IsTiedTo(wall, net)) {
        return asks;
    }
    asks.clearanceNm = RuleClearanceNm(wall, piece, net, facts);
    if (asks.clearanceNm && wall.kind != model::WallKind::k_Keepout) {
        asks.clearanceNm = std::max(*asks.clearanceNm, wall.clearanceNm.GetValue()); // the larger stays
    }
    if (piece.kind == CopperKind::k_Via && wall.kind == model::WallKind::k_Hole) {
        asks.holeToHoleNm = facts.minimums.holeToHole.GetValue(); // every hole, its own net's too
    }
    return asks;
}

// Whether the piece's centre line lies on a tied pad of its own net (both ends within the pad's copper, on
// the piece's layer; the pads are convex but for custom ones, where this is a little kinder than KiCad's own
// test of the touching point).
bool IsOnItsTiedPad(const model::Wall& wall, const SearchCopper& piece) noexcept
{
    const model::NetIndex net = piece.net.value_or(model::NetIndex{});
    return std::ranges::any_of(wall.tiedPads, [&](const model::TiedPad& tied) {
        const bool isOnLayer =
            piece.kind == CopperKind::k_Via ? tied.layers != 0 : ((tied.layers >> piece.layer) & 1U) != 0;
        return tied.net.value == net.value && isOnLayer && GapNm(tied.shape, piece.a, piece.a) == 0 &&
               GapNm(tied.shape, piece.b, piece.b) == 0;
    });
}

// Half a width, rounded up (an odd width's half nm goes to the safe side).
std::int64_t HalfUpNm(const core::Nm widthNm) noexcept
{
    return (widthNm.GetValue() + 1) / 2;
}

SearchCopper CopperOf(const WallPiece& piece) noexcept
{
    SearchCopper copper;
    copper.kind = piece.kind == PieceKind::k_Via ? CopperKind::k_Via : CopperKind::k_Track;
    copper.net = piece.net;
    copper.layer = piece.layer;
    copper.a = piece.a;
    copper.b = piece.kind == PieceKind::k_Via ? piece.a : piece.b;
    copper.widthNm = piece.widthNm;
    copper.drillNm = piece.kind == PieceKind::k_Via ? piece.drillNm : core::Nm(0);
    return copper;
}

// Whether the piece's centre line is so far from the wall's box that it can't come within `reachNm` of it.
bool IsFarFrom(const model::WallShape& shape, const SearchCopper& piece, const std::int64_t reachNm) noexcept
{
    const model::Box box = model::BoundsOf(shape);
    const core::Nm reach(reachNm);
    return std::max(piece.a.x, piece.b.x) + reach < box.min.x ||
           std::min(piece.a.x, piece.b.x) - reach > box.max.x ||
           std::max(piece.a.y, piece.b.y) + reach < box.min.y ||
           std::min(piece.a.y, piece.b.y) - reach > box.max.y;
}

} // namespace

std::optional<std::int64_t> ShortOf(const model::WallShape& shape, const model::Point a, const model::Point b,
                                    const std::int64_t widthNm, const std::int64_t clearanceNm) noexcept
{
    PB_PRECONDITION(widthNm >= 0 && clearanceNm >= 0, "ShortOf: a width or clearance below 0");
    // Too close when twice the core distance is below twice the clearance plus both widths.
    const std::int64_t twiceReach = (2 * clearanceNm) + widthNm + CoreWidthNm(shape);
    const wd::SquaredDistance distance = CoreDistance(shape, a, b);
    if (!wd::IsTwiceBelow(distance, twiceReach)) {
        return std::nullopt;
    }
    const std::int64_t twiceShort = twiceReach - wd::TwiceFloor(distance);
    return (twiceShort + 1) / 2;
}

std::int64_t GapNm(const model::WallShape& shape, const model::Point a, const model::Point b) noexcept
{
    const std::int64_t twiceGap = wd::TwiceFloor(CoreDistance(shape, a, b)) - CoreWidthNm(shape);
    return twiceGap <= 0 ? 0 : twiceGap / 2;
}

namespace {

std::optional<std::int64_t> ReachOf(const Asks& asks, const SearchCopper& piece) noexcept
{
    std::optional<std::int64_t> reachNm;
    if (asks.clearanceNm) {
        reachNm = HalfUpNm(piece.widthNm) + *asks.clearanceNm;
    }
    if (asks.holeToHoleNm) {
        reachNm = std::max(reachNm.value_or(0), HalfUpNm(piece.drillNm) + *asks.holeToHoleNm);
    }
    return reachNm;
}

} // namespace

std::optional<std::int64_t> CentreReachNm(const model::Wall& wall, const SearchCopper& piece,
                                          const model::RoutingFacts& facts) noexcept
{
    return ReachOf(AsksOf(wall, piece, facts, true), piece);
}

std::optional<WallHit> CheckCopper(const model::RoutingWalls& walls, const std::size_t wall,
                                   const SearchCopper& piece, const model::RoutingFacts& facts) noexcept
{
    PB_PRECONDITION(wall < walls.walls.size(), "CheckCopper: no such wall");
    const model::Wall& one = walls.walls[wall];
    // A net tie's items: free for a tied net only where the piece lies on that net's tied pad (KiCad's rule).
    const bool isTieFree = IsTiedTo(one, piece.net.value_or(model::NetIndex{})) && IsOnItsTiedPad(one, piece);
    if (isTieFree) {
        return std::nullopt;
    }
    const Asks asks = AsksOf(one, piece, facts, false);
    const std::optional<std::int64_t> reachNm = ReachOf(asks, piece);
    if (!reachNm || IsFarFrom(one.shape, piece, *reachNm)) {
        return std::nullopt;
    }
    const std::optional<std::int64_t> shortNm = ShortOf(one.shape, piece.a, piece.b, 0, *reachNm);
    if (!shortNm) {
        return std::nullopt;
    }
    // Which ask set the reach: hole to hole only if it is the larger one.
    const bool isHoleToHole =
        asks.holeToHoleNm && (!asks.clearanceNm || HalfUpNm(piece.drillNm) + *asks.holeToHoleNm >
                                                       HalfUpNm(piece.widthNm) + *asks.clearanceNm);
    const std::int64_t clearanceNm =
        isHoleToHole ? asks.holeToHoleNm.value_or(0) : asks.clearanceNm.value_or(0);
    return WallHit{wall, clearanceNm, *shortNm, isHoleToHole};
}

std::optional<WallHit> CheckPiece(const model::RoutingWalls& walls, const std::size_t wall,
                                  const WallPiece& piece, const model::RoutingFacts& facts) noexcept
{
    return CheckCopper(walls, wall, CopperOf(piece), facts);
}

std::vector<WallHit> CheckPieceAgainstAll(const model::RoutingWalls& walls, const WallPiece& piece,
                                          const model::RoutingFacts& facts)
{
    return WallHitsOf(CopperOf(piece), walls, facts);
}

std::vector<WallHit> WallHitsOf(const SearchCopper& piece, const model::RoutingWalls& walls,
                                const model::RoutingFacts& facts)
{
    std::vector<WallHit> hits;
    for (std::size_t wall = 0; wall < walls.walls.size(); ++wall) {
        if (const std::optional<WallHit> hit = CheckCopper(walls, wall, piece, facts)) {
            hits.push_back(*hit);
        }
    }
    return hits;
}

// NOLINTBEGIN(bugprone-easily-swappable-parameters): two holes, either order gives the same answer
std::optional<std::int64_t> ViaHoleShort(const model::Point a, const core::Nm drillA, const model::Point b,
                                         const core::Nm drillB, const core::Nm holeToHole) noexcept
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    model::WallShape hole;
    hole.kind = model::WallShapeKind::k_Circle;
    hole.a = b;
    hole.b = b;
    hole.widthNm = drillB;
    return ShortOf(hole, a, a, drillA.GetValue(), holeToHole.GetValue());
}

void MarksOf(const model::WallShape& shape, const std::int64_t reachNm, std::vector<MarkShape>& marks)
{
    PB_PRECONDITION(reachNm >= 0, "MarksOf: a reach below 0");
    // Half a width, rounded up: an odd width's half nm goes to the safe side.
    const std::int64_t radiusNm = ((shape.widthNm.GetValue() + 1) / 2) + reachNm;
    const auto line = [&marks](const model::Point a, const model::Point b, const std::int64_t r) {
        marks.push_back({MarkKind::k_GrownLine, {}, a, b, r, nullptr});
    };
    switch (shape.kind) {
    case model::WallShapeKind::k_Circle:
        line(shape.a, shape.a, radiusNm);
        return;
    case model::WallShapeKind::k_Line:
        line(shape.a, shape.b, radiusNm);
        return;
    case model::WallShapeKind::k_Box:
        marks.push_back({MarkKind::k_GrownBox, shape.box, {}, {}, reachNm, nullptr});
        return;
    case model::WallShapeKind::k_Polygon:
        for (std::size_t k = 0; k < shape.points.size(); ++k) {
            line(shape.points[k], shape.points[(k + 1) % shape.points.size()], reachNm);
        }
        marks.push_back({MarkKind::k_Inside, {}, {}, {}, 0, &shape.points});
        return;
    case model::WallShapeKind::k_Chain:
        for (std::size_t k = 0; k + 1 < shape.points.size(); ++k) {
            line(shape.points[k], shape.points[k + 1], radiusNm);
        }
        return;
    }
}

bool IsCovered(const MarkShape& mark, const model::Point p) noexcept
{
    switch (mark.kind) {
    case MarkKind::k_GrownBox:
        return wd::IsTwiceAtMost(wd::LineToBox(p, p, mark.box), 2 * mark.radiusNm);
    case MarkKind::k_GrownLine:
        return wd::IsTwiceAtMost(wd::LineToPoint(mark.a, mark.b, p), 2 * mark.radiusNm);
    case MarkKind::k_Inside:
        return wd::IsInside(*mark.ring, p);
    }
    return false;
}

} // namespace perfboard::solvers
