// analysis Decoupling (D1-T9), on a hand-made board: capacitors spread over an IC's power pins in pin order,
// the ground pin nearest in the IC's own frame, the IC on the capacitor's sheet first, bulk capacitors and
// capacitors with no IC listed apart, and the pairs the same wherever the parts stand; with the board as
// opened the nearest supply pin, the real ground pin, and far pairs called guesses.

#include "perfboard/analysis/Decoupling.hpp"

#include "perfboard/model/BoardBuilder.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard;

model::Point Mm(const double x, const double y)
{
    return {core::Nm(static_cast<std::int64_t>(x * 1e6)), core::Nm(static_cast<std::int64_t>(y * 1e6))};
}

enum Net : std::uint8_t { k_3V3, k_Gnd, k_5V, k_Sda, k_12V };

// A part with pads at `pins` (lib positions in mm, nets, pin names), at (x, y) turned `angle` degrees.
struct PinSpec
{
    double x;
    double y;
    Net net;
    std::string name;
};

void AddPart(model::BoardBuilder& builder, const std::string& refdes, const std::string& value,
             const std::string& sheet, const std::vector<PinSpec>& pins, const model::Point at,
             const double angle)
{
    model::PartInput part;
    part.id = refdes;
    part.refdes = refdes;
    part.value = value;
    part.sheet = sheet;
    part.pose = {at, angle, 1.0, 1.0};
    part.courtyard = model::Box{Mm(-4, -4), Mm(4, 4)};
    const model::PartIndex index = builder.AddPart(part);
    int number = 1;
    for (const PinSpec& pin : pins) {
        model::PadInput pad{index, Mm(pin.x, pin.y), model::NetIndex{pin.net}, std::nullopt};
        pad.pinName = pin.name;
        pad.pinType = "passive";
        pad.number = std::to_string(number++);
        static_cast<void>(builder.AddPad(pad));
    }
}

// U1 on /MCU/: pin 1 VDD (-3, -1), 2 GND (-3, 1), 3 SDA, 4 VDD (3, -1), 5 GND (3, 1). U2 on the root sheet
// with +3V3, GND and +5V. C1-C3 100nF on +3V3/GND on /MCU/; C4 22uF (bulk); C5 on +12V/GND (no IC has +12V);
// C6 between SDA and GND (not decoupling). `shift` moves and turns everything (the pairs must not change).
model::Board DecouplingBoard(const double shift)
{
    model::BoardBuilder builder({"+3V3", "GND", "+5V", "SDA", "+12V"});
    const auto at = [shift](const double x, const double y) { return Mm(x + shift, y - shift); };
    AddPart(builder, "U1", "MCU", "/MCU/",
            {{-3, -1, k_3V3, "VDD"},
             {-3, 1, k_Gnd, "GND"},
             {0, 0, k_Sda, "SDA"},
             {3, -1, k_3V3, "VDD"},
             {3, 1, k_Gnd, "GND"}},
            at(20, 20), shift * 10);
    AddPart(builder, "U2", "LDO", "/", {{-1, 0, k_3V3, "OUT"}, {0, 0, k_Gnd, "GND"}, {1, 0, k_5V, "IN2"}},
            at(40, 20), 0);
    const std::vector<PinSpec> decap{{-0.5, 0, k_3V3, ""}, {0.5, 0, k_Gnd, ""}};
    AddPart(builder, "C1", "100nF", "/MCU/", decap, at(10, 10), 0);
    AddPart(builder, "C2", "0.1uF", "/MCU/", decap, at(12, 10), 90);
    AddPart(builder, "C3", "100n", "/MCU/", decap, at(14, 10), 0);
    AddPart(builder, "C4", "22uF", "/MCU/", decap, at(16, 10), 0);
    AddPart(builder, "C5", "100nF", "/", {{-0.5, 0, k_12V, ""}, {0.5, 0, k_Gnd, ""}}, at(18, 10), 0);
    AddPart(builder, "C6", "10pF", "/", {{-0.5, 0, k_Sda, ""}, {0.5, 0, k_Gnd, ""}}, at(22, 10), 0);
    return builder.Build();
}

std::string PadName(const model::Board& board, const model::PadIndex pad)
{
    const model::Design& design = board.GetDesignConst();
    return design.partNames[board.GetPart(pad).value] + "." + design.padNumbers[pad.value];
}

