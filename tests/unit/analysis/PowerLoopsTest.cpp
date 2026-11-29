// analysis PowerLoops (M5-T14), on a hand-made model of tests/boards/power-loops (its README has every sum
// worked by hand): the hot loops found by pin names and an inductor on the switch net, each measured to the
// nm with its shortest capacitor; a buck-boost's two loops (PMID and SYS); the switch nodes; a decoupling
// loop; a pin named SW with no inductor left out; a capacitor turned round gets longer; loops that can't be
// closed say why; a boost, an inverting converter and a controller named and not measured (their input
// capacitor is not their hot loop); the shortest whole loop, not the + pad nearest the pin, and ties to the
// lower refdes; power input names before VIN; and the property test: a capacitor moved 5 mm straight away
// from its pins never shortens its loop.

#include "perfboard/analysis/PowerLoops.hpp"

#include "perfboard/analysis/NetRoles.hpp"
#include "perfboard/model/BoardBuilder.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace perfboard;

model::Point Mm(const double x, const double y)
{
    return {core::Nm(std::llround(x * 1e6)), core::Nm(std::llround(y * 1e6))};
}

struct PinSpec
{
    double x;
    double y;
    std::string net;
    std::string name;
};

class Maker
{
public:
    explicit Maker(std::vector<std::string> nets) : m_nets(nets), m_builder(std::move(nets)) {}

    // A part with pads at `pins` (lib positions in mm), at (x, y) mm turned `angle` degrees; SetShift's
    // shift is added to both x and y.
    void Add(const std::string& refdes, const std::string& value, const double x, const double y,
             const double angle, const std::vector<PinSpec>& pins)
    {
        model::PartInput part;
        part.id = refdes;
        part.refdes = refdes;
        part.value = value;
        part.pose = {Mm(x + m_shift, y + m_shift), angle, 1.0, 1.0};
        part.courtyard = model::Box{Mm(-2, -2), Mm(2, 2)};
        const model::PartIndex index = m_builder.AddPart(part);
        int number = 1;
        for (const PinSpec& pin : pins) {
            const auto net = static_cast<std::uint32_t>(std::ranges::find(m_nets, pin.net) - m_nets.begin());
            model::PadInput pad{index, Mm(pin.x, pin.y), model::NetIndex{net}, std::nullopt};
            pad.pinName = pin.name;
            pad.pinType = "passive";
            pad.number = std::to_string(number++);
            static_cast<void>(m_builder.AddPad(pad));
        }
    }

    void SetShift(const double shift) { m_shift = shift; }
    [[nodiscard]] model::Board Build()
    {
        m_builder.SetOutlineBox(model::Box{Mm(0, 0), Mm(100, 50)});
        return m_builder.Build();
    }

private:
    std::vector<std::string> m_nets;
    model::BoardBuilder m_builder;
    double m_shift = 0.0;
};

