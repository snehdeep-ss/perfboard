// M8b2-T6b's KiCad-free half (T2.10 of docs/plan/milestones/M8b2-readable-drawing.md): the proof's name rule
// (rule 3, Q97 a: KiCad's "/sheet/" name accepted only on a net drawn with local labels on that page) and the
// layout's own geometry that KiCad's half draws and compares (DrawnGeometry.hpp).

#include "perfboard/schematic/DrawnGeometry.hpp"

#include "TidyTestSupport.hpp"
#include "perfboard/schematic/NetlistCompare.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::EndOf;
using test_support::Of;
using test_support::P;
using test_support::TidyCase;
using test_support::TidyRefusalText;

// Two resistors on SIG and GND, with SIG drawn under KiCad's name `drawnName`.
struct Drawn
{
    Netlist intended;
    Netlist drawn;
};
Drawn TwoResistors(const std::string& drawnName)
{
    Drawn both;
    both.intended.nets = {NetlistNet{"SIG", {P("R1", "1"), P("R2", "1")}},
                          NetlistNet{"GND", {P("R1", "2"), P("R2", "2")}}};
    both.drawn = both.intended;
    both.drawn.nets[0].name = drawnName;
    return both;
}

std::vector<NetlistFindingKind> KindsOf(const NetlistDiff& diff)
{
    std::vector<NetlistFindingKind> kinds;
    kinds.reserve(diff.findings.size());
    for (const NetlistFinding& finding : diff.findings) {
        kinds.push_back(finding.kind);
    }
    return kinds;
}

TEST(DrawnGeometryTest, ALocalLabelNetPassesUnderKicadsSheetNameOnly)
{
    const Drawn sheetName = TwoResistors("/s/SIG");
    EXPECT_TRUE(CompareNetlists(sheetName.intended, sheetName.drawn, {{"SIG", "/s/SIG"}}).IsEqual());
    // A wrong name on a local-label net is still found: another sheet's prefix, or another name.
    const Drawn otherSheet = TwoResistors("/t/SIG");
    EXPECT_EQ(KindsOf(CompareNetlists(otherSheet.intended, otherSheet.drawn, {{"SIG", "/s/SIG"}})),
              std::vector<NetlistFindingKind>{NetlistFindingKind::k_NetNameDiffers});
    const Drawn otherName = TwoResistors("/s/SIGNAL");
    EXPECT_EQ(KindsOf(CompareNetlists(otherName.intended, otherName.drawn, {{"SIG", "/s/SIG"}})),
              std::vector<NetlistFindingKind>{NetlistFindingKind::k_NetNameDiffers});
    // The plain name still passes (a net drawn with global labels too).
    const Drawn plain = TwoResistors("SIG");
    EXPECT_TRUE(CompareNetlists(plain.intended, plain.drawn, {{"SIG", "/s/SIG"}}).IsEqual());
}

TEST(DrawnGeometryTest, KicadsSheetNameIsAcceptedOnNoOtherNet)
{
    // SIG has no local-label name: "/s/SIG" is another name, and the compare strips no prefix by itself.
    const Drawn noRule = TwoResistors("/s/SIG");
    EXPECT_EQ(KindsOf(CompareNetlists(noRule.intended, noRule.drawn)),
              std::vector<NetlistFindingKind>{NetlistFindingKind::k_NetNameDiffers});
    // GND's local name is no pass for SIG.
    EXPECT_EQ(KindsOf(CompareNetlists(noRule.intended, noRule.drawn, {{"GND", "/s/SIG"}})),
              std::vector<NetlistFindingKind>{NetlistFindingKind::k_NetNameDiffers});
}

// A chip with its power pins on +3V3 and GND, and a resistor on two signal nets: local labels, power symbols
// and their Value fields, fields of parts.
TidyCase ChipWithPower()
{
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("R1", "Device:R");
    tidy.Connect("+3V3", {P("U1", "1")});
    tidy.Connect("GND", {P("U1", "8")});
    tidy.Connect("SIG", {P("U1", "2"), P("R1", "1")});
    tidy.Connect("OUT", {P("U1", "6"), P("R1", "2")});
    tidy.Connect("N$1", {P("U1", "3"), P("U1", "4")});
    return tidy;
}

TEST(DrawnGeometryTest, LocalLabelNetNamesNameEachNamedNetDrawnWithALocalLabel)
{
    TidyCase tidy = ChipWithPower();
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    const LocalNetNames names = LocalLabelNetNames(result.layoutAfter, tidy.GetDesignConst());
    for (const DrawnItem& label : Of(result.layoutAfter, DrawnKind::k_LocalLabel)) {
        if (label.text == "N$1") {
            EXPECT_FALSE(names.contains("N$1")); // an engine name: Q99's rule, not this one
            continue;
        }
        ASSERT_TRUE(names.contains(label.text)) << label.text;
        EXPECT_EQ(names.at(label.text), "/s/" + label.text);
    }
    EXPECT_FALSE(names.contains("+3V3")); // drawn with power symbols
    EXPECT_FALSE(names.contains("GND"));
}

