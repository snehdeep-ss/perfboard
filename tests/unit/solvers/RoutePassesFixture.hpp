// The hand-made board of RoutePasses' unit tests (RoutePassesTest.cpp, RoutePassesRepairTest.cpp): two
// connections that must cross, and small helpers to make copper for it.

#pragma once

#include "HandBoards.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/solvers/NetTrees.hpp"
#include "perfboard/solvers/RouteCopper.hpp"
#include "perfboard/solvers/RoutePasses.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace perfboard::solvers::test::passes {

using perfboard::core::Nm;
using namespace perfboard::model;

inline constexpr std::size_t k_front = 0;
inline constexpr std::size_t k_back = 1;
inline constexpr std::uint64_t k_frontOnly = 0b01;
inline constexpr std::uint64_t k_bothLayers = 0b11;

// A 20 x 10 mm board. Net 0: A (2, 5) and B (18, 5). Net 1: D (10, 0.5) and E (10, 9.5). Each pad a 0.4 mm
// square on F.Cu. Above D and below E stand two walls (pads of no net, on both layers) that reach far past
// the board: a hand-made board has no edge the search knows, so they keep a track from going round outside.
// So net 0's connection runs left to right and net 1's top to bottom over the whole height: they must cross.
// `isSealed`: two more walls, left of A and right of B along y = 5, so that net 1's connection can't go round
// net 0's ends either: then only one of the two can be drawn on one layer.
struct Fixture
{
    explicit Fixture(const bool isSealed = false) : facts(Facts(board, isSealed)) {}

    Board board = Build();
    RoutingFacts facts;
    std::vector<Connection> connections = {{NetIndex{0}, PadIndex{0}, PadIndex{1}},
                                           {NetIndex{1}, PadIndex{2}, PadIndex{3}}};
    std::vector<std::uint8_t> isTried = {1, 1};
    std::vector<std::uint32_t> order = {0, 1};
    std::vector<std::vector<Point>> ways = {{}, {}};

    [[nodiscard]] PassJob Job(const std::uint64_t layers) const
    {
        return {connections, isTried, order, ways, layers, 2'000'000};
    }

    static Board Build()
    {
        BoardBuilder builder({"N0", "N1"});
        builder.SetOutlineBox(MmBox(0, 0, 20, 10));
        const std::vector<std::tuple<std::string, double, double, std::uint32_t>> pads = {
            {"A", 2.0, 5.0, 0}, {"B", 18.0, 5.0, 0}, {"D", 10.0, 0.5, 1}, {"E", 10.0, 9.5, 1}};
        for (const auto& [name, x, y, net] : pads) {
            const PartIndex part = builder.AddPart(perfboard::solvers::test::Part(name, x, y, 1.0, 1.0));
            builder.AddPad({part, Mm(0, 0), NetIndex{net}, std::nullopt});
        }
        for (const char* const name : {"W0", "W1", "W2", "W3"}) {
            const PartIndex part = builder.AddPart(perfboard::solvers::test::Part(name, 0, 0, 0.2, 0.2));
            builder.AddPad({part, Mm(0, 0), std::nullopt, std::nullopt});
        }
        return builder.Build();
    }

    static RoutingFacts Facts(const Board& board, const bool isSealed)
    {
        RoutingFacts facts;
        facts.padLibCopper.assign(board.PadCount(), MmBox(-0.2, -0.2, 0.2, 0.2));
        facts.padCopperLayers.assign(board.PadCount(), 0b1);
        facts.padLibCopper[4] = MmBox(9.9, -20, 10.1, 0.25); // the wall above D (its part sits at 0, 0)
        facts.padLibCopper[5] = MmBox(9.9, 9.75, 10.1, 30);  // the wall below E
        facts.padCopperLayers[4] = 0b101;
        facts.padCopperLayers[5] = 0b101;
        // The sealing walls; unsealed, they are two specks far off the board.
        facts.padLibCopper[6] = isSealed ? MmBox(-30, 4.9, 1.75, 5.1) : MmBox(-90, -90, -89.9, -89.9);
        facts.padLibCopper[7] = isSealed ? MmBox(18.25, 4.9, 50, 5.1) : MmBox(-90, -90, -89.9, -89.9);
        facts.padCopperLayers[6] = 0b101;
        facts.padCopperLayers[7] = 0b101;
        facts.copperLayers = {{0, "F.Cu", false}, {2, "B.Cu", false}};
        facts.minimums.clearance = Nm(200'000);
        facts.minimums.trackWidth = Nm(200'000);
        facts.minimums.holeClearance = Nm(250'000);
        facts.minimums.holeToHole = Nm(250'000);
        NetSizes sizes;
        sizes.trackWidth = Nm(200'000);
        sizes.clearance = Nm(200'000);
        sizes.viaDiameter = Nm(600'000);
        sizes.viaDrill = Nm(300'000);
        facts.netSizes.assign(board.NetCount() * 2, sizes);
        facts.netTrackLayers.assign(board.NetCount(), 0b101);
        facts.netCanHaveVias.assign(board.NetCount(), 1);
        return facts;
    }
};

inline bool NeverStop()
{
    return false;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a net, a layer, then the two ends
inline SearchCopper Track(const std::uint32_t net, const std::size_t layer, const Point a, const Point b)
{
    SearchCopper track;
    track.kind = CopperKind::k_Track;
    track.net = NetIndex{net};
    track.layer = layer;
    track.a = a;
    track.b = b;
    track.widthNm = Nm(200'000);
    return track;
}

inline SearchCopper Via(const std::uint32_t net, const Point at)
{
    SearchCopper via;
    via.kind = CopperKind::k_Via;
    via.net = NetIndex{net};
    via.a = at;
    via.b = at;
    via.widthNm = Nm(600'000);
    via.drillNm = Nm(300'000);
    return via;
}

} // namespace perfboard::solvers::test::passes
