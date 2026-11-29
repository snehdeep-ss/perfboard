// Tests for the head-to-head's placement score (D1-T17; perfboard/kernel/PlacementScore.hpp) on small model
// boards: no KiCad.

#include "perfboard/kernel/PlacementScore.hpp"

#include "perfboard/kernel/PlacementRequest.hpp"
#include "perfboard/model/BoardBuilder.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace perfboard;
using core::Nm;

model::Point Mm(const double x, const double y)
{
    return {Nm(static_cast<std::int64_t>(x * 1e6)), Nm(static_cast<std::int64_t>(y * 1e6))};
}

// Where each part sits (x in mm, at y = 10 mm). The board: an MCU and its decoupling capacitor on +3V3 and
// GND, a connector, a locked resistor, a plain resistor; the same parts in the same order for every
// placement.
struct Places
{
    double u1 = 10;
    double c1 = 12.5;
    double j1 = 30;
    double r9 = 40;
    double r1 = 50;
};

model::Board MakeBoard(const Places& places)
{
    model::BoardBuilder builder({"+3V3", "GND", "SIG"});
    const auto add = [&](const std::string& refdes, const std::string& value, const std::string& libId,
                         const double x, const std::vector<std::pair<std::string, std::uint32_t>>& pins,
                         const bool isLocked) {
        model::PartInput part;
        part.id = "id-" + refdes;
        part.refdes = refdes;
        part.value = value;
        part.libId = libId;
        part.pose = {Mm(x, 10), 0.0, 1.0, 1.0};
        part.isLocked = isLocked;
        part.courtyard = model::Box{Mm(-1, -1), Mm(1, 1)};
        const model::PartIndex index = builder.AddPart(part);
        double offset = 0.0;
        for (const auto& [number, net] : pins) {
            model::PadInput pad{index, Mm(offset, 0), model::NetIndex{net}, std::nullopt};
            pad.number = number;
            static_cast<void>(builder.AddPad(pad));
            offset += 0.5;
        }
    };
    add("U1", "MCU", "Package_QFP:LQFP-32", places.u1, {{"1", 0}, {"2", 1}, {"3", 2}}, false);
    add("C1", "100nF", "Capacitor_SMD:C_0402", places.c1, {{"1", 0}, {"2", 1}}, false);
    add("J1", "Conn", "Connector:Conn_01x02", places.j1, {{"1", 2}, {"2", 1}}, false);
    add("R9", "10k", "Resistor_SMD:R_0402", places.r9, {{"1", 2}, {"2", 1}}, true);
    add("R1", "10k", "Resistor_SMD:R_0402", places.r1, {{"1", 2}, {"2", 0}}, false);
    return builder.Build();
}

TEST(PlacementScoreTest, AnUnchangedBoardMovedNoFixedPart)
{
    const model::Board board = MakeBoard({});
    const kernel::PlacementScore score = kernel::ScorePlacement(board, board);
    EXPECT_EQ(score.fixedMoved, 0);
    EXPECT_EQ(score.fixed,
              (std::vector<kernel::FixedPartCheck>{{"J1", "a connector", false}, {"R9", "locked", false}}));
    EXPECT_EQ(score.decouplingPairs, 1);
    EXPECT_GT(score.terms.pairDistanceNm, 0);
    // The terms are our model's, with the pairs the placement search pulls together.
    EXPECT_EQ(score.terms, model::Scorer(board, {}, kernel::DetectedPadPairs(board, &board)).GetTermsConst());
}

TEST(PlacementScoreTest, MovesAreJudgedAgainstTheBoardAsOpened)
{
    const model::Board asOpened = MakeBoard({});
    Places moved;
    moved.j1 = 35; // a connector the engine keeps in place
    moved.c1 = 20; // the capacitor away from its MCU
    moved.r1 = 60; // a part free to move
    const kernel::PlacementScore score = kernel::ScorePlacement(MakeBoard(moved), asOpened);
    EXPECT_EQ(score.fixedMoved, 1);
    EXPECT_EQ(score.fixed,
              (std::vector<kernel::FixedPartCheck>{{"J1", "a connector", true}, {"R9", "locked", false}}));
    // The same pair as on the board as opened, now longer.
    EXPECT_EQ(score.decouplingPairs, 1);
    EXPECT_GT(score.terms.pairDistanceNm, kernel::ScorePlacement(asOpened, asOpened).terms.pairDistanceNm);
}

} // namespace
