// Exit check 8's property test (D1-T10) on the boards the decoupling view was checked on (D1-T9): moving any
// detected decoupling capacitor 5 mm further from its IC power pin never lowers its pad-pair term, as placed
// and turned 90°, 180° and 270°.
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/kernel/PlacementRequest.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/model/Score.hpp"
#include "perfboard/solvers/PlacementJob.hpp"

#include <cctype>
#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <iostream>
#include <string>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::Nm;
using namespace perfboard;

constexpr double k_awayNm = 5'000'000.0; // 5 mm
// Each pair's length is rounded to the nearest nm, and so is the move: a change this small is no change.
constexpr std::int64_t k_roundingNm = 2;

// 5 mm from `pad`, straight away from `pin` (along +x if they stand on the same spot).
model::Point Away(const model::Point pad, const model::Point pin)
{
    const double dx = static_cast<double>((pad.x - pin.x).GetValue());
    const double dy = static_cast<double>((pad.y - pin.y).GetValue());
    const double norm = std::hypot(dx, dy);
    if (norm < 1.0) {
        return {Nm(std::llround(k_awayNm)), Nm(0)};
    }
    return {Nm(std::llround(k_awayNm * dx / norm)), Nm(std::llround(k_awayNm * dy / norm))};
}

class DecouplingScoreTest : public ::testing::TestWithParam<std::string>
{
};

TEST_P(DecouplingScoreTest, MovingACapacitorFiveMmFromItsPinNeverLowersItsTerm)
{
    const kernel::Session session(test_boards::FindTestBoard(GetParam()).path, {"test", "test", false});
    const model::Board& board = session.GetModelConst();
    const std::vector<model::PadPair> pairs =
        kernel::DetectedPadPairs(board, &session.GetModelAsOpenedConst());
    ASSERT_FALSE(pairs.empty());
    model::Scorer scorer(board, {}, pairs);
    const solvers::Placement placed = solvers::AsPlaced(board);
    int moves = 0;
    int exceptions = 0;
    for (std::size_t i = 0; i < pairs.size(); i += 2) { // each capacitor's power pair, then its ground pair
        const model::PadPair& power = pairs[i];
        const model::PartIndex cap = board.GetPart(power.a);
        const bool isBottom = board.IsBottom(cap);
        const model::SearchPose& asPlaced = placed.poses[cap.value];
        for (const std::int32_t turn : {0, 900, 1800, 2700}) {
            const model::SearchPose start{asPlaced.anchor, model::NormalizeDdeg(asPlaced.angle + Ddeg(turn))};
            static_cast<void>(scorer.ApplyMove(cap, start, isBottom));
            // The power pad's length grows by 5 mm; the ground pad's shrinks by at most 5 mm (the IC stays).
            const model::Point step = Away(model::ApplySearch(board.GetLibPosition(power.a), start),
                                           board.GetBoardPosition(power.b));
            const model::SearchPose away{{start.anchor.x + step.x, start.anchor.y + step.y}, start.angle};
            exceptions += scorer.MoveChange(cap, away, isBottom).pairDistanceNm < -k_roundingNm ? 1 : 0;
            ++moves;
        }
        static_cast<void>(scorer.ApplyMove(cap, asPlaced, isBottom));
    }
    std::cout << "[ decap ] " << GetParam() << ": " << pairs.size() / 2 << " capacitors, " << moves
              << " moves, " << exceptions << " exceptions\n";
    EXPECT_EQ(exceptions, 0);
}

INSTANTIATE_TEST_SUITE_P(Boards, DecouplingScoreTest,
                         ::testing::Values("One-Air-Max", "CM5_MINIMA_3", "kit-dev-coldfire-xilinx_5213",
                                           "tinytapeout-demo"),
                         [](const ::testing::TestParamInfo<std::string>& board) {
                             std::string name;
                             for (const char c : board.param) {
                                 if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
                                     name += c;
                                 }
                             }
                             return name;
                         });

} // namespace
