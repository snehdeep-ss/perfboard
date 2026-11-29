// model Score's pad pairs (D1-T10): moving a capacitor away from its pin never lowers the pair term (exit
// check 8's property), and the term's weight. The 10,000-move rescore and the allocation count with pad pairs
// are in ScorePropertyTest.cpp.

#include "ScoreTestBoards.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/model/Score.hpp"

#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <random>
#include <string>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::model::test;

// A capacitor C1 (two pads 1 mm apart) and an IC U1 (a VDD pin and a GND pin 2 mm apart), paired pad to pin.
// In 1,000 random spots and turns, moving C1 5 mm straight away from U1's VDD pin never lowers the pad-pair
// term (but for 1 nm of rounding per pair: D1 exit check 8's property; also checked on One-Air-Max's real
// pairs).
TEST(ScorePairsTest, MovingACapacitorAwayFromItsPinNeverLowersThePairTerm)
{
    BoardBuilder builder({"VDD", "GND"});
    const PartIndex u1 = builder.AddPart(Square("U1", Mm(20, 20), false));
    const PadIndex vdd = builder.AddPad({u1, Mm(-1, -1), NetIndex{0}, std::nullopt});
    const PadIndex gnd = builder.AddPad({u1, Mm(-1, 1), NetIndex{1}, std::nullopt});
    const PartIndex c1 = builder.AddPart(Square("C1", Mm(10, 10), false));
    const PadIndex capVdd = builder.AddPad({c1, Mm(-0.5, 0), NetIndex{0}, std::nullopt});
    const PadIndex capGnd = builder.AddPad({c1, Mm(0.5, 0), NetIndex{1}, std::nullopt});
    const Board board = builder.Build();
    const std::vector<PadPair> pairs{{capVdd, vdd}, {capGnd, gnd}};
    Scorer scorer(board, {}, pairs);
    std::mt19937_64 rng(11); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    int exceptions = 0;
    for (int i = 0; i < 1'000; ++i) {
        const SearchPose at{
            Mm(static_cast<double>(rng() % 40'000) / 1000.0, static_cast<double>(rng() % 40'000) / 1000.0),
            Ddeg(static_cast<std::int32_t>(rng() % 3600) - 1799)};
        static_cast<void>(scorer.ApplyMove(c1, at, false));
        // 5 mm straight away from U1's VDD pin, along the line from the pin through C1's own pad: that pad's
        // length grows by 5 mm, the other's shrinks by at most 5 mm (U1 stays where it is).
        const Point pin = board.GetBoardPosition(vdd);
        const Point pad = ApplySearch(board.GetLibPosition(capVdd), at);
        const double dx = static_cast<double>((pad.x - pin.x).GetValue());
        const double dy = static_cast<double>((pad.y - pin.y).GetValue());
        const double norm = std::hypot(dx, dy);
        if (norm < 1.0) {
            continue;
        }
        const SearchPose away{{at.anchor.x + Nm(std::llround(5e6 * dx / norm)),
                               at.anchor.y + Nm(std::llround(5e6 * dy / norm))},
                              at.angle};
        exceptions += scorer.MoveChange(c1, away, false).pairDistanceNm < -2 ? 1 : 0;
    }
    EXPECT_EQ(exceptions, 0);
}

TEST(ScorePairsTest, ThePairTermWeighsItsLengthPerMm)
{
    ScoreTerms terms;
    terms.pairDistanceNm = 4'000'000;
    EXPECT_DOUBLE_EQ(Combine(terms, {}), 2.0 * 4); // 2 per mm by default (D1-T10)
    ScoreWeights weights;
    weights.perPairMm = 3.0;
    EXPECT_DOUBLE_EQ(Combine(terms, weights), 3.0 * 4);
}

} // namespace
