// schematic DrawTransaction (M8b-T6; since M8b2-T7 the readable drawing, step by step): what any transaction
// meets on its way in: the symbol texts (NO_SYMBOL_TEXT, SYMBOL_TEXT_DIFFERS), a symbol that can't be drawn
// (PIN_OFF_GRID, DRAWING_OVERLAP), a plan with nothing to draw; a reference given again is a new part; sheets
// get their symbols on the root page; a page grows when it is full and says so, and A1 full is SHEET_FULL
// with nothing changed; the same transactions give the same bytes; the engine's own symbols. T7's own rules
// are StepDrawingTest's.

#include "perfboard/schematic/SchematicDrawing.hpp"

#include "DrawingTestSupport.hpp"
#include "PlannerTestSupport.hpp"
#include "SchematicTestSupport.hpp"
#include "perfboard/schematic/SymbolText.hpp"
#include "perfboard/schematic/TidyLayout.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::AddFromLibrary;
using test_support::DrawLibrary;
using test_support::DrawSession;
using test_support::GeoPin;
using test_support::GeoSymbol;
using test_support::ItemAt;
using test_support::ItemsOf;
using test_support::Op;
using test_support::P;

using Action = DrawEdit::Action;

std::string RefusalCode(const DrawResult& result)
{
    return result.refusal ? result.refusal->code : "";
}

// Two texts under one library name are refused; the same text again is fine.
TEST(SchematicDrawingTest, SymbolTextDiffers)
{
    DrawSession session;
    ASSERT_FALSE(session.Apply({AddFromLibrary("a", "R", "Device:R")}).refusal);
    SchematicPlan plan;
    plan.designBefore = session.GetDesignConst();
    plan.designAfter = session.GetDesignConst();
    plan.designAfter.parts.push_back(test_support::Resistor("R2"));
    const std::string changed =
        GeoSymbol("Device:R", {{"1", "passive", "0 5.08 270"}, {"2", "passive", "0 -5.08 90"}});
    plan.changes.push_back(SchChange{0, AddSymbol{"R", "Device:R", changed, "", {}}, "R2"});
    const DrawResult refused = DrawTransaction(session.GetLayoutConst(), plan, DrawLibrary());
    EXPECT_EQ(RefusalCode(refused), "SYMBOL_TEXT_DIFFERS");
    EXPECT_NE(test_support::RefusalText(refused).find("R1 and R2"), std::string::npos)
        << test_support::RefusalText(refused);
    EXPECT_NE(test_support::HintText(refused).find("name of its own"), std::string::npos);
    plan.changes.back() =
        SchChange{0, AddSymbol{"R", "Device:R", DrawLibrary().at("Device:R"), "", {}}, "R2"};
    const DrawResult drawn = DrawTransaction(session.GetLayoutConst(), plan, DrawLibrary());
    EXPECT_FALSE(drawn.refusal) << test_support::RefusalText(drawn);
}

// A power symbol's library name is safe for KiCad's LIB_ID, one per net; its Value is the net.
TEST(SchematicDrawingTest, PowerSymbolNamesKicadCanLoad)
{
    EXPECT_EQ(PowerSymbolLibId("+3V3"), "power:+3V3");
    EXPECT_EQ(PowerSymbolLibId("VDD:IO"), "power:VDD_x3AIO");
    EXPECT_EQ(PowerSymbolLibId("V<3>"), "power:V_x3C3_x3E");
    EXPECT_EQ(PowerSymbolLibId("A_B"), "power:A_x5FB");
    EXPECT_NE(PowerSymbolLibId("A_B"), PowerSymbolLibId("A_x5FB")); // "_" escaped keeps names apart
    EXPECT_EQ(PowerSymbolLibId("V 1/2"), "power:V 1/2");            // LIB_ID allows space and "/"
    for (const char* net : {"VDD:IO", "V<3>"}) {
        const auto read = ReadSymbolText(MakePowerSymbolText(net));
        ASSERT_TRUE(std::holds_alternative<SymbolInfo>(read)) << std::get<std::string>(read);
        EXPECT_EQ(std::get<SymbolInfo>(read).name, PowerSymbolLibId(net));
        EXPECT_EQ(std::get<SymbolInfo>(read).value, net);
    }
}

