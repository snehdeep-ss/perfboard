// M7-T12e: where a through via fits in each grid cell (solvers::ViaSites, the M7 plan's "M7-T12e rule"), on a
// small hand-made board: a cell's centre when nothing is near; the nearest spot that fits when a pad covers
// the centre; none when a pad covers the cell; none in a keepout that forbids vias, and a spot kept clear of
// its edge; the board's edge kept at its clearance; one map per via size and none for a net that may have no
// via; and the global plan changes layer only in a cell with a site, which is where the drawing puts the via.

#include "perfboard/solvers/ViaSites.hpp"

#include "HandBoards.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/solvers/GlobalRouter.hpp"
#include "perfboard/solvers/RouteGrid.hpp"
#include "perfboard/solvers/Waypoints.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;
using perfboard::solvers::test::Mm;
using perfboard::solvers::test::MmBox;

constexpr std::uint64_t k_front = 0b1;  // F.Cu
constexpr std::uint64_t k_back = 0b100; // B.Cu

// A 20 x 10 mm board: net 0's pads A (x = 2 mm) and B (x = 18 mm) at y = 5 mm, both on F.Cu only, and more
// parts with one pad each (no net) whose copper box, and hole if any, are given in mm around the part's
// place.
struct TestBoard
{
    struct Blocker
    {
        Point at;
        Box copper; // around `at`
        // Around `at`, if any.
        std::optional<Box> hole{}; // NOLINT(readability-redundant-member-init): "{}" for GCC
    };
    std::vector<Blocker> blockers;
    std::vector<RuleArea> keepouts;
    std::uint32_t nets = 1;

    [[nodiscard]] Board Build() const
    {
        std::vector<std::string> names;
        for (std::uint32_t net = 0; net < nets; ++net) {
            names.push_back("N" + std::to_string(net));
        }
        BoardBuilder builder(names);
        builder.SetOutlineBox(MmBox(0, 0, 20, 10));
        for (const RuleArea& area : keepouts) {
            builder.AddRuleArea(area);
        }
        for (const auto& [name, x] : {std::pair{"A", 2.0}, std::pair{"B", 18.0}}) {
            const PartIndex part = builder.AddPart(perfboard::solvers::test::Part(name, x, 5.0, 1.0, 1.0));
            builder.AddPad({part, Mm(0, 0), NetIndex{0}, std::nullopt});
        }
        for (std::size_t i = 0; i < blockers.size(); ++i) {
            PartInput part = perfboard::solvers::test::Part("P" + std::to_string(i), 0, 0, 0.2, 0.2);
            part.pose.anchor = blockers[i].at;
            PadInput pad{builder.AddPart(part), Mm(0, 0), std::nullopt, std::nullopt};
            pad.libHole = blockers[i].hole;
            builder.AddPad(pad);
        }
        return builder.Build();
    }

