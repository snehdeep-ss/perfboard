// PourJoins (L1-V2; the M7c plan's "T6a's rule and design (L1-V1, 2026-11-19)", design points 2 and 3): the
// power and ground pins no track can leave, and where each could be joined to a pour of its net. No KiCad.
//
// Picture a chip with 0.3 mm legs at 0.5 mm pitch, and a power net whose class asks for 0.4 mm tracks. That
// track fits between the two neighbour legs with no room to spare, and our search's small corner margin then
// closes the leg: no path can start there. An engineer leaves such a leg with a thinner track (a "stub") and
// drops a via to the plane. These two calls find those legs and choose that stub and via. Nothing is placed
// here: the caller decides what to do with the plan (L1-V2's step 0 only writes it into the trace).
//
// 1. Walled in (FindWalledInPads, design point 2, made as exact as the search's own start rule). A pad of a
//    net is walled in when, on every copper layer it has that the job and its net may use, no track of the
//    net's own width can start there in our search: either the exact check refuses a track's end at the pad's
//    centre point (RoutePasses' RoomAt: then the try ends `no_access`), or every cell the search may start in
//    is closed: the cell that holds the pad's centre point and, as the search then takes, every cell whose
//    centre lies in the pad's copper box (PathSearch.cpp's EndCellsOf). A cell is closed when its centre is
//    nearer to a fixed wall than solvers::CentreReachNm plus the search's margin (SearchMarginNm), or nearer
//    to another net's copper in the store than the search's copper marking allows (MarkCopper: the board's
//    own copper the route keeps, and joins planned before); a piece of it in the way of the end itself counts
//    as the end refused (`k_Copper`). How far each wall reaches is the search's own function, so that part
//    can't drift; two parts are not shared and could: this test decides "is this cell's centre covered"
//    exactly (WallShapes.hpp's IsCovered, whole numbers), where the search fills cells from floating-point
//    slices of each shape (PathSearch.cpp's Mark), and the cell index arithmetic here (FirstIndexFrom,
//    LastIndexTo, FloorDiv) is a whole-number copy of the search's. PourJoinsTest's sweep checks that the two
//    agree. A pad that the board's own copper in the store already touches is skipped (the search may start
//    on that copper). Pads of every net are asked; `hasPour` says whether its net has a pour (the rule's
//    pads), the others are signal pads, counted apart (BACKLOG B646).
// 2. The site (PlanPourJoins, design point 3), for each walled-in pad of a net with a pour, in the given
//    (the model's pad) order:
//    - The neck: the smaller of the net's track width and the pad's narrow side (the short side of its
//      copper box), but never under the net's smallest width (model::PourFacts). If the pad is still walled
//      in at that width (the test of 1), that smallest width is tried; if that fails too: no site.
//    - The stub: from the pad's centre point, a first leg along one of 8 directions (KiCad's 45° steps), then
//      at most one second leg turned 45° left or right. A pad at least twice as long as wide uses only its
//      long axis for the first leg, both ways. Legs grow in steps of k_pourStubStepNm (a diagonal step:
//      k_pourDiagonalStepNm along each axis); the whole stub has at most k_pourStubSteps steps (3 mm).
//    - A via site: the net's own through via at the stub's end. Good when every stub piece and the via pass
//      the exact check against the walls (ShapeWalls) and against the store's copper and the joins chosen
//      before (FindCopperInWay: no other net too near, no own via's hole too near), and when on a layer the
//      pad has no copper on a pour of the net holds it: the via's disc grown by the pour's smallest width
//      lies inside the pour's outline (even-odd, model/Pours.hpp), and the via's copper keeps the pour's
//      clearance plus its smallest width from every pad and hole of another net on that layer and from the
//      outline of any pour of another net with a higher or the same priority there (KiCad breaks a tie by the
//      zone's ID: B613; the same priority counts as over, the safe side). So the fill can reach the via, as
//      far as these shapes tell. Not asked here: keepouts that forbid pours, and other nets' tracks, vias and
//      drawn copper on the pour's layer, which cut the fill too. The guard for those is the trial import
//      after the drawing (the M7c design's point 6): a via KiCad's fill does not join is taken out again.
//    - Of the good sites the stub with the fewest steps wins. Ties, in this order: a first leg that points
//      toward the part's centre (its courtyard box's centre) before one that doesn't, the lower direction
//      number (0 east, then each 45° clockwise as KiCad's y points down), no second leg before one, the left
//      turn before the right, the longer first leg first; then the lower layer.
//    - Otherwise no site, and why: the net has no pour on a layer the pad lacks (or may have no via), the
//      pad is walled in even at the smallest width, or no via site is within reach. Nothing is placed then:
//      no stub without a via (the stub alone was taken out by the lead on 2026-11-19, BACKLOG B713).
//    A chosen join's pieces count as copper for the joins after it, and its via's ring (PourRingOf) as a
//    wall.
//
// Whole numbers throughout (lengths by model::RoundedDistance), no clock, no random number, no container
// walked in memory order: the same input gives the same plan. Errors: a bad argument is a bug.

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Pours.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/PathSearch.hpp"
#include "perfboard/solvers/RouteCopper.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::solvers {

// The design's numbers (point 3), written before measuring, not tuned.
inline constexpr std::int64_t k_pourStubStepNm = 50'000;     // 0.05 mm
inline constexpr std::int64_t k_pourDiagonalStepNm = 35'355; // 0.05 mm / √2, rounded down, along each axis
inline constexpr std::int32_t k_pourStubSteps = 60;          // 3 mm

