// Small helpers for the router's tests (M8b2-T5): grid points by column and row of H2's area, a lone pin with
// its stub and terminal, and a net put into the grid. Every case writes its points as G(column, row).

#pragma once

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/RoutingGrid.hpp"
#include "perfboard/schematic/WireRouter.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::test_support {

// The prices and limits T2.5's table started with (M8b2-T5): every known answer of the router's own tests was
// worked out with them, so those tests keep them whatever the tuning step of M8b2-T6a-2 (T2.9b W8) set as the
// layout's (LayoutRules.hpp).
inline constexpr RouterLimits k_startLimits{.stepPrice = 1,
                                            .bendPrice = 3,
                                            .crossingPrice = 16,
                                            .visitLimit = 40'000,
                                            .maxWireSteps = 120,
                                            .detourTimes = 2,
                                            .detourPlusSteps = 12,
                                            .maxCrossingsPerJoin = 3};

// The grid point at column x, row y of the area: column 0 is x = 12.7 mm, row 0 is y = 12.7 mm.
inline PointNm G(const std::int64_t x, const std::int64_t y)
{
    return {k_pageAreaMinNm.xNm + x * k_gridNm, k_pageAreaMinNm.yNm + y * k_gridNm};
}

inline WireNm W(const PointNm aNm, const PointNm bNm)
{
    return {aNm, bNm};
}

// The point `steps` grid steps from `from` the given way.
inline PointNm Out(const PointNm from, const Direction way, const std::int64_t steps)
{
    return Step(from, way, steps * k_gridNm);
}

// A lone pin `refdes`.1 at `end`: its stub of `stubSteps` the given way, its terminal at the stub's end
// leaving the same way.
inline NetPiece LonePin(std::string refdes, const PointNm end, const Direction way,
                        const std::int64_t stubSteps = 2)
{
    const PointNm stubEnd = Out(end, way, stubSteps);
    NetPiece piece;
    piece.pins.push_back({PinRef{std::move(refdes), "1"}, end});
    piece.stubs.push_back({end, stubEnd});
    piece.terminals.push_back({stubEnd, way});
    return piece;
}

// Puts a net's pieces into the grid: its pin ends as connection points, its stubs and wires as wires.
inline void AddNet(RoutingGrid& grid, const NetToRoute& net)
{
    for (const NetPiece& piece : net.pieces) {
        for (const PiecePin& pin : piece.pins) {
            grid.AddConnectionPoint(pin.endNm, net.name);
        }
        for (const WireNm& wire : piece.stubs) {
            grid.AddWire(net.name, wire.aNm, wire.bNm);
        }
        for (const WireNm& wire : piece.wires) {
            grid.AddWire(net.name, wire.aNm, wire.bNm);
        }
    }
}

inline NetToRoute Net(std::string name, std::vector<NetPiece> pieces)
{
    NetToRoute net;
    net.name = std::move(name);
    net.pieces = std::move(pieces);
    return net;
}

// The box with corners at two grid points, the upper left one first.
inline ScoredBoxNm Box(const PointNm aNm, const PointNm bNm)
{
    return {aNm, bNm};
}

} // namespace perfboard::schematic::test_support