    // Two layers; net 0's pads 0.2 mm square, the blockers' copper as given; every net 0.2 mm tracks with 0.2
    // mm clearance (1.6 mm cells) and a 0.6 mm via with a 0.3 mm drill.
    [[nodiscard]] RoutingFacts Facts(const Board& board) const
    {
        RoutingFacts facts;
        facts.padLibCopper.assign(board.PadCount(), MmBox(-0.1, -0.1, 0.1, 0.1));
        for (std::size_t i = 0; i < blockers.size(); ++i) {
            facts.padLibCopper[2 + i] = blockers[i].copper;
        }
        facts.padCopperLayers.assign(board.PadCount(), k_front);
        facts.copperLayers = {{0, "F.Cu", false}, {2, "B.Cu", false}};
        facts.minimums.clearance = Nm(200'000);
        facts.minimums.trackWidth = Nm(200'000);
        NetSizes sizes;
        sizes.trackWidth = Nm(200'000);
        sizes.clearance = Nm(200'000);
        sizes.viaDiameter = Nm(600'000);
        sizes.viaDrill = Nm(300'000);
        facts.netSizes.assign(board.NetCount() * 2, sizes);
        facts.netTrackLayers.assign(board.NetCount(), k_front | k_back);
        facts.netCanHaveVias.assign(board.NetCount(), 1);
        return facts;
    }
};

RuleArea NoViaKeepout(const std::string& name, const Box& box)
{
    RuleArea area;
    area.id = area.name = name;
    area.layers = {"F.Cu", "B.Cu"};
    area.outlines = {{box.min, {box.max.x, box.min.y}, box.max, {box.min.x, box.max.y}}};
    area.box = box;
    area.noVias = true;
    return area;
}

double DistanceToBox(const Point p, const Box& box)
{
    const double dx = std::max({static_cast<double>((box.min.x - p.x).GetValue()), 0.0,
                                static_cast<double>((p.x - box.max.x).GetValue())});
    const double dy = std::max({static_cast<double>((box.min.y - p.y).GetValue()), 0.0,
                                static_cast<double>((p.y - box.max.y).GetValue())});
    return std::hypot(dx, dy);
}

// The board's cell `column` from the left in the middle row: away from net 0's pads, the edge and each other.
Point MiddleCell(const RouteGrid& grid, const int column)
{
    return grid.GetCellCentre(grid.CellAt(Mm((column * 1.6) + 0.8, 5.0 + 0.8)));
}

// The cells where `path` changes layer, in order.
std::vector<std::uint32_t> ViaCells(const GlobalPath& path)
{
    std::vector<std::uint32_t> cells;
    for (std::size_t i = 1; i < path.steps.size(); ++i) {
        if (path.steps[i].layer != path.steps[i - 1].layer) {
            cells.push_back(path.steps[i].cell);
        }
    }
    return cells;
}

} // namespace

TEST(ViaSitesTest, AnEmptyCellsSiteIsItsCentre)
{
    const TestBoard recipe;
    const Board board = recipe.Build();
    const RoutingFacts facts = recipe.Facts(board);
    const RouteGrid grid(board, facts);
    ASSERT_EQ(grid.GetCellNm(), Nm(1'600'000)) << "the tests below assume 1.6 mm cells from (0, 0)";
    const ViaSites& sites = grid.GetViaSitesConst();
    const std::uint32_t size = sites.GetSizeOf(NetIndex{0});
    ASSERT_NE(size, ViaSites::k_noVia);
    const Point centre = MiddleCell(grid, 5);
    const std::uint32_t cell = grid.CellAt(centre);
    ASSERT_TRUE(sites.HasSite(size, cell));
    EXPECT_EQ(sites.GetSite(size, cell), centre);
}

TEST(ViaSitesTest, APadOnTheCentreMovesTheSiteToTheNearestSpotThatFits)
{
    TestBoard recipe;
    const Point centre = Mm(8.8, 5.6);                         // column 5, row 3
    recipe.blockers = {{centre, MmBox(-0.2, -0.2, 0.2, 0.2)}}; // a 0.4 mm pad on the cell's centre
    const Board board = recipe.Build();
    const RouteGrid grid(board, recipe.Facts(board));
    const ViaSites& sites = grid.GetViaSitesConst();
    const std::uint32_t size = sites.GetSizeOf(NetIndex{0});
    const std::uint32_t cell = grid.CellAt(centre);
    ASSERT_EQ(grid.GetCellCentre(cell), centre);
    ASSERT_TRUE(sites.HasSite(size, cell));
    const Point site = sites.GetSite(size, cell);
    // The via's copper (0.3 mm) keeps the 0.2 mm clearance from the pad's copper box: 0.5 mm from it.
    const Box pad{{centre.x - Nm(200'000), centre.y - Nm(200'000)},
                  {centre.x + Nm(200'000), centre.y + Nm(200'000)}};
    EXPECT_GE(DistanceToBox(site, pad), 500'000.0);
    // Nearer spots don't fit: a lattice step is 0.32 mm, so the first that does is two steps out both ways,
    // and of those the first by row, then by column: the top left one.
    EXPECT_EQ(site, Mm(8.8 - 0.64, 5.6 - 0.64));
}

TEST(ViaSitesTest, APadOverTheWholeCellLeavesNoSite)
{
    TestBoard recipe;
    const Point centre = Mm(8.8, 5.6);
    recipe.blockers = {{centre, MmBox(-1.0, -1.0, 1.0, 1.0)}};
    const Board board = recipe.Build();
    const RouteGrid grid(board, recipe.Facts(board));
    const ViaSites& sites = grid.GetViaSitesConst();
    EXPECT_FALSE(sites.HasSite(sites.GetSizeOf(NetIndex{0}), grid.CellAt(centre)));
}

TEST(ViaSitesTest, AHoleIsKeptAtTheBoardsHoleClearanceAndHoleToHoleDistance)
{
    TestBoard recipe;
    const Point centre = Mm(8.8, 5.6);
    // A 0.3 mm hole with a tiny pad ring: the hole decides.
    recipe.blockers = {{centre, MmBox(-0.05, -0.05, 0.05, 0.05), MmBox(-0.15, -0.15, 0.15, 0.15)}};
    const Board board = recipe.Build();
    const Box hole{{centre.x - Nm(150'000), centre.y - Nm(150'000)},
                   {centre.x + Nm(150'000), centre.y + Nm(150'000)}};
    const auto siteWith = [&](const Nm holeClearance, const Nm holeToHole) {
        RoutingFacts facts = recipe.Facts(board);
        facts.minimums.holeClearance = holeClearance;
        facts.minimums.holeToHole = holeToHole;
        const RouteGrid grid(board, facts);
        const ViaSites& sites = grid.GetViaSitesConst();
        const std::uint32_t size = sites.GetSizeOf(NetIndex{0});
        const std::uint32_t cell = grid.CellAt(centre);
        return sites.HasSite(size, cell) ? std::optional(sites.GetSite(size, cell)) : std::nullopt;
    };
    // The via's copper (0.3 mm) plus the hole clearance (0.25 mm): 0.55 mm from the hole, which only the
    // cell's corner spots are (0.69 mm).
    const std::optional<Point> byClearance = siteWith(Nm(250'000), Nm(0));
    ASSERT_TRUE(byClearance.has_value());
    EXPECT_GE(DistanceToBox(byClearance.value_or(Point{}), hole), 550'000.0);
    // Its hole (0.15 mm) plus the hole-to-hole distance (0.6 mm): 0.75 mm, farther than any spot of the cell.
    EXPECT_FALSE(siteWith(Nm(0), Nm(600'000)).has_value());
}

TEST(ViaSitesTest, NoSiteInAKeepoutThatForbidsViasAndNoneNearItsEdge)
{
    TestBoard recipe;
    recipe.keepouts = {NoViaKeepout("no-vias", MmBox(5.8, 0, 9.6, 10))};
    const Board board = recipe.Build();
    const RouteGrid grid(board, recipe.Facts(board));
    const ViaSites& sites = grid.GetViaSitesConst();
    const std::uint32_t size = sites.GetSizeOf(NetIndex{0});
    EXPECT_FALSE(sites.HasSite(size, grid.CellAt(Mm(7.2, 5.6))));
    EXPECT_FALSE(sites.HasSite(size, grid.CellAt(Mm(8.8, 5.6))));
    // The cell beside it has its centre (x 5.6) 0.2 mm from the keepout's edge, less than the via's radius
    // (0.3 mm): its site moves one lattice step away, to x 5.28.
    const std::uint32_t beside = grid.CellAt(Mm(5.6, 5.6));
    ASSERT_TRUE(sites.HasSite(size, beside));
    EXPECT_EQ(sites.GetSite(size, beside), Mm(5.28, 5.6));
}

TEST(ViaSitesTest, TheBoardsEdgeIsKeptAtItsClearance)
{
    const TestBoard recipe;
    const Board board = recipe.Build();
    RoutingFacts facts = recipe.Facts(board);
    facts.minimums.copperEdgeClearance = Nm(500'000);
    const RouteGrid grid(board, facts);
    const ViaSites& sites = grid.GetViaSitesConst();
    const std::uint32_t size = sites.GetSizeOf(NetIndex{0});
    // The corner cell's centre is exactly 0.8 mm (the via's 0.3 plus 0.5) from both edges: just enough.
    ASSERT_TRUE(sites.HasSite(size, 0));
    EXPECT_EQ(sites.GetSite(size, 0), Mm(0.8, 0.8));
    int withSite = 0;
    for (std::uint32_t cell = 0; cell < grid.GetCellCount(); ++cell) {
        if (sites.HasSite(size, cell)) {
            ++withSite;
            const Point site = sites.GetSite(size, cell);
            const std::int64_t toEdge =
                std::min({site.x.GetValue(), site.y.GetValue(), 20'000'000 - site.x.GetValue(),
                          10'000'000 - site.y.GetValue()});
            EXPECT_GE(toEdge, 300'000 + 500'000) << "cell " << cell;
        }
    }
    EXPECT_GT(withSite, 0);
}

TEST(ViaSitesTest, OneMapPerViaSizeAndNoneForANetThatMayHaveNoVia)
{
    TestBoard recipe;
    recipe.nets = 4;
    const Point centre = Mm(8.8, 5.6);
    recipe.blockers = {{centre, MmBox(-0.1, -0.1, 0.1, 0.1)}}; // a 0.2 mm pad on the centre
    const Board board = recipe.Build();
    RoutingFacts facts = recipe.Facts(board);
    facts.netSizes[(2 * 2) + 0].viaDiameter = Nm(1'200'000); // net 2: a 1.2 mm via
    facts.netCanHaveVias[3] = 0;                             // net 3: no via
    const RouteGrid grid(board, facts);
    const ViaSites& sites = grid.GetViaSitesConst();
    EXPECT_EQ(sites.GetSizeCount(), 2U);
    EXPECT_EQ(sites.GetSizeOf(NetIndex{0}), sites.GetSizeOf(NetIndex{1}));
    EXPECT_NE(sites.GetSizeOf(NetIndex{0}), sites.GetSizeOf(NetIndex{2}));
    EXPECT_EQ(sites.GetSizeOf(NetIndex{3}), ViaSites::k_noVia);
    // The small via fits two steps above the pad (0.54 mm off its copper); the big one needs 0.8 mm and no
    // spot of the cell is that far.
    const std::uint32_t cell = grid.CellAt(centre);
    EXPECT_TRUE(sites.HasSite(sites.GetSizeOf(NetIndex{0}), cell));
    EXPECT_FALSE(sites.HasSite(sites.GetSizeOf(NetIndex{2}), cell));
}

TEST(ViaSitesTest, ThePlanChangesLayerOnlyAtASiteAndTheDrawingPutsTheViaThere)
{
    // Pad B on B.Cu only, so net 0's path must change layer once. Vias are allowed only in column 5 (x 8.0 to
    // 9.6: keepouts that forbid vias on both sides). The straight line's cell there, row 3, has no site: two
    // thin keepouts that forbid vias (not tracks, so its tracks cost the same) cover it above and below its
    // centre, which stays clear, so the old rule (a via at any cell whose centre is out of every keepout)
    // took it. Row 4 has no site either (a large pad). Row 2's site is off its centre (a small pad on it). So
    // the plan must change layer in row 2, and the drawing must put the via at row 2's site.
    TestBoard recipe;
    recipe.keepouts = {NoViaKeepout("left", MmBox(-1, -1, 8.0, 11)),
                       NoViaKeepout("right", MmBox(9.6, -1, 21, 11)),
                       NoViaKeepout("above-row-3-centre", MmBox(8.0, 4.8, 9.6, 5.4)),
                       NoViaKeepout("below-row-3-centre", MmBox(8.0, 5.8, 9.6, 6.4))};
    recipe.blockers = {{Mm(8.8, 7.2), MmBox(-0.4, -0.4, 0.4, 0.4)},
                       {Mm(8.8, 4.0), MmBox(-0.1, -0.1, 0.1, 0.1)}};
    const Board board = recipe.Build();
    RoutingFacts facts = recipe.Facts(board);
    facts.padCopperLayers[1] = k_back;
    const RouteGrid grid(board, facts);
    const ViaSites& sites = grid.GetViaSitesConst();
    const std::uint32_t size = sites.GetSizeOf(NetIndex{0});
    const std::uint32_t straightCell = grid.CellAt(Mm(8.8, 5.6));
    const std::uint32_t row2Cell = grid.CellAt(Mm(8.8, 4.0));
    ASSERT_FALSE(sites.HasSite(size, straightCell));
    ASSERT_TRUE(sites.HasSite(size, row2Cell));
    ASSERT_NE(sites.GetSite(size, row2Cell), grid.GetCellCentre(row2Cell));

    GlobalRouter router(board, facts, grid);
    const Connection aToB{NetIndex{0}, PadIndex{0}, PadIndex{1}};
    const std::optional<GlobalPath> path = router.RouteOne(aToB);
    ASSERT_TRUE(path.has_value());
    const GlobalPath planned = path.value_or(GlobalPath{});
    const std::vector<std::uint32_t> viaCells = ViaCells(planned);
    ASSERT_EQ(viaCells.size(), 1U);
    EXPECT_EQ(viaCells[0], row2Cell);
    // The control: the same board with a 10 um via, small enough to fit in row 3 between the thin keepouts.
    // Then the plan changes layer in row 3, so it is row 3 having no site for the real via that moves it.
    RoutingFacts tinyVia = facts;
    for (NetSizes& sizes : tinyVia.netSizes) {
        sizes.viaDiameter = Nm(10'000);
        sizes.viaDrill = Nm(5'000);
    }
    const RouteGrid tinyGrid(board, tinyVia);
    ASSERT_TRUE(tinyGrid.GetViaSitesConst().HasSite(tinyGrid.GetViaSitesConst().GetSizeOf(NetIndex{0}),
                                                    straightCell));
    GlobalRouter tinyRouter(board, tinyVia, tinyGrid);
    const std::optional<GlobalPath> tinyPath = tinyRouter.RouteOne(aToB);
    ASSERT_TRUE(tinyPath.has_value());
    EXPECT_EQ(ViaCells(tinyPath.value_or(GlobalPath{})), std::vector<std::uint32_t>{straightCell});

    const DrawPath drawn = ToDrawPath(grid, planned, NetIndex{0}, board.GetBoardPosition(PadIndex{0}),
                                      board.GetBoardPosition(PadIndex{1}));
    std::vector<Point> drawnVias;
    std::uint32_t layer = drawn.startLayer;
    for (const Waypoint& waypoint : drawn.waypoints) {
        if (waypoint.layer != layer) {
            drawnVias.push_back(waypoint.at);
            layer = waypoint.layer;
        }
    }
    ASSERT_EQ(drawnVias.size(), 1U);
    EXPECT_EQ(drawnVias[0], sites.GetSite(size, viaCells[0]));
    EXPECT_NE(drawnVias[0], grid.GetCellCentre(viaCells[0]));
}
