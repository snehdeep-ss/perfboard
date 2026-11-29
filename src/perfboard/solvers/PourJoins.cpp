// PourJoins (L1-V2): the site choice (PourJoins.hpp's point 2). The walled-in test is PourJoinsWalled.cpp,
// the stub's legs PourStubs.cpp.

#include "perfboard/solvers/PourJoins.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/model/Wirelength.hpp"
#include "perfboard/solvers/PourStubs.hpp"
#include "perfboard/solvers/RoutePasses.hpp"
#include "perfboard/solvers/RoutePieces.hpp"
#include "perfboard/solvers/WallDistance.hpp"
#include "perfboard/solvers/WallShapes.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace perfboard::solvers {

namespace {

namespace wd = wall_distance;

// How far round a pad the walls are looked at: the longest stub, and room for a via and its clearances.
constexpr std::int64_t k_nearNm = (k_pourStubSteps * k_pourStubStepNm) + 2'000'000;

bool IsOn(const std::uint64_t mask, const std::size_t layer) noexcept
{
    return ((mask >> layer) & 1U) != 0;
}

bool IsInBox(const model::Point p, const model::Box& box, const core::Nm grown) noexcept
{
    return p.x >= box.min.x - grown && p.x <= box.max.x + grown && p.y >= box.min.y - grown &&
           p.y <= box.max.y + grown;
}

bool DoBoxesMeet(const model::Box& a, const model::Box& b) noexcept
{
    return a.min.x <= b.max.x && b.min.x <= a.max.x && a.min.y <= b.max.y && b.min.y <= a.max.y;
}

model::Box PadBoxOf(const model::Board& board, const model::RoutingFacts& facts, const model::PadIndex pad)
{
    return model::BoxAt(facts.padLibCopper[pad.value], board.GetPose(board.GetPart(pad)));
}

// A pour's outline as the site choice asks it: the box round its points, and each ring as a closed chain.
struct PourShape
{
    model::Box box;
    std::vector<model::WallShape> edges;
};

PourShape ShapeOf(const model::Pour& pour)
{
    PourShape shape;
    shape.box = {pour.rings.front().front(), pour.rings.front().front()};
    for (const std::vector<model::Point>& ring : pour.rings) {
        model::WallShape edge;
        edge.kind = model::WallShapeKind::k_Chain;
        edge.points = ring;
        edge.points.push_back(ring.front());
        for (const model::Point& p : ring) {
            shape.box.min = {std::min(shape.box.min.x, p.x), std::min(shape.box.min.y, p.y)};
            shape.box.max = {std::max(shape.box.max.x, p.x), std::max(shape.box.max.y, p.y)};
        }
        shape.edges.push_back(std::move(edge));
    }
    return shape;
}

// Whether `at` is inside the pour (even-odd over all its rings).
bool IsWithin(const PourShape& shape, const model::Point at)
{
    if (!IsInBox(at, shape.box, core::Nm(0))) {
        return false;
    }
    const auto inside = std::ranges::count_if(
        shape.edges, [at](const model::WallShape& edge) { return wd::IsInside(edge.points, at); });
    return inside % 2 == 1;
}

// Whether a disc `widthNm` across at `at` comes nearer than `gapNm` to the pour's outline.
bool IsNearEdge(const PourShape& shape, const model::Point at, const core::Nm widthNm,
                const std::int64_t gapNm)
{
    if (!IsInBox(at, shape.box, core::Nm(gapNm) + widthNm)) {
        return false;
    }
    return std::ranges::any_of(shape.edges, [&](const model::WallShape& edge) {
        return ShortOf(edge, at, at, widthNm.GetValue(), gapNm).has_value();
    });
}

// One pad's site choice: what it looks at (the header's point 2).
struct PadSites
{
    const model::Board* board = nullptr;            // never null
    const model::RoutingFacts* facts = nullptr;     // never null
    const model::PourFacts* pours = nullptr;        // never null
    const RouteCopper* store = nullptr;             // the copper there for good, and the joins chosen before
    const std::vector<PourShape>* shapes = nullptr; // by pour; never null
    model::RoutingWalls near;                       // the walls within k_nearNm of the pad
    WalledInPad walled;
    model::Point at;                 // the pad's centre point
    std::uint64_t padLayers = 0;     // the facts' layers it has copper on
    std::vector<std::uint32_t> dirs; // the first leg's directions, in the order of ties
    std::uint32_t towardDirs = 0;    // bit d: direction d points toward the part's centre
    core::Nm narrowNm;               // its copper box's short side
};

// The first-leg directions of a pad (the header's point 2): its long axis both ways if it is at least twice
// as long as wide, else all 8; those that point toward the part's centre first (their bits in `toward`),
// then by number.
std::vector<std::uint32_t> DirectionsOf(const model::Board& board, const model::Box& padBox,
                                        const model::PadIndex pad, const model::Point at,
                                        std::uint32_t& toward)
{
    const std::int64_t w = (padBox.max.x - padBox.min.x).GetValue();
    const std::int64_t h = (padBox.max.y - padBox.min.y).GetValue();
    std::vector<std::uint32_t> all;
    if (w >= 2 * h) {
        all = {0, 4};
    } else if (h >= 2 * w) {
        all = {2, 6};
    } else {
        all = {0, 1, 2, 3, 4, 5, 6, 7};
    }
    const model::PartIndex part = board.GetPart(pad);
    const model::Box yard = model::BoxAt(board.GetLibCourtyard(part), board.GetPose(part));
    const std::int64_t cx = ((yard.min.x + yard.max.x).GetValue() / 2) - at.x.GetValue();
    const std::int64_t cy = ((yard.min.y + yard.max.y).GetValue() / 2) - at.y.GetValue();
    const auto isToward = [&](const std::uint32_t dir) {
        return (k_stubSteps.at(dir)[0] * cx) + (k_stubSteps.at(dir)[1] * cy) > 0;
    };
    toward = 0;
    for (const std::uint32_t dir : all) {
        toward |= isToward(dir) ? (1U << dir) : 0U;
    }
    std::stable_partition(all.begin(), all.end(), isToward);
    return all;
}

PadSites SitesFor(const model::Board& board, const model::RoutingFacts& facts,
                  const model::RoutingWalls& walls, const WalledInPad& walled)
{
    PadSites sites;
    sites.board = &board;
    sites.facts = &facts;
    sites.walled = walled;
    sites.at = board.GetBoardPosition(walled.pad);
    sites.padLayers = PadLayerMask(walled.pad, facts);
    const model::Box padBox = PadBoxOf(board, facts, walled.pad);
    sites.narrowNm = std::min(padBox.max.x - padBox.min.x, padBox.max.y - padBox.min.y);
    sites.dirs = DirectionsOf(board, padBox, walled.pad, sites.at, sites.towardDirs);
    const core::Nm reach(k_nearNm);
    const model::Box area{{padBox.min.x - reach, padBox.min.y - reach},
                          {padBox.max.x + reach, padBox.max.y + reach}};
    for (const model::Wall& wall : walls.walls) {
        if (DoBoxesMeet(model::BoundsOf(wall.shape), area)) {
            sites.near.walls.push_back(wall);
        }
    }
    return sites;
}

// The neck on `layer` (the header's point 2), or nothing if the pad is walled in even at the smallest width.
std::optional<core::Nm> NeckOn(const PadSites& sites, const std::size_t layer)
{
    const model::NetIndex net = sites.walled.net;
    const core::Nm least = sites.pours->netMinTrackWidthNm[net.value];
    const core::Nm neck =
        std::max(std::min(sites.facts->SizesFor(net, layer).trackWidth, sites.narrowNm), least);
    const auto isWalled = [&sites, layer](const core::Nm widthNm) {
        return WalledOn(*sites.board, *sites.facts, sites.near, sites.store, sites.walled.pad, layer, widthNm)
            .has_value();
    };
    if (!isWalled(neck)) {
        return neck;
    }
    if (least > core::Nm(0) && least < neck && !isWalled(least)) {
        return least;
    }
    return std::nullopt;
}

// The first pour (in the pours' order) that holds a via of the pad's net, `viaNm` across, at `at`: on a layer
// the pad has no copper on (the header's "A via site"), or nothing.
std::optional<std::uint32_t> LandingPour(const PadSites& sites, const model::Point at, const core::Nm viaNm)
{
    const std::vector<model::Pour>& pours = sites.pours->pours;
    const model::NetIndex net = sites.walled.net;
    for (std::uint32_t p = 0; p < pours.size(); ++p) {
        const model::Pour& pour = pours[p];
        if (pour.net.value != net.value || IsOn(sites.padLayers, pour.layer) ||
            !IsWithin((*sites.shapes)[p], at) ||
            IsNearEdge((*sites.shapes)[p], at, viaNm, pour.minWidthNm.GetValue())) {
            continue;
        }
        const std::int64_t keepNm = (pour.clearanceNm + pour.minWidthNm).GetValue();
        const bool isPadNear = std::ranges::any_of(sites.near.walls, [&](const model::Wall& wall) {
            const bool isOther = !wall.net || wall.net->value != net.value;
            const bool isThere = wall.kind == model::WallKind::k_Hole ||
                                 (wall.kind == model::WallKind::k_PadCopper && IsOn(wall.layers, pour.layer));
            return isOther && isThere && ShortOf(wall.shape, at, at, viaNm.GetValue(), keepNm).has_value();
        });
        bool isOverAnother = false;
        for (std::uint32_t q = 0; q < pours.size() && !isOverAnother; ++q) {
            const model::Pour& other = pours[q];
            isOverAnother =
                other.layer == pour.layer && other.net.value != net.value &&
                other.priority >= pour.priority &&
                (IsWithin((*sites.shapes)[q], at) || IsNearEdge((*sites.shapes)[q], at, viaNm, keepNm));
        }
        if (!isPadNear && !isOverAnother) {
            return p;
        }
    }
    return std::nullopt;
}

// The site for one stub shape on one layer, or nothing: the stub and its via (the header's "A via site").
std::optional<PourJoin> SiteOf(const PadSites& sites, const ShapeWalls& check, const RouteCopper& store,
                               const StubShape& shape, const std::pair<std::size_t, core::Nm>& neck)
{
    const auto [layer, neckNm] = neck;
    const model::NetIndex net = sites.walled.net;
    std::vector<SearchCopper> pieces = StubTracks(net, sites.at, shape, layer, neckNm);
    const model::Point end = pieces.back().b;
    const model::NetSizes& sizes = sites.facts->SizesFor(net, layer);
    const SearchCopper via{CopperKind::k_Via, net,   0,    end, end, sizes.viaDiameter,
                           sizes.viaDrill,    false, false};
    if (!check.IsClear(via)) {
        return std::nullopt;
    }
    const std::optional<std::uint32_t> pour = LandingPour(sites, end, sizes.viaDiameter);
    if (!pour) {
        return std::nullopt;
    }
    pieces.push_back(via);
    const bool isClear =
        std::ranges::all_of(pieces, [&check](const SearchCopper& p) { return check.IsClear(p); });
    if (!isClear) {
        return std::nullopt;
    }
    const CopperInWay inWay = FindCopperInWay(pieces, store, *sites.facts);
    if (!inWay.others.empty() || inWay.hasOwnViaClash) {
        return std::nullopt;
    }
    PourJoin join;
    join.pad = sites.walled.pad;
    join.net = net;
    join.end = PourJoinEnd::k_Via;
    join.layer = layer;
    join.neckNm = neckNm;
    join.dir = shape.dir;
    join.firstSteps = shape.first;
    join.turn = shape.turn;
    join.secondSteps = shape.second;
    join.isTowardCentre = ((sites.towardDirs >> shape.dir) & 1U) != 0;
    for (const SearchCopper& piece : pieces) {
        if (piece.kind == CopperKind::k_Track) {
            join.stubNm = join.stubNm + model::RoundedDistance(piece.a, piece.b);
        }
    }
    join.pieces = std::move(pieces);
    join.pour = pour;
    return join;
}

// The best site, the shortest first (the header's order of ties, then the lower layer).
std::optional<PourJoin> BestSite(const PadSites& sites, const RouteCopper& store,
                                 const std::vector<std::pair<std::size_t, core::Nm>>& necks)
{
    const ShapeWalls check(sites.near, *sites.facts);
    for (std::int32_t steps = 1; steps <= k_pourStubSteps; ++steps) {
        for (const StubShape& shape : StubShapesOf(steps, sites.dirs)) {
            for (const std::pair<std::size_t, core::Nm>& neck : necks) {
                if (std::optional<PourJoin> join = SiteOf(sites, check, store, shape, neck)) {
                    return join;
                }
            }
        }
    }
    return std::nullopt;
}

// Whether a via of the net could land in a pour at all: the net may have vias and has a pour on a layer the
// pad has no copper on.
bool CanLand(const PadSites& sites)
{
    const model::NetIndex net = sites.walled.net;
    return sites.facts->netCanHaveVias[net.value] != 0 &&
           std::ranges::any_of(sites.pours->pours, [&](const model::Pour& pour) {
               return pour.net.value == net.value && !IsOn(sites.padLayers, pour.layer);
           });
}

PourJoin PlanOne(const PadSites& sites, const RouteCopper& store)
{
    PourJoin none;
    none.pad = sites.walled.pad;
    none.net = sites.walled.net;
    if (!CanLand(sites)) {
        none.why = NoSiteWhy::k_NoPourOnAnotherLayer;
        return none;
    }
    std::vector<std::pair<std::size_t, core::Nm>> necks;
    for (std::size_t layer = 0; layer < sites.facts->copperLayers.size(); ++layer) {
        if (IsOn(sites.walled.layers, layer)) {
            if (const std::optional<core::Nm> neck = NeckOn(sites, layer)) {
                necks.emplace_back(layer, *neck);
            }
        }
    }
    if (necks.empty()) {
        none.why = NoSiteWhy::k_WalledAtMinimum;
        return none;
    }
    if (std::optional<PourJoin> join = BestSite(sites, store, necks)) {
        return *join;
    }
    none.why = NoSiteWhy::k_NothingInReach;
    none.neckNm = necks.front().second;
    return none;
}

} // namespace