// Why a pad is walled in on a layer (the header's point 1).
enum class WalledWhy : std::uint8_t {
    k_NoAccess, // the exact check refuses a track's end at the pad's centre point (RoutePasses' RoomAt)
    k_Closed,   // every cell the search may start in there is closed
    k_Copper,   // another net's copper in the store refuses the end, or closes the centre's cell
};

struct PadWall
{
    WalledWhy why = WalledWhy::k_Closed;
    // The wall the exact check names first, or the one that closes the centre's cell; 0 for k_Copper.
    std::size_t wall = 0;
};

// A pad no track of its net's own width can start at (the header's point 1).
struct WalledInPad
{
    model::PadIndex pad;
    model::NetIndex net;
    bool hasPour = false;     // its net has a pour: the rule's pad; else a signal pad (B646)
    std::uint64_t layers = 0; // the layers asked, each walled (bit i: the facts' copper layer i)
    PadWall first;            // why, on the lowest of them
};

// The centre of the search's fine cell that holds `p` (PathSearch.cpp: the cell's index is floor(v / cell)).
[[nodiscard]] model::Point SearchCellCentre(model::Point p) noexcept;

// The first wall (walls' order) that closes the point `at` for a track of `net`, `widthNm` wide, on `layer`
// (an index into the facts' copper layers), as the search marks its walls (PathSearch.cpp's MarkWalls:
// CentreReachNm plus SearchMarginNm, MarksOf, IsCovered); nothing if `at` is free.
[[nodiscard]] std::optional<std::size_t> ClosingWall(const model::RoutingWalls& walls,
                                                     const model::RoutingFacts& facts, model::NetIndex net,
                                                     std::size_t layer, core::Nm widthNm, model::Point at);

// Whether the point `at` is closed for a track of `net`, `widthNm` wide, on `layer`: ClosingWall, or another
// net's copper in `store` (null: none) as the search marks copper it may not enter.
[[nodiscard]] bool IsPointClosed(const model::RoutingWalls& walls, const RouteCopper* store,
                                 const model::RoutingFacts& facts, model::NetIndex net, std::size_t layer,
                                 core::Nm widthNm, model::Point at);

// Whether a track of the pad's net, `widthNm` wide, can't start at `pad` on `layer` (the header's point 1),
// and why; nothing if it can. `store` (null: none): copper of other nets that is there for good.
[[nodiscard]] std::optional<PadWall> WalledOn(const model::Board& board, const model::RoutingFacts& facts,
                                              const model::RoutingWalls& walls, const RouteCopper* store,
                                              model::PadIndex pad, std::size_t layer, core::Nm widthNm);

// Every walled-in pad of `board`, in the model's pad order. `jobLayers`: the job's layers (bit i: the facts'
// copper layer i). `store` holds the board's own copper the route keeps (a pad it touches is skipped).
[[nodiscard]] std::vector<WalledInPad> FindWalledInPads(const model::Board& board,
                                                        const model::RoutingFacts& facts,
                                                        const model::RoutingWalls& walls,
                                                        const model::PourFacts& pours,
                                                        std::uint64_t jobLayers, const RouteCopper& store);

enum class PourJoinEnd : std::uint8_t {
    k_Via,    // a stub and a via down to a pour
    k_NoSite, // nothing found
};

enum class NoSiteWhy : std::uint8_t {
    k_None,                 // a site was found
    k_WalledAtMinimum,      // walled in even at the net's smallest width, on every layer
    k_NoPourOnAnotherLayer, // the net has no pour on a layer the pad lacks, or may have no via
    k_NothingInReach,       // no stub of at most k_pourStubSteps steps ends at a good via site
};

// The plan for one walled-in pad.
struct PourJoin
{
    model::PadIndex pad;
    model::NetIndex net;
    PourJoinEnd end = PourJoinEnd::k_NoSite;
    NoSiteWhy why = NoSiteWhy::k_None;
    std::size_t layer = 0; // the stub's (an index into the facts' copper layers); 0 with no site
    core::Nm neckNm;       // the stub's width; with no site, the first layer's neck (0 if none stood)
    core::Nm stubNm;       // the stub's length along its legs; 0 with no site
    // The stub's tracks from the pad's centre point, then the via (k_Via only); empty with no site.
    std::vector<SearchCopper> pieces;
    std::optional<std::uint32_t> pour; // the pour the via lands in (an index into PourFacts::pours)
    // The stub's shape (with a site): its first leg's direction (0 east, then each 45° clockwise) and steps,
    // the turn (-1 left, +1 right, 0 none) and the second leg's steps; and whether the first leg points
    // toward the part's centre.
    std::uint32_t dir = 0;
    std::int32_t firstSteps = 0;
    std::int32_t turn = 0;
    std::int32_t secondSteps = 0;
    bool isTowardCentre = false;
};

// The keep-clear ring round a join's via on its pour's layer (model::WallKind::k_PourRing): the via's disc,
// with the pour's clearance plus its smallest width as its own clearance, so other nets keep out of the room
// the fill needs to reach the via.
[[nodiscard]] model::Wall PourRingOf(const SearchCopper& via, const model::Pour& pour);

// The plan for each pad of `walledIn` whose net has a pour, in the given order (the header's point 2).
// `store`: the copper already there (the board's own the route keeps); it is not changed. Each join planned
// counts for the later ones: its pieces as copper, and its via's ring as a wall.
[[nodiscard]] std::vector<PourJoin>
PlanPourJoins(const model::Board& board, const model::RoutingFacts& facts, const model::RoutingWalls& walls,
              const model::PourFacts& pours, std::span<const WalledInPad> walledIn, const RouteCopper& store);

} // namespace perfboard::solvers