TEST(DecouplingTest, CapacitorsAreSpreadOverTheICsPowerPinsWithTheNearestGroundPin)
{
    const model::Board board = DecouplingBoard(0.0);
    const analysis::DecouplingResult found = analysis::FindDecoupling(board, analysis::FindNetRoles(board));
    ASSERT_EQ(found.pairs.size(), 3U);
    // C1 → U1 pin 1 (the 1st VDD), C2 → pin 4, C3 → pin 1 again; each with the GND pin beside it.
    const std::vector<std::vector<std::string>> expected{
        {"C1.1", "C1.2", "U1.1", "U1.2"}, {"C2.1", "C2.2", "U1.4", "U1.5"}, {"C3.1", "C3.2", "U1.1", "U1.2"}};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const analysis::DecouplingPair& pair = found.pairs[i];
        EXPECT_EQ((std::vector<std::string>{PadName(board, pair.capPower), PadName(board, pair.capGround),
                                            PadName(board, pair.icPower), PadName(board, pair.icGround)}),
                  expected[i])
            << i;
    }
    EXPECT_EQ(
        found.pairs[1].reason,
        "C2 (0.1uF) on +3V3 and GND: 2nd of 3 capacitors over 2 +3V3 pins of U1 (on its sheet), so U1's "
        "pin 4 (VDD); a guess: 2 pins could take it; ground pin 5 (GND) is U1's nearest to it");
    EXPECT_TRUE(found.pairs[1].isGuess); // no board as opened: the spread had two pins to choose from
    ASSERT_EQ(found.unpaired.size(), 2U);
    EXPECT_EQ(board.GetDesignConst().partRefdes[found.unpaired[0].cap.value], "C4");
    EXPECT_TRUE(found.unpaired[0].isBulk);
    EXPECT_EQ(board.GetDesignConst().partRefdes[found.unpaired[1].cap.value], "C5");
    EXPECT_FALSE(found.unpaired[1].isBulk);
    EXPECT_EQ(found.unpaired[1].reason, "no IC (refdes U or IC) has pins on both +12V and GND");
}

TEST(DecouplingTest, ThePairsNeverDependOnWherePartsStand)
{
    const model::Board here = DecouplingBoard(0.0);
    const model::Board there = DecouplingBoard(7.5); // moved, U1 turned 75°
    const analysis::DecouplingResult a = analysis::FindDecoupling(here, analysis::FindNetRoles(here));
    const analysis::DecouplingResult b = analysis::FindDecoupling(there, analysis::FindNetRoles(there));
    EXPECT_EQ(a.pairs, b.pairs);
    EXPECT_EQ(a.unpaired, b.unpaired);
}

// Two ICs on one sheet share +3V3 and GND: U1 at x 10, U2 at x 40 (mm), on a 60 x 30 mm board. C1 sits at
// `c1x`, C2 at x 38 (beside U2); `isOff` puts C1 left of the board.
model::Board TwoIcBoard(const double c1x, const bool isOff)
{
    model::BoardBuilder builder({"+3V3", "GND", "+5V", "SDA", "+12V"});
    builder.SetOutlineBox(model::Box{Mm(0, 0), Mm(60, 30)});
    const std::vector<PinSpec> ic{{-2, -1, k_3V3, "VDD"}, {-2, 1, k_Gnd, "GND"}, {2, 0, k_Sda, "SDA"}};
    AddPart(builder, "U1", "MCU", "/", ic, Mm(10, 15), 0);
    AddPart(builder, "U2", "MCU", "/", ic, Mm(40, 15), 0);
    const std::vector<PinSpec> decap{{-0.5, 0, k_3V3, ""}, {0.5, 0, k_Gnd, ""}};
    AddPart(builder, "C1", "100nF", "/", decap, isOff ? Mm(-20, 15) : Mm(c1x, 20), 0);
    AddPart(builder, "C2", "100nF", "/", decap, Mm(38, 20), 0);
    return builder.Build();
}

TEST(DecouplingTest, WithTheBoardAsOpenedACapacitorGoesToTheICItSitsBeside)
{
    const model::Board opened = TwoIcBoard(12, false); // C1 beside U1, C2 beside U2
    const std::vector<analysis::NetRoleInfo> roles = analysis::FindNetRoles(opened);
    const analysis::DecouplingResult byLayout = analysis::FindDecoupling(opened, roles, &opened);
    ASSERT_EQ(byLayout.pairs.size(), 2U);
    EXPECT_EQ(PadName(opened, byLayout.pairs[0].icPower), "U1.1");
    EXPECT_EQ(PadName(opened, byLayout.pairs[1].icPower), "U2.1");
    EXPECT_FALSE(byLayout.pairs[0].isGuess);
    EXPECT_EQ(
        byLayout.pairs[1].reason,
        "C2 (100nF) on +3V3 and GND: U2's pin 1 (VDD) is the nearest +3V3 supply pin to it on the board as "
        "opened (6.0 mm; of 2 ICs with pins on both on its sheet); ground pin 2 (GND) is U2's nearest to it");
    // Wherever the parts go now, the board as opened decides.
    const model::Board moved = TwoIcBoard(41, false);
    EXPECT_EQ(analysis::FindDecoupling(moved, roles, &opened).pairs, byLayout.pairs);
    // Without it (or for a capacitor not on the board as opened), the spread in refdes and pin order: a
    // guess.
    const analysis::DecouplingResult spread = analysis::FindDecoupling(opened, roles);
    EXPECT_EQ(PadName(opened, spread.pairs[0].icPower), "U1.1");
    EXPECT_EQ(PadName(opened, spread.pairs[1].icPower), "U2.1");
    EXPECT_TRUE(spread.pairs[0].isGuess);
    const model::Board unplaced = TwoIcBoard(0, true);
    const analysis::DecouplingResult offBoard = analysis::FindDecoupling(unplaced, roles, &unplaced);
    EXPECT_TRUE(offBoard.pairs[0].isGuess);  // C1, off the board as opened: spread over both ICs' VDD pins
    EXPECT_FALSE(offBoard.pairs[1].isGuess); // C2: beside U2
}