model::Wall PourRingOf(const SearchCopper& via, const model::Pour& pour)
{
    model::Wall ring;
    ring.kind = model::WallKind::k_PourRing;
    ring.shape.kind = model::WallShapeKind::k_Circle;
    ring.shape.a = via.a;
    ring.shape.b = via.a;
    ring.shape.widthNm = via.widthNm;
    ring.layers = std::uint64_t{1} << pour.layer;
    ring.net = via.net;
    ring.clearanceNm = pour.clearanceNm + pour.minWidthNm;
    return ring;
}

std::vector<PourJoin> PlanPourJoins(const model::Board& board, const model::RoutingFacts& facts,
                                    const model::RoutingWalls& walls, const model::PourFacts& pours,
                                    const std::span<const WalledInPad> walledIn, const RouteCopper& store)
{
    std::vector<PourShape> shapes;
    shapes.reserve(pours.pours.size());
    for (const model::Pour& pour : pours.pours) {
        shapes.push_back(ShapeOf(pour));
    }
    RouteCopper joined = store;         // the joins chosen so far count as copper for the next ones
    model::RoutingWalls ringed = walls; // and their vias' rings as walls (as PlaceJoins puts them up)
    std::vector<PourJoin> joins;
    for (const WalledInPad& walled : walledIn) {
        if (!walled.hasPour) {
            continue;
        }
        PadSites sites = SitesFor(board, facts, ringed, walled);
        sites.pours = &pours;
        sites.shapes = &shapes;
        sites.store = &joined;
        PourJoin join = PlanOne(sites, joined);
        for (const SearchCopper& piece : join.pieces) {
            static_cast<void>(joined.Add(piece));
            if (piece.kind == CopperKind::k_Via && join.pour) {
                ringed.walls.push_back(PourRingOf(piece, pours.pours.at(*join.pour)));
            }
        }
        joins.push_back(std::move(join));
    }
    return joins;
}

} // namespace perfboard::solvers
