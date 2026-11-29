// The pours as plain data (L1-V2, Pours.hpp): which nets have a pour, and CheckPourFacts passing sound facts
// and stopping on broken ones.

#include "perfboard/model/Pours.hpp"

#include <cstdint>
#include <gtest/gtest.h>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;

Point P(const std::int64_t x, const std::int64_t y)
{
    return {Nm(x), Nm(y)};
}

// Net 1 has a pour on layer 1 (a square with a square hole); nets 0 and 2 have none. Two layers, three nets.
PourFacts Sound()
{
    PourFacts facts;
    Pour pour;
    pour.net = NetIndex{1};
    pour.layer = 1;
    pour.rings = {{P(0, 0), P(10, 0), P(10, 10), P(0, 10)}, {P(4, 4), P(6, 4), P(6, 6), P(4, 6)}};
    pour.priority = 2;
    pour.clearanceNm = Nm(200'000);
    pour.minWidthNm = Nm(250'000);
    facts.pours.push_back(pour);
    facts.netMinTrackWidthNm = {Nm(100'000), Nm(100'000), Nm(0)};
    return facts;
}

TEST(PoursTest, KnowsWhichNetsHaveAPour)
{
    const PourFacts facts = Sound();
    EXPECT_FALSE(facts.HasPour(NetIndex{0}));
    EXPECT_TRUE(facts.HasPour(NetIndex{1}));
    EXPECT_FALSE(facts.HasPour(NetIndex{2}));
}

TEST(PoursTest, SoundFactsPass)
{
    CheckPourFacts(Sound(), 2, 3); // stops the program if not
    SUCCEED();
}

TEST(PoursTest, BrokenFactsStopTheProgram)
{
    const auto check = [](const PourFacts& facts) { CheckPourFacts(facts, 2, 3); };
    PourFacts net = Sound();
    net.pours[0].net = NetIndex{3};
    EXPECT_DEATH(check(net), "a net the model doesn't know");
    PourFacts layer = Sound();
    layer.pours[0].layer = 2;
    EXPECT_DEATH(check(layer), "a layer that isn't copper");
    PourFacts noRing = Sound();
    noRing.pours[0].rings.clear();
    EXPECT_DEATH(check(noRing), "no outline");
    PourFacts shortRing = Sound();
    shortRing.pours[0].rings[1].pop_back();
    shortRing.pours[0].rings[1].pop_back();
    EXPECT_DEATH(check(shortRing), "fewer than 3 points");
    PourFacts width = Sound();
    width.pours[0].minWidthNm = Nm(-1);
    EXPECT_DEATH(check(width), "below 0");
    PourFacts widths = Sound();
    widths.netMinTrackWidthNm.pop_back();
    EXPECT_DEATH(check(widths), "one track width for each net");
}

} // namespace
