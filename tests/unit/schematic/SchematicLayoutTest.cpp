// schematic SchematicLayout and SchematicGeometry (M8b-T6; the text form version 2 since M8b2-T6a-1): the
// grid and directions, the layout's text form (written, read back, equal; every way a text does not read),
// and a real symbol from KiCad's demo drawn whole (step by step since M8b2-T7, which replaced part 1's plain
// drawing and its checks).

#include "perfboard/schematic/SchematicLayout.hpp"

#include "DrawingTestSupport.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicGeometry.hpp"
#include "perfboard/schematic/TidyLayout.hpp"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::AddFromLibrary;
using test_support::AtMm;
using test_support::DrawSession;
using test_support::Op;
using test_support::P;

SchematicLayout ReadBack(const std::string& text)
{
    auto read = ReadLayoutText(text);
    EXPECT_TRUE(std::holds_alternative<SchematicLayout>(read))
        << (std::holds_alternative<std::string>(read) ? std::get<std::string>(read) : "");
    return std::holds_alternative<SchematicLayout>(read) ? std::get<SchematicLayout>(read)
                                                         : SchematicLayout{};
}

std::string ProblemOf(const std::string& text)
{
    auto read = ReadLayoutText(text);
    return std::holds_alternative<std::string>(read) ? std::get<std::string>(read) : "";
}