// tests/boards/power-loops/make-board.py's parts, the same places; everything moved by `shift` mm.
model::Board KnownAnswerBoard(const double shift = 0.0)
{
    Maker maker({"VIN", "PGND", "SW",   "VOUT", "PMID", "SW1",  "SW2", "SYS", "+3V3", "GND", "IO",  "BUS",
                 "BIN", "BSW",  "BOUT", "IIN",  "ISW",  "INEG", "CIN", "CHO", "CSW",  "CLO", "COUT"});
    maker.SetShift(shift);
    maker.Add("U1", "BUCK", 20, 20, 0,
              {{-1, 0, "VIN", "V_{IN}"}, {0, 0, "PGND", "GND"}, {1, 0, "SW", "SW"}, {0, 1, "VOUT", "FB"}});
    maker.Add("L1", "1uH", 25, 16, 0, {{-1, 0, "SW", "1"}, {1, 0, "VOUT", "2"}});
    maker.Add("C1", "10uF", 19.5, 17, 0, {{-0.5, 0, "VIN", "1"}, {0.5, 0, "PGND", "2"}});
    maker.Add("C2", "22uF", 22.5, 24, 180, {{-0.5, 0, "VIN", "1"}, {0.5, 0, "PGND", "2"}});
    maker.Add("U2", "BUCKBOOST", 40, 20, 0,
              {{-1, -1, "PMID", "PMID"},
               {0, -1, "SW1", "SW1"},
               {1, 0, "PGND", "GND"},
               {0, 1, "SW2", "SW2"},
               {-1, 1, "SYS", "SYS"}});
    maker.Add("L2", "1uH", 44, 20, 0, {{0, -1, "SW1", "1"}, {0, 1, "SW2", "2"}});
    maker.Add("C3", "10uF", 39.5, 16, 0, {{-0.5, 0, "PMID", "1"}, {0.5, 0, "PGND", "2"}});
    maker.Add("C4", "10uF", 37.5, 25, 0, {{-0.5, 0, "SYS", "1"}, {0.5, 0, "PGND", "2"}});
    maker.Add("U3", "MCU", 60, 20, 0, {{-1, 0, "+3V3", "VDD"}, {1, 0, "GND", "VSS"}, {0, 1, "IO", "IO"}});
    maker.Add("C5", "100nF", 60, 16, 0, {{-0.5, 0, "+3V3", "1"}, {0.5, 0, "GND", "2"}});
    maker.Add("U4", "LOADSWITCH", 60, 30, 0,
              {{-1, 0, "BUS", "SW"}, {1, 0, "GND", "GND"}, {0, 1, "+3V3", "VIN"}});
    maker.Add("R1", "10k", 64, 30, 0, {{-0.5, 0, "BUS", "1"}, {0.5, 0, "IO", "2"}});
    // A boost (L3 back to its own input), an inverting converter (L4 to its own ground), a controller (HO,
    // LO).
    maker.Add("U5", "BOOST", 20, 30, 0,
              {{-1, 0, "BIN", "VIN"}, {0, 0, "PGND", "GND"}, {1, 0, "BSW", "SW"}, {0, 1, "BOUT", "FB"}});
    maker.Add("L3", "4u7", 24, 30, 0, {{-1, 0, "BSW", "1"}, {1, 0, "BIN", "2"}});
    maker.Add("C6", "10uF", 19.5, 27, 0, {{-0.5, 0, "BIN", "1"}, {0.5, 0, "PGND", "2"}});
    maker.Add("U6", "INVERTER", 40, 30, 0,
              {{-1, 0, "IIN", "VIN"}, {0, 0, "PGND", "GND"}, {1, 0, "ISW", "SW"}, {0, 1, "INEG", "FB"}});
    maker.Add("L4", "4u7", 44, 30, 0, {{-1, 0, "ISW", "1"}, {1, 0, "PGND", "2"}});
    maker.Add("C7", "10uF", 39.5, 27, 0, {{-0.5, 0, "IIN", "1"}, {0.5, 0, "PGND", "2"}});
    maker.Add("U7", "CONTROLLER", 50, 30, 0,
              {{-1, -1, "CIN", "VIN"},
               {0, -1, "CHO", "HO"},
               {1, -1, "CSW", "SW"},
               {1, 0, "CLO", "LO"},
               {-1, 0, "PGND", "GND"}});
    maker.Add("L5", "4u7", 54, 30, 0, {{0, -1, "CSW", "1"}, {0, 1, "COUT", "2"}});
    maker.Add("C8", "10uF", 49.5, 27, 0, {{-0.5, 0, "CIN", "1"}, {0.5, 0, "PGND", "2"}});
    return maker.Build();
}

analysis::PowerLoopsResult Loops(const model::Board& board)
{
    const std::vector<analysis::NetRoleInfo> roles = analysis::FindNetRoles(board);
    const analysis::DecouplingResult pairs = analysis::FindDecoupling(board, roles, &board);
    return analysis::MeasurePowerLoops(board, analysis::FindHotLoops(board), pairs.pairs);
}

std::string PartOf(const model::Board& board, const model::PadIndex pad)
{
    return board.GetDesignConst().partNames[board.GetPart(pad).value];
}

// A hot loop the test has just asserted is there (an empty loop otherwise, so the checks after it fail).
analysis::MeasuredLoop Hot(const analysis::PowerLoopsResult& loops, const std::size_t k)
{
    return loops.hot.at(k).value_or(analysis::MeasuredLoop{});
}

// A pin the finder found (pad 0 otherwise, so the name checks after it fail).
model::PadIndex Pad(const std::optional<model::PadIndex>& pad)
{
    EXPECT_TRUE(pad.has_value());
    return pad.value_or(model::PadIndex{});
}