// A reference given again (R3 removed, a chip added as R3 in the same transaction) is a new part: every item
// of the old R3 goes, the new one is drawn with its own new power symbol.
TEST(SchematicDrawingTest, ReferenceGivenAgainIsANewPart)
{
    DrawSession session;
    ASSERT_FALSE(session
                     .Apply({AddFromLibrary("a", "R", "Device:R"), AddFromLibrary("b", "R", "Device:R"),
                             AddFromLibrary("c", "R", "Device:R"), Op("n", Connect{{P("@c", "1")}, "+5V"})})
                     .refusal);
    const std::vector<DrawnItem> oldR3 = ItemsOf(session.GetLayoutConst(), "R3");
    const DrawResult result =
        session.Apply({Op("x", RemoveSymbol{"R3"}), AddFromLibrary("d", "R", "MCU:Chip8"),
                       Op("v", Connect{{P("@d", "1")}, "+5V"})});
    ASSERT_FALSE(result.refusal) << test_support::RefusalText(result);
    for (const DrawnItem& item : oldR3) {
        const bool isRemoved = std::ranges::any_of(result.edits, [&item](const DrawEdit& edit) {
            return edit.action == Action::k_Remove && edit.item == item;
        });
        EXPECT_TRUE(isRemoved) << ToString(item.kind) << " of the old R3";
    }
    EXPECT_EQ(ItemAt(result.layoutAfter, DrawnKind::k_Symbol, "R3", "").text, "MCU:Chip8");
    const DrawnItem power = ItemAt(result.layoutAfter, DrawnKind::k_PowerSymbol, "R3", "1");
    EXPECT_TRUE(std::ranges::none_of(oldR3, [&power](const DrawnItem& item) { return item == power; }));
    EXPECT_EQ(CheckLayout(result.layoutAfter, session.GetDesignConst(), DrawLibrary(), {""}),
              std::vector<DrawingProblem>{});
}

// A sheet's symbol stands on the root page; a part on the sheet is drawn on its own page.
TEST(SchematicDrawingTest, SheetsAreSheetSymbolsOnTheRoot)
{
    DrawSession session;
    const DrawResult result =
        session.Apply({Op("s", AddSheet{"power", ""}), AddFromLibrary("u", "U", "Regulator:LDO", {}, "power"),
                       Op("g", Connect{{P("@u", "2")}, "GND"})});
    ASSERT_FALSE(result.refusal) << test_support::RefusalText(result);
    ASSERT_EQ(result.layoutAfter.sheets.size(), 1U);
    EXPECT_EQ(result.layoutAfter.sheets[0].name, "power");
    EXPECT_EQ(ItemAt(result.layoutAfter, DrawnKind::k_SheetSymbol, "power", "").sheet, "");
    EXPECT_EQ(ItemAt(result.layoutAfter, DrawnKind::k_Symbol, "U1", "").sheet, "power");
    EXPECT_EQ(CheckLayout(result.layoutAfter, session.GetDesignConst(), DrawLibrary(), {"", "power"}),
              std::vector<DrawingProblem>{});
}

