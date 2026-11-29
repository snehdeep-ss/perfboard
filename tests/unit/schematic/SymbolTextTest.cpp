// schematic SymbolText (M8b-T5): a real symbol from a KiCad demo read into the right pins; units and body
// styles; a power symbol; every way a text is not one symbol.

#include "perfboard/schematic/SymbolText.hpp"

#include "PlannerTestSupport.hpp"

#include <fstream>
#include <gtest/gtest.h>
#include <sstream>
#include <string>
#include <vector>

namespace {

using perfboard::schematic::Pin;
using perfboard::schematic::PinType;
using perfboard::schematic::ReadSymbolText;
using perfboard::schematic::SymbolInfo;
using perfboard::schematic::test_support::SymbolText;

std::string ReadData(const std::string& name)
{
    const std::ifstream file(std::string(PERFBOARD_SCHEMATIC_DATA_DIR) + "/" + name, std::ios::binary);
    EXPECT_TRUE(file.good()) << name;
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

SymbolInfo Read(const std::string& text)
{
    auto read = ReadSymbolText(text);
    EXPECT_TRUE(std::holds_alternative<SymbolInfo>(read))
        << (std::holds_alternative<std::string>(read) ? std::get<std::string>(read) : "");
    return std::holds_alternative<SymbolInfo>(read) ? std::get<SymbolInfo>(read) : SymbolInfo{};
}

std::string ProblemOf(const std::string& text)
{
    auto read = ReadSymbolText(text);
    return std::holds_alternative<std::string>(read) ? std::get<std::string>(read) : "";
}

// The ECC83 double triode of KiCad's demo ecc83/ecc83-pp.kicad_sch (its lib_symbols, "ecc83-pp:ECC83"),
// counted by hand from the file: unit 1 (sub-symbol ECC83_1_1): pins 7 G input, 8 K passive, 6 A passive;
// unit 2 (ECC83_2_1): 2 G input, 3 K passive, 1 A passive; unit 3, the heater (ECC83_3_1): 4 F1, 9 F2, 5 F1,
// all input. Nine pins; ECC83_0_1, ECC83_1_0 and ECC83_2_0 hold graphics only.
TEST(SymbolTextTest, ReadsTheEcc83OfKicadsDemo)
{
    const SymbolInfo symbol = Read(ReadData("ecc83_symbol_ECC83.kicad_sym"));
    EXPECT_EQ(symbol.name, "ecc83-pp:ECC83");
    EXPECT_FALSE(symbol.isPower);
    EXPECT_EQ(symbol.pins, (std::vector<Pin>{{"7", "G", PinType::k_Input},
                                             {"8", "K", PinType::k_Passive},
                                             {"6", "A", PinType::k_Passive},
                                             {"2", "G", PinType::k_Input},
                                             {"3", "K", PinType::k_Passive},
                                             {"1", "A", PinType::k_Passive},
                                             {"4", "F1", PinType::k_Input},
                                             {"9", "F2", PinType::k_Input},
                                             {"5", "F1", PinType::k_Input}}));
    EXPECT_EQ(symbol.value, "ECC83");
    EXPECT_EQ(symbol.footprint, "VALVE-NOVAL_P");
    EXPECT_EQ(symbol.datasheet, "");
}

// The same ECC83's pin ends, by hand from the file (each pin's (at x y angle) and (length)), turned into the
// page's axes (y down): a pin's at IS its connection end, and the wire leaves it against the angle (0: the
// body runs right, the wire goes left; 90: the body runs up, the wire goes down; 270: the other way).
TEST(SymbolTextTest, Ecc83PinEndsByHand)
{
    const SymbolInfo symbol = Read(ReadData("ecc83_symbol_ECC83.kicad_sym"));
    using perfboard::schematic::Direction;
    using perfboard::schematic::PinEnd;
    using perfboard::schematic::PointNm;
    EXPECT_EQ(
        symbol.pinEnds,
        (std::vector<PinEnd>{{"7", 1, PointNm{-7'620'000, 0}, Direction::k_Left, 2'540'000, false},
                             {"8", 1, PointNm{-2'540'000, 10'160'000}, Direction::k_Down, 2'540'000, false},
                             {"6", 1, PointNm{0, -10'160'000}, Direction::k_Up, 2'540'000, false},
                             {"2", 2, PointNm{-7'620'000, 0}, Direction::k_Left, 2'540'000, false},
                             {"3", 2, PointNm{-2'540'000, 10'160'000}, Direction::k_Down, 2'540'000, false},
                             {"1", 2, PointNm{0, -10'160'000}, Direction::k_Up, 2'540'000, false},
                             {"4", 3, PointNm{-2'540'000, 11'430'000}, Direction::k_Down, 5'080'000, false},
                             {"9", 3, PointNm{0, 11'430'000}, Direction::k_Down, 5'080'000, false},
                             {"5", 3, PointNm{2'540'000, 11'430'000}, Direction::k_Down, 5'080'000, false}}));
    // Pin 8's body runs from its end up to y 7.62 mm (page), towards the symbol.
    EXPECT_EQ(symbol.pinEnds[1].RootNm(), (PointNm{-2'540'000, 7'620'000}));
    // The GND power symbol: its one pin at the origin, length 0, hidden.
    const SymbolInfo ground = Read(ReadData("ecc83_symbol_GND.kicad_sym"));
    EXPECT_EQ(ground.pinEnds, (std::vector<PinEnd>{{"1", 1, PointNm{0, 0}, Direction::k_Up, 0, true}}));
}

// Decimal mm into exact nm, from the text (never through a double).
TEST(SymbolTextTest, ParseMmAsNm)
{
    using perfboard::schematic::ParseMmAsNm;
    EXPECT_EQ(ParseMmAsNm("7.62"), 7'620'000);
    EXPECT_EQ(ParseMmAsNm("-7.62"), -7'620'000);
    EXPECT_EQ(ParseMmAsNm("+1.27"), 1'270'000);
    EXPECT_EQ(ParseMmAsNm("0"), 0);
    EXPECT_EQ(ParseMmAsNm("2.5400"), 2'540'000);
    EXPECT_EQ(ParseMmAsNm(".5"), 500'000);
    EXPECT_EQ(ParseMmAsNm("5."), 5'000'000);
    EXPECT_EQ(ParseMmAsNm("0.000001"), 1);
    EXPECT_EQ(ParseMmAsNm("999999999.999999"), 999'999'999'999'999);
    EXPECT_EQ(ParseMmAsNm("2.54000000"), 2'540'000); // zeros past the sixth decimal change nothing
    for (const char* bad :
         {"", "-", ".", "1e3", "1.0000001", "1,27", "1234567890", "1.2.3", " 1", "1 ", "--1", "x"}) {
        EXPECT_FALSE(ParseMmAsNm(bad).has_value()) << bad;
    }
}

// A pin whose (at) or (length) does not read is refused with the line; a pin with neither is at 0 0, angle 0.
TEST(SymbolTextTest, PinGeometryThatDoesNotRead)
{
    const auto pin = [](const std::string& item) {
        return "(symbol \"L:X\"\n  (symbol \"X_1_1\" (pin passive line " + item + " (number \"1\")))\n)";
    };
    EXPECT_NE(ProblemOf(pin("(at 0 0 45)")).find(R"(a pin's angle is "45")"), std::string::npos);
    EXPECT_NE(ProblemOf(pin("(at 1e3 0 0)")).find("line 2: a pin's (at x y angle)"), std::string::npos);
    EXPECT_NE(ProblemOf(pin("(at 0)")).find("a pin's (at x y angle)"), std::string::npos);
    EXPECT_NE(ProblemOf(pin("(length 2,54)")).find("a pin's (length)"), std::string::npos);
    const SymbolInfo bare = Read(pin(""));
    ASSERT_EQ(bare.pinEnds.size(), 1U);
    EXPECT_EQ(bare.pinEnds[0].endNm, (perfboard::schematic::PointNm{0, 0}));
    EXPECT_EQ(bare.pinEnds[0].outward, perfboard::schematic::Direction::k_Left);
    EXPECT_EQ(bare.pinEnds[0].lengthNm, 0);
    EXPECT_FALSE(bare.pinEnds[0].isHidden);
    // Hidden: (hide yes), or the bare `hide` of older files; (hide no) is shown.
    EXPECT_TRUE(Read(pin("(hide yes)")).pinEnds.at(0).isHidden);
    EXPECT_TRUE(Read(pin("hide")).pinEnds.at(0).isHidden);
    EXPECT_FALSE(Read(pin("(hide no)")).pinEnds.at(0).isHidden);
}

// "ecc83-pp:GND" of the same file: (power), one power_in pin "1".
TEST(SymbolTextTest, ReadsThePowerSymbolOfKicadsDemo)
{
    const SymbolInfo symbol = Read(ReadData("ecc83_symbol_GND.kicad_sym"));
    EXPECT_EQ(symbol.name, "ecc83-pp:GND");
    EXPECT_TRUE(symbol.isPower);
    EXPECT_EQ(symbol.pins, (std::vector<Pin>{{"1", "GND", PinType::k_PowerIn}}));
}

TEST(SymbolTextTest, ReadsTheFirstBodyStyleOnlyAndWhatAllUnitsShare)
{
    const std::string text = "(symbol \"Logic:Inv\"\n"
                             "  (symbol \"Inv_0_1\" (pin power_in line (name \"VCC\") (number \"14\")))\n"
                             "  (symbol \"Inv_1_1\" (pin input line (name \"A\") (number \"1\")))\n"
                             "  (symbol \"Inv_1_2\" (pin input inverted (name \"A\") (number \"1\")))\n"
                             "  (symbol \"Inv_2_0\" (pin output line (name \"Y\") (number \"2\")))\n"
                             "  (symbol \"Inv_2_2\" (pin output line (name \"Y\") (number \"2\")))\n"
                             "  (pin unconnected line (number \"7\"))\n"
                             ")";
    EXPECT_EQ(Read(text).pins, (std::vector<Pin>{{"14", "VCC", PinType::k_PowerIn},
                                                 {"1", "A", PinType::k_Input},
                                                 {"2", "Y", PinType::k_Output},
                                                 {"7", "", PinType::k_NoConnect}}));
}

TEST(SymbolTextTest, KeepsRepeatedPinNumbersForThePlannerToRefuse)
{
    EXPECT_EQ(Read(SymbolText("Device:R", {{"1", "passive"}, {"1", "passive"}})).pins.size(), 2U);
}

TEST(SymbolTextTest, EveryWayATextIsNotOneSymbol)
{
    EXPECT_NE(ProblemOf("(symbol \"Device:R\""), "");                       // not an s-expression: unclosed
    EXPECT_NE(ProblemOf("(kicad_symbol_lib (symbol \"R\"))"), "");          // a library, not a symbol
    EXPECT_NE(ProblemOf("(symbol (pin passive line (number \"1\")))"), ""); // no name
    EXPECT_NE(ProblemOf("(symbol \"Device:R\" (extends \"R_Base\"))"), "");
    EXPECT_NE(ProblemOf("(symbol \"Device:R\" (symbol \"C_1_1\"))"), ""); // a sub-symbol of another name
    EXPECT_NE(ProblemOf("(symbol \"Device:R\" (symbol \"R_1\"))"), "");   // no body style
    EXPECT_NE(ProblemOf("(symbol \"Device:R\" (symbol \"R_a_1\"))"), ""); // a unit that is not a number
    EXPECT_NE(ProblemOf("(symbol \"Device:R\" (pin sideways line (number \"1\")))"), "");
    EXPECT_NE(ProblemOf("(symbol \"Device:R\" (pin passive line (name \"A\")))"), ""); // no number
    EXPECT_NE(ProblemOf("(symbol \"Device:R\" (pin passive line (number \"\")))"), "");
    EXPECT_EQ(ProblemOf("(symbol \"Device:R\" (extends \"R_Base\"))"),
              "the symbol extends \"R_Base\": send the full symbol, as a schematic's lib_symbols holds it");
}

} // namespace