std::string PinOf(const model::Board& board, const model::PadIndex pad)
{
    return board.GetDesignConst().padPinNames[pad.value];
}

TEST(PowerLoopsTest, KnownAnswersToTheNanometre)
{
    const model::Board board = KnownAnswerBoard();
    const analysis::PowerLoopsResult loops = Loops(board);
    const model::Design& design = board.GetDesignConst();
    // U1's, U2's two, U5's, U6's, U7's; U4's SW pin has no inductor on its net.
    ASSERT_EQ(loops.hotSpecs.size(), 6U);
    ASSERT_EQ(loops.hot.size(), 6U);
    EXPECT_EQ(loops.hotSpecs[0].kind, analysis::SwitchKind::k_Buck);

    // U1: C1 (6 mm) beats C2 (10.128990 mm, turned round).
    EXPECT_EQ(design.partNames[loops.hotSpecs[0].ic.value], "U1");
    EXPECT_EQ(PinOf(board, Pad(loops.hotSpecs[0].input)), "V_{IN}");
    EXPECT_EQ(loops.hotSpecs[0].capacitors.size(), 2U);
    ASSERT_TRUE(loops.hot[0]);
    EXPECT_EQ(design.partNames[Hot(loops, 0).capacitor.cap.value], "C1");
    EXPECT_EQ(Hot(loops, 0).length.toPinNm, core::Nm(3'000'000));
    EXPECT_EQ(Hot(loops, 0).length.fromGroundNm, core::Nm(3'000'000));
    EXPECT_EQ(Hot(loops, 0).length.totalNm, core::Nm(6'000'000));
    EXPECT_EQ(Hot(loops, 0).padGapNm, core::Nm(1'000'000));
    EXPECT_NEAR(Hot(loops, 0).areaNoPlaneMm2, 3.0, 1e-9);

    // U2's buck side: PMID with C3, 3 + sqrt(17) mm.
    EXPECT_EQ(PinOf(board, loops.hotSpecs[1].switchPads.front()), "SW1");
    EXPECT_EQ(PinOf(board, Pad(loops.hotSpecs[1].input)), "PMID");
    EXPECT_EQ(PinOf(board, Pad(loops.hotSpecs[1].ground)), "GND");
    ASSERT_TRUE(loops.hot[1]);
    EXPECT_EQ(design.partNames[Hot(loops, 1).capacitor.cap.value], "C3");
    EXPECT_EQ(Hot(loops, 1).length.toPinNm, core::Nm(3'000'000));
    EXPECT_EQ(Hot(loops, 1).length.fromGroundNm, core::Nm(4'123'106));
    EXPECT_EQ(Hot(loops, 1).length.totalNm, core::Nm(7'123'106));
    EXPECT_NEAR(Hot(loops, 1).areaNoPlaneMm2, 3.561553, 1e-9);

    // U2's boost side: SYS with C4, sqrt(20) + sqrt(34) mm.
    EXPECT_EQ(PinOf(board, loops.hotSpecs[2].switchPads.front()), "SW2");
    EXPECT_EQ(PinOf(board, Pad(loops.hotSpecs[2].input)), "SYS");
    ASSERT_TRUE(loops.hot[2]);
    EXPECT_EQ(design.partNames[Hot(loops, 2).capacitor.cap.value], "C4");
    EXPECT_EQ(Hot(loops, 2).length.toPinNm, core::Nm(4'472'136));
    EXPECT_EQ(Hot(loops, 2).length.fromGroundNm, core::Nm(5'830'952));
    EXPECT_EQ(Hot(loops, 2).length.totalNm, core::Nm(10'303'088));
    EXPECT_NEAR(Hot(loops, 2).areaNoPlaneMm2, 5.151544, 1e-9);

    EXPECT_EQ(loops.hotSpecs[1].kind, analysis::SwitchKind::k_BuckBoost);
    EXPECT_EQ(loops.hotSpecs[2].kind, analysis::SwitchKind::k_BuckBoost);

    // Switch nodes: U1.3 to L1.1 is a 3-4-5 triangle; U2's to L2's pads 4 mm each; U5's and U6's 2 mm, U7's 3
    // mm.
    EXPECT_EQ(loops.switchNodeNm,
              (std::vector<core::Nm>{core::Nm(5'000'000), core::Nm(4'000'000), core::Nm(4'000'000),
                                     core::Nm(2'000'000), core::Nm(2'000'000), core::Nm(3'000'000)}));
    EXPECT_EQ(PartOf(board, loops.hotSpecs[0].inductorPads.front()), "L1");

    // C5 decouples U3: twice sqrt(16.25) mm.
    ASSERT_EQ(loops.decoupling.size(), 1U);
    EXPECT_EQ(design.partNames[loops.decoupling[0].capacitor.cap.value], "C5");
    EXPECT_EQ(PinOf(board, loops.decoupling[0].icPin), "VDD");
    EXPECT_EQ(loops.decoupling[0].length.totalNm, core::Nm(8'062'258));

    EXPECT_EQ(loops.hotTotalNm, core::Nm(23'426'194));
    EXPECT_EQ(loops.switchTotalNm, core::Nm(20'000'000));
    EXPECT_EQ(loops.decouplingTotalNm, core::Nm(8'062'258));
}

