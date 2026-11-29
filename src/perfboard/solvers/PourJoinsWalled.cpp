// PourJoins (L1-V2): the walled-in test (PourJoins.hpp's point 1). The site choice is PourJoins.cpp.

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/solvers/PourJoins.hpp"
#include "perfboard/solvers/RoutePieces.hpp"
#include "perfboard/solvers/WallDistance.hpp"
#include "perfboard/solvers/WallShapes.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::solvers {

namespace {

// How far round a pad its cells' walls are looked for, at the least: grown by the largest reach a wall can
// ask there (WalledOn), so a wall that can close one of its cells is never left out.
constexpr std::int64_t k_cellWallsNm = 5'000'000;

bool IsOn(const std::uint64_t mask, const std::size_t layer) noexcept
{
    return ((mask >> layer) & 1U) != 0;
}

// The facts' layers among `kicadLayers` (bit n: KiCad's layer n), as a mask of layer indices.
std::uint64_t IndexMaskOf(const std::uint64_t kicadLayers, const model::RoutingFacts& facts) noexcept
{
    std::uint64_t mask = 0;
    for (std::size_t i = 0; i < facts.copperLayers.size(); ++i) {
        if (((kicadLayers >> static_cast<unsigned>(facts.copperLayers[i].number)) & 1U) != 0) {
            mask |= std::uint64_t{1} << i;
        }
    }
    return mask;
}

std::int64_t FloorDiv(const std::int64_t v, const std::int64_t d) noexcept
{
    return (v >= 0 ? v : v - (d - 1)) / d;
}

// The search's FirstIndexFrom and LastIndexTo (PathSearch.cpp): the first and last cell whose centre is at
// least `low`, at most `high`.
std::int64_t FirstIndexFrom(const std::int64_t low) noexcept
{
    return -FloorDiv(-(low - (k_searchCellNm / 2)), k_searchCellNm);
}

std::int64_t LastIndexTo(const std::int64_t high) noexcept
{
    return FloorDiv(high - (k_searchCellNm / 2), k_searchCellNm);
}

core::Nm CentreOf(const std::int64_t index) noexcept
{
    return core::Nm((index * k_searchCellNm) + (k_searchCellNm / 2));
}

// The walls whose box comes within `reachNm` of `box`.
model::RoutingWalls WallsNear(const model::RoutingWalls& walls, const model::Box& box,
                              const std::int64_t reachNm)
{
    const core::Nm reach(reachNm);
    model::RoutingWalls near;
    for (const model::Wall& wall : walls.walls) {
        const model::Box bounds = model::BoundsOf(wall.shape);
        if (bounds.min.x <= box.max.x + reach && box.min.x - reach <= bounds.max.x &&
            bounds.min.y <= box.max.y + reach && box.min.y - reach <= bounds.max.y) {
            near.walls.push_back(wall);
        }
    }
    return near;
}

// Whether a piece of another net in `store` closes the point `at` for a track of `net`, `widthNm` wide, on
// `layer`, as the search marks copper it may not enter (PathSearch.cpp's MarkCopper: a track on that layer or
// any via, grown by its half width, the probe's half width and the larger clearance, and the margin). The
// board's own copper the route keeps is such copper; so are joins planned before.
bool IsClosedByCopper(const RouteCopper& store, const model::RoutingFacts& facts, const model::NetIndex net,
                      const std::size_t layer, const core::Nm widthNm, const model::Point at)
{
    return std::ranges::any_of(store.GetLive(), [&](const SearchCopper& item) {
        const bool isOnLayer = item.kind == CopperKind::k_Via || item.layer == layer;
        if (!isOnLayer || (item.net && item.net->value == net.value)) {
            return false;
        }
        const std::size_t clearanceLayer = item.kind == CopperKind::k_Via ? layer : item.layer;
        const std::int64_t own = facts.SizesFor(net, clearanceLayer).clearance.GetValue();
        const std::int64_t theirs =
            item.net ? facts.SizesFor(*item.net, clearanceLayer).clearance.GetValue() : 0;
        const std::int64_t grownNm = (item.widthNm.GetValue() / 2) + (widthNm.GetValue() / 2) +
                                     std::max({own, theirs, facts.minimums.clearance.GetValue()});
        const std::int64_t reachNm = grownNm + SearchMarginNm(grownNm);
        return wall_distance::IsTwiceAtMost(wall_distance::LineToPoint(item.a, item.b, at), 2 * reachNm);
    });
}

// Whether every cell the search may take in the pad's copper box (PathSearch.cpp's CellsIn: those whose
// centres lie in it; none: the cell its box's centre is in) is closed.
bool AreBoxCellsClosed(const model::RoutingWalls& near, const RouteCopper* const store,
                       const model::RoutingFacts& facts, const model::NetIndex net, const std::size_t layer,
                       const core::Nm widthNm, const model::Box& box)
{
    const std::int64_t rowFrom = FirstIndexFrom(box.min.y.GetValue());
    const std::int64_t rowTo = LastIndexTo(box.max.y.GetValue());
    const std::int64_t columnFrom = FirstIndexFrom(box.min.x.GetValue());
    const std::int64_t columnTo = LastIndexTo(box.max.x.GetValue());
    if (rowFrom > rowTo || columnFrom > columnTo) {
        // The search takes the cell its box's centre is in (PathSearch.cpp's CellsIn, by floor()).
        const model::Point centre{core::Nm(FloorDiv((box.min.x + box.max.x).GetValue(), 2)),
                                  core::Nm(FloorDiv((box.min.y + box.max.y).GetValue(), 2))};
        return IsPointClosed(near, store, facts, net, layer, widthNm, SearchCellCentre(centre));
    }
    for (std::int64_t row = rowFrom; row <= rowTo; ++row) {
        for (std::int64_t column = columnFrom; column <= columnTo; ++column) {
            if (!IsPointClosed(near, store, facts, net, layer, widthNm, {CentreOf(column), CentreOf(row)})) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

bool IsPointClosed(const model::RoutingWalls& walls, const RouteCopper* const store,
                   const model::RoutingFacts& facts, const model::NetIndex net, const std::size_t layer,
                   const core::Nm widthNm, const model::Point at)
{
    return ClosingWall(walls, facts, net, layer, widthNm, at).has_value() ||
           (store != nullptr && IsClosedByCopper(*store, facts, net, layer, widthNm, at));
}

model::Point SearchCellCentre(const model::Point p) noexcept
{
    return {CentreOf(FloorDiv(p.x.GetValue(), k_searchCellNm)),
            CentreOf(FloorDiv(p.y.GetValue(), k_searchCellNm))};
}

std::optional<std::size_t> ClosingWall(const model::RoutingWalls& walls, const model::RoutingFacts& facts,
                                       const model::NetIndex net, const std::size_t layer,
                                       const core::Nm widthNm, const model::Point at)
{
    SearchCopper probe;
    probe.net = net;
    probe.layer = layer;
    probe.a = at;
    probe.b = at;
    probe.widthNm = widthNm;
    std::vector<MarkShape> marks;
    for (std::size_t i = 0; i < walls.walls.size(); ++i) {
        const model::Wall& wall = walls.walls[i];
        const std::optional<std::int64_t> reach = CentreReachNm(wall, probe, facts);
        if (!reach) {
            continue;
        }
        PB_PRECONDITION(*reach > 0, "ClosingWall: a wall reached by nothing (the search asks the same)");
        const std::int64_t grownNm = *reach + SearchMarginNm(*reach);
        const model::Box box = model::BoundsOf(wall.shape);
        const core::Nm grown(grownNm);
        if (at.x < box.min.x - grown || at.x > box.max.x + grown || at.y < box.min.y - grown ||
            at.y > box.max.y + grown) {
            continue;
        }
        marks.clear();
        MarksOf(wall.shape, grownNm, marks);
        if (std::ranges::any_of(marks, [at](const MarkShape& mark) { return IsCovered(mark, at); })) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<PadWall> WalledOn(const model::Board& board, const model::RoutingFacts& facts,
                                const model::RoutingWalls& walls, const RouteCopper* const store,
                                const model::PadIndex pad, const std::size_t layer, const core::Nm widthNm)
{
    const std::optional<model::NetIndex> net = board.GetNet(pad);
    PB_PRECONDITION(net.has_value(), "WalledOn: a pad with no net");
    const model::NetIndex own = net.value_or(model::NetIndex{});
    const model::Point at = board.GetBoardPosition(pad);
    // A track's end at the centre point, as the passes' leg check asks it (RoutePieces.hpp's LegProbe, with
    // this width rather than the net's).
    SearchCopper end;
    end.net = own;
    end.layer = layer;
    end.a = at;
    end.b = at;
    end.widthNm = widthNm;
    const std::vector<WallHit> hits = WallHitsOf(end, walls, facts);
    if (!hits.empty()) {
        return PadWall{WalledWhy::k_NoAccess, hits.front().wall};
    }
    if (store != nullptr && !FindCopperInWay(std::span(&end, 1), *store, facts).others.empty()) {
        return PadWall{WalledWhy::k_Copper, 0};
    }
    const std::optional<std::size_t> closing =
        ClosingWall(walls, facts, own, layer, widthNm, SearchCellCentre(at));
    const bool isCentreClosedByCopper =
        !closing && store != nullptr &&
        IsClosedByCopper(*store, facts, own, layer, widthNm, SearchCellCentre(at));
    if (!closing && !isCentreClosedByCopper) {
        return std::nullopt;
    }
    const model::Box box = model::BoxAt(facts.padLibCopper[pad.value], board.GetPose(board.GetPart(pad)));
    std::int64_t largestClearanceNm = 0; // a wall's own clearance can be larger than any rule's
    for (const model::Wall& wall : walls.walls) {
        largestClearanceNm = std::max(largestClearanceNm, wall.clearanceNm.GetValue());
    }
    const model::RoutingWalls near = WallsNear(walls, box, k_cellWallsNm + largestClearanceNm);
    if (!AreBoxCellsClosed(near, store, facts, own, layer, widthNm, box)) {
        return std::nullopt;
    }
    return closing ? PadWall{WalledWhy::k_Closed, *closing} : PadWall{WalledWhy::k_Copper, 0};
}

std::vector<WalledInPad> FindWalledInPads(const model::Board& board, const model::RoutingFacts& facts,
                                          const model::RoutingWalls& walls, const model::PourFacts& pours,
                                          const std::uint64_t jobLayers, const RouteCopper& store)
{
    std::vector<WalledInPad> found;
    for (std::uint32_t i = 0; i < board.PadCount(); ++i) {
        const model::PadIndex pad{i};
        const std::optional<model::NetIndex> net = board.GetNet(pad);
        if (!net || !store.IsPadBare(pad)) {
            continue;
        }
        const std::uint64_t layers =
            PadLayerMask(pad, facts) & jobLayers & IndexMaskOf(facts.netTrackLayers[net->value], facts);
        std::optional<PadWall> first;
        bool isWalled = layers != 0;
        for (std::size_t layer = 0; layer < facts.copperLayers.size() && isWalled; ++layer) {
            if (IsOn(layers, layer)) {
                const std::optional<PadWall> wall =
                    WalledOn(board, facts, walls, &store, pad, layer, facts.SizesFor(*net, layer).trackWidth);
                isWalled = wall.has_value();
                first = first ? first : wall;
            }
        }
        if (isWalled) {
            found.push_back({pad, *net, pours.HasPour(*net), layers, first.value_or(PadWall{})});
        }
    }
    return found;
}

} // namespace perfboard::solvers