// U1 alone with two VDD pins (1 at -3, -1 and 4 at 3, -1), its GND pin 5 at (3, 1), a strap pin WP tied to
// GND at (-3, 0.9), and an EN pin on +3V3 at (0, -1); C1 beside pin 4, C2 30 mm away, C3 has a pad with no
// net; CN1 (a connector) and U2 (2 pads) between +3V3 and GND; IC1 (3 pads) is an IC.
model::Board OneIcBoard()
{
    model::BoardBuilder builder({"+3V3", "GND", "+5V", "SDA", "+12V"});
    builder.SetOutlineBox(model::Box{Mm(0, 0), Mm(80, 40)});
    AddPart(builder, "U1", "MCU", "/",
            {{-3, -1, k_3V3, "VDD"},
             {-3, 0.9, k_Gnd, "WP"},
             {0, -1, k_3V3, "EN"},
             {3, -1, k_3V3, "VDD"},
             {3, 1, k_Gnd, "GND"}},
            Mm(20, 20), 0);
    const std::vector<PinSpec> decap{{-0.5, 0, k_3V3, ""}, {0.5, 0, k_Gnd, ""}};
    AddPart(builder, "C1", "100nF", "/", decap, Mm(23.5, 17), 0); // its +3V3 pad beside U1's pin 4
    AddPart(builder, "C2", "CAP", "/", decap, Mm(52, 19), 0);     // far, and a value that says nothing
    AddPart(builder, "C3", "100nF", "/", {{-0.5, 0, k_3V3, ""}}, Mm(10, 30), 0);
    AddPart(builder, "CN1", "100nF", "/", decap, Mm(10, 35), 0);
    AddPart(builder, "U2", "TVS", "/", decap, Mm(30, 35), 0);
    AddPart(builder, "IC1", "LDO", "/", {{0, 0, k_5V, "IN"}, {1, 0, k_Gnd, "GND"}, {2, 0, k_12V, "OUT"}},
            Mm(60, 35), 0);
    return builder.Build();
}

TEST(DecouplingTest, OneICTheNearestSupplyPinTheRealGroundPinAndFarGuesses)
{
    const model::Board board = OneIcBoard();
    const analysis::DecouplingResult found =
        analysis::FindDecoupling(board, analysis::FindNetRoles(board), &board);
    ASSERT_EQ(found.pairs.size(), 2U); // C3 (a pad with no net), CN1 and U2 are no decoupling capacitors
    const analysis::DecouplingPair& c1 = found.pairs[0];
    EXPECT_EQ(PadName(board, c1.icPower), "U1.4");  // the VDD pin beside it, not pin 1 (the spread's first)
    EXPECT_EQ(PadName(board, c1.icGround), "U1.5"); // GND, not the WP strap even where it is nearer
    EXPECT_FALSE(c1.isGuess);
    const analysis::DecouplingPair& c2 = found.pairs[1];
    EXPECT_EQ(PadName(board, c2.icPower), "U1.4"); // never the EN pin
    EXPECT_TRUE(c2.isGuess);                       // 28 mm away on the board as opened
    EXPECT_NE(c2.reason.find("C2 (CAP, value not read) on +3V3 and GND"), std::string::npos) << c2.reason;
    EXPECT_NE(c2.reason.find("far for a decoupling capacitor (over 10 mm), so a guess"), std::string::npos);
    EXPECT_TRUE(found.unpaired.empty()); // IC1 has no +3V3 pin, but no capacitor needs it
    // Without the board as opened: pin 1 first, and the ground pin nearest it is still GND (pin 5), not WP.
    const analysis::DecouplingResult spread = analysis::FindDecoupling(board, analysis::FindNetRoles(board));
    EXPECT_EQ(PadName(board, spread.pairs[0].icPower), "U1.1");
    EXPECT_EQ(PadName(board, spread.pairs[0].icGround), "U1.5");
}

} // namespace