TEST(PowerLoopsTest, ABoostAnInvertingConverterAndAControllerAreNamedNotMeasured)
{
    // Their input capacitors (C6, C7, C8) would give 6, 6 and 5.162278 mm, but that is not their hot loop.
    const model::Board board = KnownAnswerBoard();
    const analysis::PowerLoopsResult loops = Loops(board);
    ASSERT_EQ(loops.hotSpecs.size(), 6U);
    const std::vector<std::pair<analysis::SwitchKind, std::string>> expected{
        {analysis::SwitchKind::k_Boost, "a boost"},
        {analysis::SwitchKind::k_Inverting, "an inverting converter"},
        {analysis::SwitchKind::k_Controller, "a controller"}};
    for (std::size_t k = 0; k < expected.size(); ++k) {
        const analysis::HotLoopSpec& spec = loops.hotSpecs[3 + k];
        EXPECT_EQ(spec.kind, expected[k].first) << spec.reason;
        EXPECT_FALSE(loops.hot[3 + k]) << spec.reason;
        EXPECT_FALSE(spec.input);
        EXPECT_TRUE(spec.capacitors.empty());
        EXPECT_NE(spec.reason.find(expected[k].second), std::string::npos) << spec.reason;
        EXPECT_NE(spec.reason.find("not measured"), std::string::npos) << spec.reason;
        // A user reads it: no internal row number (M5-T19).
        EXPECT_FALSE(std::regex_search(spec.reason, std::regex("B[0-9]{2,}"))) << spec.reason;
    }
    EXPECT_EQ(loops.hotTotalNm, core::Nm(23'426'194)); // U1's and U2's only
}

TEST(PowerLoopsTest, TheShortestWholeLoopWinsAndTiesGoToTheLowerRefdes)
{
    Maker maker({"IN", "PGND", "SW", "OUT", "IN2", "SW2", "OUT2"});
    // U1: VIN (9, 10), PGND (10, 10). C1's + pad (9, 11) is nearest VIN (1 mm) but its - pad (9, 16) is far:
    // 1 + sqrt(1 + 36) = 7.082763 mm. C2's + pad is 2 mm off, its - pad 2 mm: 4 mm. The shorter whole loop is
    // C2's.
    maker.Add("U1", "BUCK", 10, 10, 0, {{-1, 0, "IN", "VIN"}, {0, 0, "PGND", "PGND"}, {1, 0, "SW", "SW"}});
    maker.Add("L1", "1uH", 14, 10, 0, {{-1, 0, "SW", "1"}, {1, 0, "OUT", "2"}});
    maker.Add("C1", "10uF", 9, 13.5, 0, {{0, -2.5, "IN", "1"}, {0, 2.5, "PGND", "2"}});
    maker.Add("C2", "10uF", 9.5, 8, 0, {{-0.5, 0, "IN", "1"}, {0.5, 0, "PGND", "2"}});
    // U2: C10 and C9 give the same 6 mm (mirror images); C10 comes first in the parts, C9 first by refdes.
    maker.Add("U2", "BUCK", 30, 10, 0, {{-1, 0, "IN2", "VIN"}, {0, 0, "PGND", "PGND"}, {1, 0, "SW2", "SW"}});
    maker.Add("L2", "1uH", 34, 10, 0, {{-1, 0, "SW2", "1"}, {1, 0, "OUT2", "2"}});
    maker.Add("C10", "10uF", 29.5, 7, 0, {{-0.5, 0, "IN2", "1"}, {0.5, 0, "PGND", "2"}});
    maker.Add("C9", "10uF", 29.5, 13, 0, {{-0.5, 0, "IN2", "1"}, {0.5, 0, "PGND", "2"}});
    const model::Board board = maker.Build();
    const analysis::PowerLoopsResult loops =
        analysis::MeasurePowerLoops(board, analysis::FindHotLoops(board), {});
    ASSERT_EQ(loops.hotSpecs.size(), 2U);
    const model::Design& design = board.GetDesignConst();
    ASSERT_TRUE(loops.hot[0]);
    EXPECT_EQ(design.partNames[Hot(loops, 0).capacitor.cap.value], "C2");
    EXPECT_EQ(Hot(loops, 0).length.totalNm, core::Nm(4'000'000));
    ASSERT_TRUE(loops.hot[1]);
    EXPECT_EQ(design.partNames[Hot(loops, 1).capacitor.cap.value], "C9");
    EXPECT_EQ(Hot(loops, 1).length.totalNm, core::Nm(6'000'000));
}