// The same transactions twice give byte-equal layout text and equal edits.
TEST(SchematicDrawingTest, SameTransactionsSameBytes)
{
    const auto run = [] {
        DrawSession session;
        std::vector<DrawResult> results;
        results.push_back(session.Apply(
            {AddFromLibrary("u", "U", "MCU:Chip8"), AddFromLibrary("j", "J", "Connector:Conn2"),
             Op("v", Connect{{P("@u", "1"), P("@j", "1")}, "VDD"}),
             Op("g", Connect{{P("@u", "8"), P("@j", "2")}, "GND"}), Op("nc", MarkNoConnect{P("@u", "5")})}));
        results.push_back(session.Apply({AddFromLibrary("r", "R", "Device:R"), Op("x", RemoveSymbol{"J1"}),
                                         Op("s", Connect{{P("@r", "1"), P("U1", "3")}, "SDA"})}));
        results.push_back(session.Apply({Op("n", NameNet{"SDA", "SDA_1"})}));
        return std::pair{ToLayoutText(session.GetLayoutConst()), results};
    };
    const auto [firstText, firstEdits] = run();
    const auto [secondText, secondEdits] = run();
    EXPECT_EQ(firstText, secondText);
    ASSERT_EQ(firstEdits.size(), secondEdits.size());
    for (std::size_t index = 0; index < firstEdits.size(); ++index) {
        EXPECT_FALSE(firstEdits[index].refusal) << test_support::RefusalText(firstEdits[index]);
        EXPECT_EQ(firstEdits[index].edits, secondEdits[index].edits);
        EXPECT_EQ(firstEdits[index].layoutAfter, secondEdits[index].layoutAfter);
    }
}

// T7's promise 3 and B873 item 2: chips added one transaction at a time fill the A3 page; the one that finds
// no place grows the page to A2 (its note says so, every old part stays where it was), and a page never
// shrinks. A part too big for A1 is refused SHEET_FULL with its cure, nothing changed.
TEST(SchematicDrawingTest, AFullPageGrowsAndA1FullIsSheetFull)
{
    DrawSession session;
    std::size_t added = 0;
    while (added < 400 && session.GetLayoutConst().pages.empty()) {
        const SchematicLayout before = session.GetLayoutConst();
        const DrawResult drawn = session.Apply({AddFromLibrary("u", "U", "MCU:Chip8")});
        ASSERT_FALSE(drawn.refusal) << added << ": " << test_support::RefusalText(drawn);
        ++added;
        if (drawn.layoutAfter.pages.empty()) {
            EXPECT_TRUE(drawn.sheetNotes.empty());
            continue;
        }
        EXPECT_EQ(SheetPageNotes(drawn.sheetNotes),
                  std::vector<std::string>{"the root page grew from A3 to A2: the new parts did not fit A3"});
        for (const PartPlacement& part : before.parts) {
            EXPECT_NE(std::ranges::find(drawn.layoutAfter.parts, part), drawn.layoutAfter.parts.end());
        }
    }
    ASSERT_EQ(PageOfSheet(session.GetLayoutConst(), ""), PageSize::k_A2) << added << " chips";
    const DrawResult small = session.Apply({AddFromLibrary("r", "R", "Device:R")});
    ASSERT_FALSE(small.refusal) << test_support::RefusalText(small);
    EXPECT_TRUE(small.sheetNotes.empty());
    EXPECT_EQ(PageOfSheet(small.layoutAfter, ""), PageSize::k_A2);
    // Wider than A1's drawing area (about 813 mm): its four pins 330.2 mm apart, on the grid.
    std::vector<GeoPin> pins;
    pins.reserve(4);
    for (int index = 0; index < 4; ++index) {
        pins.push_back(
            {std::to_string(index + 1), "passive", std::format("{:.1f} 0 0", -508.0 + (index * 330.2))});
    }
    const SchematicPlan plan = PlanSchematicTransaction(
        test_support::Transaction({Op("h", AddSymbol{"H", "", GeoSymbol("Odd:Huge", pins), "", {}})}),
        session.GetDesignConst(), 0, {});
    ASSERT_TRUE(plan.HasChanges());
    const DrawResult refused = DrawTransaction(session.GetLayoutConst(), plan, DrawLibrary());
    EXPECT_EQ(RefusalCode(refused), "SHEET_FULL") << test_support::RefusalText(refused);
    EXPECT_NE(test_support::RefusalText(refused).find("A1"), std::string::npos)
        << test_support::RefusalText(refused);
    EXPECT_NE(test_support::HintText(refused).find("AddSheet"), std::string::npos);
    EXPECT_EQ(refused.layoutAfter, session.GetLayoutConst());
    EXPECT_TRUE(refused.edits.empty());
}