TEST(SchematicLayoutTest, GridAndDirections)
{
    EXPECT_EQ(RoundDownToGrid(1'270'000), 1'270'000);
    EXPECT_EQ(RoundDownToGrid(1'269'999), 0);
    EXPECT_EQ(RoundDownToGrid(-1), -1'270'000);
    EXPECT_EQ(RoundUpToGrid(1), 1'270'000);
    EXPECT_EQ(RoundUpToGrid(-1'269'999), 0);
    EXPECT_EQ(RoundUpToGrid(-2'540'000), -2'540'000);
    EXPECT_TRUE(IsOnGrid(PointNm{-3'810'000, 0}));
    EXPECT_FALSE(IsOnGrid(PointNm{635'000, 0}));
    EXPECT_EQ(Step(PointNm{0, 0}, Direction::k_Up, 5), (PointNm{0, -5}));
    EXPECT_EQ(Step(PointNm{0, 0}, Direction::k_Left, 5), (PointNm{-5, 0}));
    EXPECT_EQ(QuarterTurns(Direction::k_Down, Direction::k_Right), 1);
    EXPECT_EQ(QuarterTurns(Direction::k_Right, Direction::k_Down), 3);
    for (const Direction direction :
         {Direction::k_Right, Direction::k_Up, Direction::k_Left, Direction::k_Down}) {
        EXPECT_EQ(ParseDirection(ToString(direction)), direction);
    }
    EXPECT_FALSE(ParseDirection("north"));
}

// The angles kicad_sch gives: a label by its body's way; a power symbol (by its net's shape: ground and a
// negative rail point down unturned, a positive rail up) and a PWR_FLAG (body up unturned) by their quarter
// turns counter-clockwise; a part's turn is its own.
TEST(SchematicLayoutTest, KicadAngles)
{
    DrawnItem item;
    item.kind = DrawnKind::k_GlobalLabel;
    item.text = "GND";
    std::vector<std::int32_t> label;
    std::vector<std::int32_t> power;
    std::vector<std::int32_t> flag;
    for (const Direction direction :
         {Direction::k_Right, Direction::k_Up, Direction::k_Left, Direction::k_Down}) {
        item.direction = direction;
        item.kind = DrawnKind::k_GlobalLabel;
        label.push_back(KicadAngleDdeg(item));
        item.kind = DrawnKind::k_PowerSymbol;
        power.push_back(KicadAngleDdeg(item));
        item.kind = DrawnKind::k_PwrFlag;
        flag.push_back(KicadAngleDdeg(item));
    }
    EXPECT_EQ(label, (std::vector<std::int32_t>{0, 900, 1800, 2700}));
    // The item's net is "GND" (ground: its body points down unturned); a positive rail's points up (B526).
    EXPECT_EQ(power, (std::vector<std::int32_t>{900, 1800, 2700, 0}));
    item.kind = DrawnKind::k_PowerSymbol;
    item.text = "+3V3";
    item.direction = Direction::k_Up;
    EXPECT_EQ(KicadAngleDdeg(item), 0);
    item.direction = Direction::k_Left;
    EXPECT_EQ(KicadAngleDdeg(item), 900);
    item.text = "-5V";
    item.direction = Direction::k_Down;
    EXPECT_EQ(KicadAngleDdeg(item), 0);
    item.text = "GND";
    item.kind = DrawnKind::k_LocalLabel;
    EXPECT_EQ(KicadAngleDdeg(item), 2700);
    EXPECT_EQ(flag, (std::vector<std::int32_t>{2700, 0, 900, 1800}));
    item.kind = DrawnKind::k_Symbol;
    EXPECT_EQ(KicadAngleDdeg(item), 0);
}

// A drawn layout written as text and read back is equal, and writing it again gives the same bytes; names
// with quotes, backslashes, spaces, control bytes and UTF-8 survive.
TEST(SchematicLayoutTest, TextRoundTrip)
{
    DrawSession session;
    ASSERT_FALSE(
        session
            .Apply({AddFromLibrary("u", "U", "Regulator:LDO"), AddFromLibrary("j", "J", "Connector:Conn2"),
                    Op("s", AddSheet{R"(odd "sheet" \ name)", ""}),
                    AddFromLibrary("r", "R", "Device:R", {}, R"(odd "sheet" \ name)"),
                    Op("v", Connect{{P("@u", "1"), P("@j", "1")}, "VIN µ"}),
                    Op("g", Connect{{P("@u", "2"), P("@j", "2"), P("@r", "2")}, "GND"}),
                    Op("o", Connect{{P("@u", "3")}, "+5V"}), Op("nc", MarkNoConnect{P("@r", "1")})})
            .refusal);
    const SchematicLayout& layout = session.GetLayoutConst();
    const std::string text = ToLayoutText(layout);
    EXPECT_TRUE(
        text.starts_with("perfboard-schematic-layout 2\nnext_power 7\nnext_flag 3\npart \"J1\" \"\" "))
        << text;
    EXPECT_NE(text.find(R"(sheet "odd \"sheet\" \\ name" )"), std::string::npos) << text;
    EXPECT_EQ(ReadBack(text), layout);
    EXPECT_EQ(ToLayoutText(ReadBack(text)), text);

    SchematicLayout odd;
    odd.items.push_back(DrawnItem{DrawnKind::k_GlobalLabel, "a\tb", "R1", "1", 0, "line\nbreak\x7f", "",
                                  PointNm{-1, 2}, PointNm{}, Direction::k_Down, SymbolTurn{3, true}});
    const std::string oddText = ToLayoutText(odd);
    EXPECT_NE(oddText.find(R"("a\x09b")"), std::string::npos) << oddText;
    EXPECT_NE(oddText.find(R"("line\x0abreak\x7f")"), std::string::npos) << oddText;
    EXPECT_EQ(ReadBack(oddText), odd);
}

TEST(SchematicLayoutTest, TextThatDoesNotRead)
{
    const std::string top = "perfboard-schematic-layout 2\n";
    const std::string head = top + "next_power 5\nnext_flag 5\n"; // records start on line 4
    EXPECT_EQ(ProblemOf(""), R"(the text is empty: it must start "perfboard-schematic-layout 2")");
    // Part 1's version is refused by its first line (layout text version 2, M8b2-T6a-1).
    EXPECT_EQ(ProblemOf("perfboard-schematic-layout 1\n"), R"(line 1: not "perfboard-schematic-layout 2")");
    EXPECT_EQ(ProblemOf(top + "next_power 0\n"), "line 2: next_power needs one whole number of 1 or more");
    const std::string partWords =
        "line 4: part needs a reference, a sheet, an origin (two integers) and a turn (0 to 3, and 0 or 1)";
    EXPECT_EQ(ProblemOf(head + "part \"R1\" \"\" 0 0 2\n"), partWords);
    EXPECT_EQ(ProblemOf(head + "part \"R1\" \"\" 0 0 4 0\n"), partWords);
    EXPECT_EQ(ProblemOf(head + "part \"R1\" \"\" 0 0 1 2\n"), partWords);
    EXPECT_EQ(ProblemOf(head + "part \"R1\" \"\" 0 x 1 0\n"), partWords);
    EXPECT_EQ(ProblemOf(head + "sheet \"s\" 0 0 3\n"), "line 4: sheet needs a name and four integers");
    EXPECT_EQ(ProblemOf(head + "item wire \"\" \"R1\" \"1\" 0 \"A\" \"\" 0 0 0 0 up 0\n"),
              "line 4: an item has 14 words, not 15");
    EXPECT_EQ(ProblemOf(head + "item bus \"\" \"R1\" \"1\" 0 \"A\" \"\" 0 0 0 0 up 0 0\n"),
              R"(line 4: an unknown item kind "bus")");
    EXPECT_EQ(ProblemOf(head + "item wire \"\" \"R1\" \"1\" 0 \"A\" \"\" 0 0 0 0 north 0 0\n"),
              R"(line 4: an unknown direction "north")");
    EXPECT_EQ(ProblemOf(head + "item wire \"\" \"R1\" \"1\" 0 \"A\" \"\" 0 0.5 0 0 up 0 0\n"),
              "line 4: an item's unit and positions must be integers");
    EXPECT_EQ(ProblemOf(head + "item wire \"\" \"R1\" \"1\" 0 \"A\" \"\" 0 0 0 0 up 4 0\n"),
              "line 4: an item's turn must be 0 to 3 quarter turns and 0 or 1 for a mirror");
    EXPECT_EQ(ProblemOf(head + "net_name \"R1\" \"1\" \"N$1\"\n"), R"(line 4: an unknown record "net_name")");
    EXPECT_EQ(ProblemOf(head + "wire\n"), R"(line 4: an unknown record "wire")");
    EXPECT_EQ(ProblemOf(head + "part \"R1\n"), "line 4: a quoted word is not closed");
    EXPECT_EQ(ProblemOf(head + "part \"R\\q\"\n"), "line 4: an unknown escape in a quoted word");
    EXPECT_EQ(ProblemOf(head + "part \"R\\xZZ\"\n"), "line 4: a \\x escape needs two lower-case hex digits");
    EXPECT_EQ(ProblemOf(head + "part  \"R1\"\n"), "line 4: an empty word");
    EXPECT_EQ(ProblemOf(head + "part \"R1\"x\n"),
              "line 4: a quoted word must be followed by a space or the line's end");
    EXPECT_EQ(ProblemOf(top + "\n"), "line 2: an empty line");
    EXPECT_EQ(ProblemOf(top + "next_flag 3"), "line 2: the text must end with a newline");
}

// Should-fix 7 of T6's review: what a canonical layout cannot hold is refused, with its line.
TEST(SchematicLayoutTest, TextOutOfOrderOrInconsistent)
{
    const std::string top = "perfboard-schematic-layout 2\n";
    const std::string head = top + "next_power 5\nnext_flag 5\n";
    const std::string partR1 = "part \"R1\" \"\" 0 0 0 0\n";
    const std::string partR2 = "part \"R2\" \"\" 2540000 0 1 1\n";
    const std::string wire = "item wire \"\" \"R1\" \"1\" 0 \"A\" \"\" 0 0 0 0 up 0 0\n";
    // The counters: missing, repeated, out of their place.
    EXPECT_EQ(ProblemOf(top), "line 2: the text ends before next_power and next_flag");
    EXPECT_EQ(ProblemOf(top + "next_power 1\n"), "line 3: the text ends before next_power and next_flag");
    EXPECT_EQ(ProblemOf(top + "next_flag 1\n"),
              "line 2: next_power must be here (lines 2 and 3 are next_power, next_flag, once each)");
    EXPECT_EQ(ProblemOf(top + "next_power 1\nnext_power 1\n"),
              "line 3: next_flag must be here (lines 2 and 3 are next_power, next_flag, once each)");
    EXPECT_EQ(ProblemOf(head + "next_flag 6\n"), R"(line 4: an unknown record "next_flag")");
    // Repeated and out of order.
    EXPECT_EQ(ProblemOf(head + partR1 + partR1),
              "line 5: a part repeated or out of its order (each list is sorted by its name or key)");
    EXPECT_EQ(ProblemOf(head + partR2 + partR1),
              "line 5: a part repeated or out of its order (each list is sorted by its name or key)");
    EXPECT_EQ(ProblemOf(head + wire + wire),
              "line 5: a item repeated or out of its order (each list is sorted by its name or key)");
    EXPECT_EQ(ProblemOf(head + wire + partR1),
              "line 5: a part after a item (the order is part, sheet, item)");
    EXPECT_EQ(ProblemOf(head + "sheet \"s\" 0 0 3 2\nsheet \"s\" 3 0 3 2\n"),
              "line 5: a sheet repeated or out of its order (each list is sorted by its name or key)");
    // A number at or above its counter.
    EXPECT_EQ(ProblemOf(head + "item power_symbol \"\" \"R1\" \"1\" 0 \"GND\" \"#PWR05\" 0 0 0 0 up 0 0\n"),
              R"(line 4: "#PWR05" is at or above next_power 5)");
    EXPECT_EQ(ProblemOf(head + "item pwr_flag \"\" \"R1\" \"1\" 0 \"\" \"#FLG07\" 0 0 0 0 up 0 0\n"),
              R"(line 4: "#FLG07" is at or above next_flag 5)");
    EXPECT_EQ(ProblemOf(head + "item power_symbol \"\" \"R1\" \"1\" 0 \"GND\" \"#PWR04\" 0 0 0 0 up 0 0\n"),
              "");
    // A reference given twice.
    EXPECT_EQ(ProblemOf(head + "item power_symbol \"\" \"R1\" \"1\" 0 \"GND\" \"#PWR01\" 0 0 0 0 up 0 0\n" +
                        "item power_symbol \"\" \"R2\" \"1\" 0 \"GND\" \"#PWR01\" 0 0 0 0 up 0 0\n"),
              R"(line 5: "#PWR01" is given twice)");
    EXPECT_EQ(ProblemOf(head + "item pwr_flag \"\" \"R1\" \"1\" 0 \"\" \"#FLG01\" 0 0 0 0 up 0 0\n" +
                        "item pwr_flag \"\" \"R2\" \"1\" 0 \"\" \"#FLG01\" 0 0 0 0 up 0 0\n"),
              R"(line 5: "#FLG01" is given twice)");
    // Only the writer's own form: no needless escape, no leading zero or plus sign.
    const std::string notWritten =
        "line 4: not in the written form (escape only what must be, numbers with no "
        "leading zero or plus sign)";
    EXPECT_EQ(ProblemOf(head + "part \"\\x41\" \"\" 0 0 0 0\n"), notWritten);
    EXPECT_EQ(ProblemOf(head + "part \"A\" \"\" 007 0 0 0\n"), notWritten);
    EXPECT_EQ(ProblemOf(head + "part \"A\" \"\" -1270000 0 3 1\n"), "");
    EXPECT_EQ(ProblemOf(top + "next_power 05\nnext_flag 5\n"),
              "line 2: not in the written form (escape only what must be, numbers with no leading zero or "
              "plus sign)");
}

// KiCad's own ECC83 (3 units, 9 pins, counted by hand in SymbolTextTest) drawn whole, step by step (M8b2-T7):
// one symbol a unit, every point on the grid, one local label a pin on a net of its own (each net has one
// pin: no wire joins two), and the drawing legal by the readable drawing's checks.
TEST(SchematicLayoutTest, DrawsTheEcc83OfKicadsDemo)
{
    const std::ifstream file(std::string(PERFBOARD_SCHEMATIC_DATA_DIR) + "/ecc83_symbol_ECC83.kicad_sym",
                             std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    SchematicPlan plan;
    Part tube;
    tube.refdes = "U1";
    tube.libId = "ecc83-pp:ECC83";
    for (const char* number : {"1", "2", "3", "4", "5", "6", "7", "8", "9"}) {
        tube.pins.push_back(Pin{number, "", PinType::k_Passive});
        plan.designAfter.nets.push_back(Net{std::string("S") + number, {P("U1", number)}});
    }
    plan.designAfter.parts = {tube};
    plan.changes.push_back(SchChange{0, AddSymbol{"U", "ecc83-pp:ECC83", text.str(), "", {}}, "U1"});
    const DrawResult result = DrawTransaction({}, plan, {});
    ASSERT_FALSE(result.refusal) << test_support::RefusalText(result);
    std::map<DrawnKind, int> counts;
    for (const DrawnItem& item : result.layoutAfter.items) {
        ++counts[item.kind];
        EXPECT_TRUE(IsOnGrid(item.aNm) || item.kind == DrawnKind::k_Field || item.kind == DrawnKind::k_Title);
    }
    EXPECT_EQ(counts[DrawnKind::k_Symbol], 3);
    EXPECT_EQ(counts[DrawnKind::k_LocalLabel], 9);
    EXPECT_EQ(counts[DrawnKind::k_Wire], 9); // each label on its stub
    EXPECT_EQ(CheckLayout(result.layoutAfter, plan.designAfter, {{"ecc83-pp:ECC83", text.str()}}, {""}),
              std::vector<DrawingProblem>{});
}

} // namespace
