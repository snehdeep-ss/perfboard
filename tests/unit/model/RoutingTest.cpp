// The model's routing facts (M7-T7, Routing.hpp): a net's sizes are found by layer, and CheckRoutingFacts
// stops the program on broken facts (so does SizesFor out of range, in debug builds: not tested here, the
// tests build Release).

#include "perfboard/model/Routing.hpp"

#include "perfboard/model/BoardBuilder.hpp"

#include <cstdint>
#include <functional>
#include <gtest/gtest.h>
#include <utility>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;

Point P(const std::int64_t x, const std::int64_t y)
{
    return {Nm(x), Nm(y)};
}

// Two pads (a through-hole one on every layer, a surface one on F.Cu); F.Cu, In1.Cu (a plane) and B.Cu; each
// net with its own width on each layer.
RoutingFacts Facts(const std::size_t nets)
{
    RoutingFacts facts;
    facts.padLibCopper = {Box{P(-1'500'000, -500'000), P(-500'000, 500'000)},
                          Box{P(500'000, -300'000), P(1'500'000, 300'000)}};
    facts.padCopperLayers = {0b1'0101, 0b1};
    facts.copperLayers = {{0, "F.Cu", false}, {4, "In1.Cu", true}, {2, "B.Cu", false}};
    facts.minimums.clearance = Nm(127'000);
    facts.minimums.trackWidth = Nm(127'000);
    facts.minimums.viaDiameter = Nm(450'000);
    facts.minimums.throughDrill = Nm(200'000);
    facts.minimums.holeClearance = Nm(250'000);
    facts.minimums.holeToHole = Nm(250'000);
    facts.minimums.copperEdgeClearance = Nm(500'000);
    for (std::size_t i = 0; i < nets * facts.copperLayers.size(); ++i) {
        NetSizes sizes;
        sizes.trackWidth = Nm(250'000 + static_cast<std::int64_t>(i));
        sizes.clearance = Nm(200'000);
        sizes.viaDiameter = Nm(800'000);
        sizes.viaDrill = Nm(400'000);
        facts.netSizes.push_back(sizes);
    }
    facts.netTrackLayers.assign(nets, 0b101); // F.Cu, B.Cu: In1.Cu is a plane
    facts.netCanHaveVias.assign(nets, 1);
    facts.placeRules = {"no_vias_inside_u1"};
    facts.rulesFile = RulesFile::k_Read;
    return facts;
}

// A board with one part, its two pads on two nets.
Board TwoPadBoard()
{
    BoardBuilder builder({"GND", "VCC"});
    PartInput part;
    part.id = "id-u1";
    part.refdes = "U1";
    part.pose = {P(10'000'000, 10'000'000), 0.0, 1.0, 1.0};
    part.courtyard = Box{P(-2'000'000, -2'000'000), P(2'000'000, 2'000'000)};
    static_cast<void>(builder.AddPart(part));
    for (std::uint32_t net = 0; net < 2; ++net) {
        PadInput pad;
        pad.lib = P(net == 0 ? -1'000'000 : 1'000'000, 0);
        pad.net = NetIndex{net};
        builder.AddPad(pad);
    }
    return builder.Build();
}

TEST(RoutingTest, EachNetsSizesAreFoundByLayer)
{
    const RoutingFacts facts = Facts(2);
    CheckRoutingFacts(facts, TwoPadBoard()); // whole
    EXPECT_EQ(facts.SizesFor(NetIndex{0}, 0).trackWidth, Nm(250'000));
    EXPECT_EQ(facts.SizesFor(NetIndex{0}, 2).trackWidth, Nm(250'002));
    EXPECT_EQ(facts.SizesFor(NetIndex{1}, 0).trackWidth, Nm(250'003)); // net by net, each with every layer
    EXPECT_EQ(facts.SizesFor(NetIndex{1}, 1).trackWidth, Nm(250'004));
}

using RoutingDeathTest = ::testing::Test;

// Checks facts for the two-pad board changed by `change`.
void CheckBroken(const std::function<void(RoutingFacts&)>& change)
{
    RoutingFacts facts = Facts(2);
    change(facts);
    CheckRoutingFacts(facts, TwoPadBoard());
}

TEST_F(RoutingDeathTest, BrokenFactsStopTheProgram)
{
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.copperLayers[1].number = 1; }), "isn't a copper layer");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.copperLayers[1].number = 64; }), "isn't a copper layer");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.copperLayers[1].name.clear(); }), "has no name");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.copperLayers[1].number = 0; }), "named twice");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { std::swap(f.copperLayers[1], f.copperLayers[2]); }),
                 "stack order");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.copperLayers.clear(); }), "no copper layer");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.netSizes[2].clearance = Nm(100'000); }),
                 "below the board's minimum");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.padCopperLayers.pop_back(); }), "for every pad");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.padLibCopper[1].max.x = Nm(0); }), "upside down");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.padCopperLayers[0] = 0b100'0000; }),
                 "the board doesn't have");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.netSizes.pop_back(); }),
                 "every net on every copper layer");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.netSizes[3].viaDrill = Nm(-1); }),
                 "a net size is below 0");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.minimums.holeToHole = Nm(-1); }),
                 "a board minimum is below 0");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.netCanHaveVias.pop_back(); }),
                 "layer limits for every net");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.netTrackLayers[1] = 0b1'0001; }),
                 "a layer the board closes"); // In1.Cu, a plane
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.placeRules.emplace_back(); }),
                 "a place rule has no name");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.netCanHaveVias[0] = 2; }), "isn't 0 or 1");
    EXPECT_DEATH(CheckBroken([](RoutingFacts& f) { f.rulesFile = RulesFile::k_Unreadable; }),
                 "a rules file that didn't read");
}

} // namespace