// A pin end off the 1.27 mm grid refuses the part with PIN_OFF_GRID.
TEST(SchematicDrawingTest, PinOffGrid)
{
    DrawSession session;
    const DrawResult refused = session.Apply({AddFromLibrary("o", "X", "Odd:OffGrid")});
    EXPECT_EQ(RefusalCode(refused), "PIN_OFF_GRID");
    EXPECT_TRUE(refused.edits.empty());
}

// Stacked pins on two nets (B525), and a symbol whose own pins' stubs meet: DRAWING_OVERLAP (A4), nothing
// drawn.
TEST(SchematicDrawingTest, ASymbolWhosePinsClashIsRefused)
{
    DrawSession stacked;
    const DrawResult first =
        stacked.Apply({AddFromLibrary("x", "X", "Odd:Stacked"), Op("a", Connect{{P("@x", "1")}, "A"}),
                       Op("b", Connect{{P("@x", "2")}, "B"})});
    EXPECT_EQ(RefusalCode(first), "DRAWING_OVERLAP");
    EXPECT_NE(test_support::RefusalText(first).find("X1"), std::string::npos)
        << test_support::RefusalText(first);
    EXPECT_TRUE(first.edits.empty());
    DrawSession crowded;
    const DrawResult second =
        crowded.Apply({AddFromLibrary("o", "X", "Odd:Crowded"), Op("a", Connect{{P("@o", "1")}, "A"}),
                       Op("b", Connect{{P("@o", "2")}, "B"})});
    EXPECT_EQ(RefusalCode(second), "DRAWING_OVERLAP");
}

// A part whose symbol text is nowhere: NO_SYMBOL_TEXT. A plan with nothing to apply: the layout as it was.
TEST(SchematicDrawingTest, MissingTextAndNothingToDraw)
{
    SchematicPlan plan;
    plan.designAfter.parts = {test_support::Resistor("R1")};
    plan.changes.push_back(SchChange{0, SetFields{"R1", {{"Value", "1k"}}}, ""});
    EXPECT_EQ(RefusalCode(DrawTransaction({}, plan, {})), "NO_SYMBOL_TEXT");

    SchematicLayout before;
    before.nextPowerNumber = 7;
    plan.changes.clear();
    const DrawResult nothing = DrawTransaction(before, plan, {});
    EXPECT_FALSE(nothing.refusal);
    EXPECT_EQ(nothing.layoutAfter, before);
    EXPECT_TRUE(nothing.edits.empty());
}

// The engine's own symbols read back as KiCad power symbols with one hidden pin at their origin.
TEST(SchematicDrawingTest, EngineSymbolsRead)
{
    const auto power = ReadSymbolText(MakePowerSymbolText("+3V3"));
    ASSERT_TRUE(std::holds_alternative<SymbolInfo>(power)) << std::get<std::string>(power);
    const auto& info = std::get<SymbolInfo>(power);
    EXPECT_EQ(info.name, "power:+3V3");
    EXPECT_TRUE(info.isPower);
    EXPECT_EQ(info.value, "+3V3");
    ASSERT_EQ(info.pins.size(), 1U);
    EXPECT_EQ(info.pins[0].type, PinType::k_PowerIn);
    EXPECT_EQ(info.pinEnds[0].endNm, (PointNm{0, 0}));
    EXPECT_NE(MakePowerSymbolText(R"(A"B)").find(R"("power:A_x22B")"), std::string::npos);
    EXPECT_NE(MakePowerSymbolText(R"(A"B)").find(R"((property "Value" "A\"B")"), std::string::npos);

    const auto flag = ReadSymbolText(MakePwrFlagSymbolText());
    ASSERT_TRUE(std::holds_alternative<SymbolInfo>(flag)) << std::get<std::string>(flag);
    EXPECT_EQ(std::get<SymbolInfo>(flag).name, "power:PWR_FLAG");
    EXPECT_TRUE(std::get<SymbolInfo>(flag).isPower);
    ASSERT_EQ(std::get<SymbolInfo>(flag).pins.size(), 1U);
    EXPECT_EQ(std::get<SymbolInfo>(flag).pins[0].type, PinType::k_PowerOut);
}

} // namespace