TEST(DrawnGeometryTest, AnyNetWithLocalLabelsOnTwoPagesGetsNoName)
{
    SchematicLayout layout;
    DrawnItem label;
    label.kind = DrawnKind::k_LocalLabel;
    label.text = "SIG";
    label.sheet = "s";
    layout.items.push_back(label);
    label.sheet = "t";
    layout.items.push_back(label);
    Design design;
    design.nets = {Net{"SIG", {P("R1", "1"), P("R2", "1")}}};
    EXPECT_TRUE(LocalLabelNetNames(layout, design).empty());
    layout.items.pop_back();
    label.sheet = "";
    layout.items.push_back(label);
    EXPECT_TRUE(LocalLabelNetNames(layout, design).empty());
    layout.items.pop_back();
    EXPECT_EQ(LocalLabelNetNames(layout, design), (LocalNetNames{{"SIG", "/s/SIG"}}));
    layout.items.back().sheet = "";
    EXPECT_EQ(LocalLabelNetNames(layout, design), (LocalNetNames{{"SIG", "/SIG"}}));
}

TEST(DrawnGeometryTest, FieldsRunAlongXAndPowerValuesFindTheirSymbol)
{
    TidyCase tidy = ChipWithPower();
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    std::int32_t powerFields = 0;
    for (const DrawnItem& field : Of(layout, DrawnKind::k_Field)) {
        const DrawnItem* symbol = PowerSymbolOfField(layout, field);
        if (field.pin == "Reference" || field.pin == "Value") {
            EXPECT_EQ(symbol, nullptr) << field.owner << " " << field.pin;
            EXPECT_TRUE(TextRunsAlongX(field)) << field.owner << " " << field.pin;
            continue;
        }
        ASSERT_NE(symbol, nullptr) << field.owner << " " << field.pin;
        EXPECT_EQ(field.pin, (symbol->kind == DrawnKind::k_PwrFlag ? "flag " : "power ") + symbol->pin);
        // Its text runs the way its box is long.
        const std::int64_t width = field.bNm.xNm - field.aNm.xNm;
        const std::int64_t height = field.bNm.yNm - field.aNm.yNm;
        EXPECT_EQ(TextRunsAlongX(field), width > height) << field.owner << " " << field.pin;
        ++powerFields;
    }
    EXPECT_EQ(powerFields, 2);
    // A one-letter text: its box is near square; the way it runs is still told apart.
    DrawnItem one;
    one.kind = DrawnKind::k_Field;
    one.text = "C";
    one.aNm = {0, 0};
    one.bNm = {1'915'800, 2'043'400}; // along x: 1.6933 + 0.2224 long, a row high
    EXPECT_TRUE(TextRunsAlongX(one));
    one.bNm = {2'043'400, 1'915'800};
    EXPECT_FALSE(TextRunsAlongX(one));
}

TEST(DrawnGeometryTest, LayoutPinEndsAreThePinMathsOfEveryTurnAndMirror)
{
    TidyCase tidy = ChipWithPower();
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    SchematicLayout layout = result.layoutAfter;
    DrawnItem symbol = Of(layout, DrawnKind::k_Symbol).front();
    for (std::int32_t quarter = 0; quarter < 4; ++quarter) {
        for (const bool isMirrored : {false, true}) {
            symbol.turn = SymbolTurn{quarter, isMirrored};
            auto placed = std::ranges::find(layout.parts, symbol.owner, &PartPlacement::refdes);
            placed->turn = symbol.turn;
            placed->originNm = symbol.aNm;
            for (const DrawnPinEnd& end :
                 LayoutPinEnds(symbol, tidy.GetDesignConst(), tidy.GetTextsConst())) {
                EXPECT_EQ(end.endNm, EndOf(tidy, layout, P(symbol.owner, end.number)))
                    << symbol.owner << "." << end.number << " turn " << quarter << " mirrored " << isMirrored;
            }
            const std::optional<ScoredBoxNm> body =
                LayoutBoxOf(symbol, tidy.GetDesignConst(), tidy.GetTextsConst());
            ASSERT_TRUE(body.has_value());
            const ScoredBoxNm box = body.value_or(ScoredBoxNm{});
            for (const DrawnPinEnd& end :
                 LayoutPinEnds(symbol, tidy.GetDesignConst(), tidy.GetTextsConst())) {
                EXPECT_TRUE(box.minNm.xNm <= end.endNm.xNm && end.endNm.xNm <= box.maxNm.xNm &&
                            box.minNm.yNm <= end.endNm.yNm && end.endNm.yNm <= box.maxNm.yNm)
                    << "the body box holds every pin end";
            }
        }
    }
    DrawnItem wire;
    wire.kind = DrawnKind::k_Wire;
    EXPECT_FALSE(LayoutBoxOf(wire, tidy.GetDesignConst(), tidy.GetTextsConst()).has_value());
}

} // namespace