TEST(PowerLoopsTest, PowerInputNamesComeBeforeVin)
{
    Maker maker({"IN", "PIN", "PGND", "SW", "OUT"});
    // VIN sits next to the switch pin, PVIN farther: the power input PVIN is the loop's pin.
    maker.Add("U1", "BUCK", 10, 10, 0,
              {{0, -1, "IN", "VIN"}, {-2, 0, "PIN", "PVIN"}, {0, 0, "SW", "SW"}, {0, 1, "PGND", "PGND"}});
    maker.Add("L1", "1uH", 14, 10, 0, {{-1, 0, "SW", "1"}, {1, 0, "OUT", "2"}});
    const model::Board board = maker.Build();
    const std::vector<analysis::HotLoopSpec> specs = analysis::FindHotLoops(board);
    ASSERT_EQ(specs.size(), 1U);
    EXPECT_EQ(PinOf(board, Pad(specs[0].input)), "PVIN");
}

TEST(PowerLoopsTest, TheSameWhereverTheBoardIs)
{
    const analysis::PowerLoopsResult here = Loops(KnownAnswerBoard());
    const analysis::PowerLoopsResult there = Loops(KnownAnswerBoard(7.25));
    EXPECT_EQ(here.hotSpecs, there.hotSpecs);
    EXPECT_EQ(here.hot, there.hot);
    EXPECT_EQ(here.switchNodeNm, there.switchNodeNm);
    EXPECT_EQ(here.decoupling, there.decoupling);
}

TEST(PowerLoopsTest, ACapacitorTurnedRoundIsLonger)
{
    // C2 as placed (180 degrees) and turned back to 0 degrees: its pads swap.
    const analysis::LoopPoints turned{Mm(23, 24), Mm(22, 24), Mm(19, 20), Mm(20, 20)};
    const analysis::LoopPoints straight{Mm(22, 24), Mm(23, 24), Mm(19, 20), Mm(20, 20)};
    EXPECT_EQ(analysis::MeasureLoop(turned).totalNm, core::Nm(10'128'990)); // sqrt(32) + sqrt(20)
    EXPECT_EQ(analysis::MeasureLoop(straight).totalNm, core::Nm(10'000'000));
}

TEST(PowerLoopsTest, MovedAwayGoesStraightFromThePins)
{
    // C1: its middle (19.5, 17) is straight above the pins' middle (19.5, 20), so it moves up to y = 12.
    const analysis::LoopPoints c1{Mm(19, 17), Mm(20, 17), Mm(19, 20), Mm(20, 20)};
    const analysis::LoopPoints moved = analysis::MovedAway(c1, analysis::k_moveAwayNm);
    EXPECT_EQ(moved.capPlus, Mm(19, 12));
    EXPECT_EQ(moved.capMinus, Mm(20, 12));
    EXPECT_EQ(moved.icPin, c1.icPin);
    EXPECT_EQ(analysis::MeasureLoop(moved).totalNm, core::Nm(16'000'000));
    // The two middles meet (a capacitor across the pins, turned round): it moves along +x, and the loop
    // still can't get shorter.
    const analysis::LoopPoints across{Mm(21, 20), Mm(19, 20), Mm(19, 20), Mm(21, 20)};
    const analysis::LoopPoints acrossMoved = analysis::MovedAway(across, analysis::k_moveAwayNm);
    EXPECT_EQ(acrossMoved.capPlus, Mm(26, 20));
    EXPECT_GE(analysis::MeasureLoop(acrossMoved).totalNm, analysis::MeasureLoop(across).totalNm);
}

TEST(PowerLoopsTest, PropertyNoMoveAwayShortensALoop)
{
    const model::Board board = KnownAnswerBoard();
    const analysis::MoveAwayCheck check = analysis::CheckMoveAway(board, Loops(board));
    EXPECT_EQ(check.moves, 5U); // C1 and C2 (U1), C3, C4 (U2), C5 (U3's decoupling)
    EXPECT_TRUE(check.exceptions.empty()) << check.exceptions.front();
}

TEST(PowerLoopsTest, LoopsThatCannotBeClosedSayWhy)
{
    Maker maker({"IN", "GND", "LX", "OUT", "EN"});
    // U1 has no capacitor between IN and GND; U2 has no pin named as an input.
    maker.Add("U1", "BUCK", 10, 10, 0, {{-1, 0, "IN", "PVIN"}, {0, 0, "GND", "PGND"}, {1, 0, "LX", "LX"}});
    maker.Add("L1", "1uH", 14, 10, 0, {{-1, 0, "LX", "1"}, {1, 0, "OUT", "2"}});
    maker.Add("U2", "BUCK", 30, 10, 0, {{-1, 0, "EN", "EN"}, {0, 0, "GND", "GND"}, {1, 0, "LX", "PH"}});
    maker.Add("C1", "10uF", 10, 14, 0, {{-0.5, 0, "OUT", "1"}, {0.5, 0, "GND", "2"}});
    const model::Board board = maker.Build();
    const analysis::PowerLoopsResult loops =
        analysis::MeasurePowerLoops(board, analysis::FindHotLoops(board), {});
    ASSERT_EQ(loops.hotSpecs.size(), 2U);
    EXPECT_FALSE(loops.hot[0]);
    EXPECT_NE(loops.hotSpecs[0].reason.find("no capacitor between those two nets"), std::string::npos)
        << loops.hotSpecs[0].reason;
    EXPECT_FALSE(loops.hot[1]);
    EXPECT_FALSE(loops.hotSpecs[1].input);
    EXPECT_NE(loops.hotSpecs[1].reason.find("no input pin named"), std::string::npos)
        << loops.hotSpecs[1].reason;
    EXPECT_EQ(loops.hotTotalNm, core::Nm(0));
}

TEST(PowerLoopsTest, SysCountsOnlyOnABuckBoostAndPowerGroundComesFirst)
{
    Maker maker({"IN", "PGND", "SW", "OUT", "SYS"});
    // One switch node: SYS sits nearer the switch pin than VIN, but only a buck-boost's SYS is an input.
    // PGND is chosen over a nearer GND pin.
    maker.Add("U1", "BUCK", 10, 10, 0,
              {{-2, 0, "IN", "VIN"},
               {1, 1, "SYS", "SYS"},
               {0, 0, "SW", "SW"},
               {0, 1, "PGND", "GND"},
               {-1, -1, "PGND", "PGND"}});
    maker.Add("L1", "1uH", 14, 10, 0, {{-1, 0, "SW", "1"}, {1, 0, "OUT", "2"}});
    maker.Add("C1", "10uF", 8, 13, 0, {{-0.5, 0, "IN", "1"}, {0.5, 0, "PGND", "2"}});
    const model::Board board = maker.Build();
    const std::vector<analysis::HotLoopSpec> specs = analysis::FindHotLoops(board);
    ASSERT_EQ(specs.size(), 1U);
    EXPECT_EQ(PinOf(board, Pad(specs[0].input)), "VIN");
    EXPECT_EQ(PinOf(board, Pad(specs[0].ground)), "PGND");
    ASSERT_EQ(specs[0].capacitors.size(), 1U);
}

} // namespace
