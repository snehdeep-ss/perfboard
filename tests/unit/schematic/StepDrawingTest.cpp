// M8b2-T7 (T2.11 T7): the step-by-step drawing's known answers on a small design (two chips and a connector):
// a part added next to its chip, a pin added to a drawn net, a part removed, a net renamed to a longer name
// that still fits and to one that does not (SHEET_FULL with its hint), a net renamed into a power net and
// back; after each, every old part where it was and every item of an unchanged net byte for byte, the drawing
// legal. And the faults the promises' checks must catch: an old part's field moved, an untouched net's wire
// changed, a new part put over an old wire.

#include "DrawingTestSupport.hpp"
#include "PlannerTestSupport.hpp"
#include "SchematicTestSupport.hpp"
#include "StepSessionSupport.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/TidyLayout.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::AddFromLibrary;
using test_support::DrawLibrary;
using test_support::DrawSession;
using test_support::Op;
using test_support::P;

// U1 and U2 (MCU:Chip8) and J1 (Connector:Conn2): VDD and GND on all three, SIG from U1.2 to U2.3, DATA from
// U1.6 to U2.6.
DrawSession TwoChips()
{
    DrawSession session;
    const DrawResult drawn =
        session.Apply({AddFromLibrary("u", "U", "MCU:Chip8"), AddFromLibrary("v", "U", "MCU:Chip8"),
                       AddFromLibrary("j", "J", "Connector:Conn2"),
                       Op("p", Connect{{P("@u", "1"), P("@v", "1"), P("@j", "1")}, "VDD"}),
                       Op("g", Connect{{P("@u", "8"), P("@v", "8"), P("@j", "2")}, "GND"}),
                       Op("s", Connect{{P("@u", "2"), P("@v", "3")}, "SIG"}),
                       Op("d", Connect{{P("@u", "6"), P("@v", "6")}, "DATA"})});
    EXPECT_FALSE(drawn.refusal) << test_support::RefusalText(drawn);
    return session;
}

// U1 (MCU:Chip8) alone, on VDD and GND.
DrawSession OneChip()
{
    DrawSession session;
    const DrawResult drawn =
        session.Apply({AddFromLibrary("u", "U", "MCU:Chip8"), Op("p", Connect{{P("@u", "1")}, "VDD"}),
                       Op("g", Connect{{P("@u", "8")}, "GND"})});
    EXPECT_FALSE(drawn.refusal) << test_support::RefusalText(drawn);
    return session;
}

// One step: the design and layout before, the transaction, and what it gave; the promises checked.
struct Stepped
{
    SchematicLayout before;
    SchematicPlan plan;
    DrawResult drawn;
};
Stepped StepChecked(DrawSession& session, std::vector<SchOp> ops)
{
    Stepped step;
    step.before = session.GetLayoutConst();
    step.plan = PlanSchematicTransaction(test_support::Transaction(ops), session.GetDesignConst(), 0,
                                         test_support::DrawLibraryLookup);
    step.drawn = session.Apply(std::move(ops));
    if (step.drawn.refusal) {
        return step;
    }
    for (const std::string& moved :
         test_support::MovedOldItems(step.before, step.drawn.layoutAfter, step.plan, "step")) {
        ADD_FAILURE() << moved;
    }
    for (const std::string& problem : test_support::LegalityProblems(
             step.drawn.layoutAfter, session.GetDesignConst(), DrawLibrary(), "step")) {
        ADD_FAILURE() << problem;
    }
    return step;
}

// The items of `after` that `before` did not have.
std::vector<DrawnItem> NewItems(const SchematicLayout& before, const SchematicLayout& after)
{
    std::vector<DrawnItem> items;
    std::ranges::copy_if(after.items, std::back_inserter(items), [&before](const DrawnItem& item) {
        return std::ranges::find(before.items, item) == before.items.end();
    });
    return items;
}

// T2.11 rule 4 and the plan's first known answer: a resistor added on U1's open pin 6 (its lane free) is
// placed at U1, nothing old moves, and the new net is drawn by one wire from U1.6 to the resistor (in line on
// U1.6's lane, A14), its label at U1.6.
TEST(StepDrawingTest, APartAddedNextToItsChipKeepsEveryOldItem)
{
    DrawSession session = OneChip();
    const Stepped step = StepChecked(session, {AddFromLibrary("r", "R", "Device:R"),
                                               Op("o", Connect{{P("@r", "1"), P("U1", "6")}, "OUT"})});
    ASSERT_FALSE(step.drawn.refusal) << test_support::RefusalText(step.drawn);
    std::set<std::string> touched;
    for (const DrawnItem& item : NewItems(step.before, step.drawn.layoutAfter)) {
        touched.insert(item.owner.empty() ? item.text : item.owner);
    }
    EXPECT_EQ(touched, (std::set<std::string>{"OUT", "R1", "U1"})) << "only the new part and its net";
    std::vector<DrawnItem> wires;
    std::ranges::copy_if(step.drawn.layoutAfter.items, std::back_inserter(wires), [](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Wire && item.text == "OUT";
    });
    EXPECT_EQ(wires.size(), 1U) << "one new wire joins U1.6 and R1";
    for (const DrawnItem& item : NewItems(step.before, step.drawn.layoutAfter)) {
        EXPECT_FALSE(item.owner == "U1" && item.pin != "6") << ToString(item.kind) << " of U1." << item.pin;
    }
}

// The plan's second known answer: a pin added to a drawn net changes only that net's items (and the pin's
// own).
TEST(StepDrawingTest, APinAddedToADrawnNetChangesOnlyThatNetsItems)
{
    DrawSession session = TwoChips();
    const Stepped step = StepChecked(session, {Op("c", Connect{{P("U1", "5")}, "DATA"})});
    ASSERT_FALSE(step.drawn.refusal) << test_support::RefusalText(step.drawn);
    for (const DrawEdit& edit : step.drawn.edits) {
        const bool isData = edit.item.text == "DATA";
        EXPECT_TRUE(isData) << ToString(edit.item.kind) << " of " << edit.item.owner << "." << edit.item.pin
                            << " \"" << edit.item.text << "\"";
    }
    EXPECT_FALSE(step.drawn.edits.empty());
}

// The plan's third known answer: a part removed takes its symbol, fields and pins' items; its nets are drawn
// again with no wire end left over (CheckLayout's dangling_end is in LegalityProblems).
TEST(StepDrawingTest, APartRemovedTakesItsItemsAndLeavesNoWireEnd)
{
    DrawSession session = TwoChips();
    const Stepped step = StepChecked(session, {Op("x", RemoveSymbol{"U2"})});
    ASSERT_FALSE(step.drawn.refusal) << test_support::RefusalText(step.drawn);
    for (const DrawnItem& item : step.drawn.layoutAfter.items) {
        EXPECT_NE(item.owner, "U2") << ToString(item.kind);
    }
    EXPECT_EQ(std::ranges::count(step.drawn.layoutAfter.parts, std::string("U2"), &PartPlacement::refdes), 0);
}

// The plan's fourth and fifth known answers: a net renamed to a longer name that still fits its rooms changes
// only that net's items; one far too long for its room (250 characters: wider than the A3 page) is SHEET_FULL
// with its hint, nothing changed (T2.11 rule 5, "a label that outgrew its room").
TEST(StepDrawingTest, ANetRenamedLongerFitsOrIsSheetFull)
{
    DrawSession session = TwoChips();
    const Stepped fits = StepChecked(session, {Op("n", NameNet{"SIG", "SIG_1"})});
    ASSERT_FALSE(fits.drawn.refusal) << test_support::RefusalText(fits.drawn);
    for (const DrawEdit& edit : fits.drawn.edits) {
        EXPECT_TRUE(edit.item.text == "SIG" || edit.item.text == "SIG_1")
            << ToString(edit.item.kind) << " of " << edit.item.owner << "." << edit.item.pin;
    }
    const SchematicLayout before = session.GetLayoutConst();
    const DrawResult refused = session.Apply({Op("n", NameNet{"DATA", std::string(250, 'D')})});
    ASSERT_TRUE(refused.refusal.has_value());
    const SchErrorInfo refusal = refused.refusal.value_or(SchErrorInfo{});
    EXPECT_EQ(refusal.code, "SHEET_FULL");
    EXPECT_NE(refusal.message.find("name too long for its room"), std::string::npos) << refusal.message;
    // M8b2-T8 (the lead's words of 2026-11-28): the cures that work first, then the re-layout op, with the
    // sheet in the op's own form (the root page: "/"), never promised as a cure.
    EXPECT_EQ(
        refusal.hint,
        R"(a shorter name, or leave this change out. A re-layout of the sheet (LayoutSchematic, sheets )"
        R"(["/"]; the MCP tool layout_schematic) moves every part of it and rarely makes room for this )"
        "change");
    EXPECT_EQ(refused.layoutAfter, before);
    EXPECT_TRUE(refused.edits.empty());
}

// The plan's sixth known answer: a net renamed into a power net gets a power symbol on each pin's stub; named
// back to a signal net it gets labels again. Every other item stays.
TEST(StepDrawingTest, ANetRenamedIntoAPowerNetAndBack)
{
    DrawSession session = TwoChips();
    const Stepped power = StepChecked(session, {Op("n", NameNet{"DATA", "+3V3"})});
    ASSERT_FALSE(power.drawn.refusal) << test_support::RefusalText(power.drawn);
    std::size_t symbols = 0;
    for (const DrawnItem& item : power.drawn.layoutAfter.items) {
        EXPECT_FALSE((item.kind == DrawnKind::k_LocalLabel || item.kind == DrawnKind::k_GlobalLabel) &&
                     (item.text == "DATA" || item.text == "+3V3"));
        symbols += item.kind == DrawnKind::k_PowerSymbol && item.text == "+3V3" ? 1U : 0U;
    }
    EXPECT_EQ(symbols, 2U) << "one on U1.6 and one on U2.6";
    const Stepped back = StepChecked(session, {Op("n", NameNet{"+3V3", "DATA2"})});
    ASSERT_FALSE(back.drawn.refusal) << test_support::RefusalText(back.drawn);
    for (const DrawnItem& item : back.drawn.layoutAfter.items) {
        EXPECT_FALSE(item.kind == DrawnKind::k_PowerSymbol && item.text == "+3V3");
    }
}

// The power symbols (and their Value fields) of `net` in `layout`, each with the net's name put as `as`.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): two names, named at every call
std::vector<DrawnItem> PowerItemsOf(const SchematicLayout& layout, const std::string& net,
                                    const std::string& as)
{
    std::vector<DrawnItem> items;
    for (DrawnItem item : layout.items) {
        if ((item.kind == DrawnKind::k_PowerSymbol || item.kind == DrawnKind::k_Field) && item.text == net) {
            item.text = as;
            items.push_back(std::move(item));
        }
    }
    return items;
}

// M8b2-T7's review: a power net renamed to a name of the same shape keeps its items with the new name (the
// lead's decision of 2026-11-27); renamed to another shape (VDD, a positive rail, to VSS, ground) it is drawn
// again whole, so no symbol shows the old shape.
TEST(StepDrawingTest, APowerNetRenamedToAnotherShapeIsDrawnAgain)
{
    DrawSession same = TwoChips();
    const Stepped kept = StepChecked(same, {Op("n", NameNet{"VDD", "VCC"})});
    ASSERT_FALSE(kept.drawn.refusal) << test_support::RefusalText(kept.drawn);
    EXPECT_EQ(PowerItemsOf(kept.drawn.layoutAfter, "VCC", "VDD").size(),
              PowerItemsOf(kept.before, "VDD", "VDD").size());
    for (const DrawnItem& item : PowerItemsOf(kept.drawn.layoutAfter, "VCC", "VDD")) {
        if (item.kind == DrawnKind::k_PowerSymbol) {
            EXPECT_NE(std::ranges::find(kept.before.items, item), kept.before.items.end())
                << "VCC's symbol at " << item.owner << "." << item.pin << " stays where it was";
        }
    }
    DrawSession other = TwoChips();
    const Stepped redrawn = StepChecked(other, {Op("n", NameNet{"VDD", "VSS"})});
    ASSERT_FALSE(redrawn.drawn.refusal) << test_support::RefusalText(redrawn.drawn);
    const std::vector<DrawnItem> now = PowerItemsOf(redrawn.drawn.layoutAfter, "VSS", "VDD");
    EXPECT_FALSE(now.empty());
    EXPECT_NE(now, PowerItemsOf(redrawn.before, "VDD", "VDD")) << "VSS's symbols are VDD's with a new name";
    for (const DrawnItem& item : redrawn.drawn.layoutAfter.items) {
        EXPECT_FALSE(item.kind == DrawnKind::k_PowerSymbol && item.text == "VDD");
    }
}

// A SetFields that hides a shown field places the part's fields again (what it shows changed); every other
// item stays, and another part's fields do not move.
TEST(StepDrawingTest, AFieldHiddenPlacesThatPartsFieldsAgainOnly)
{
    DrawSession session = TwoChips();
    const Stepped step = StepChecked(session, {Op("f", SetFields{"U1", {}, {{"Value", false}}})});
    ASSERT_FALSE(step.drawn.refusal) << test_support::RefusalText(step.drawn);
    for (const DrawEdit& edit : step.drawn.edits) {
        EXPECT_TRUE(edit.item.kind == DrawnKind::k_Field && edit.item.owner == "U1")
            << ToString(edit.item.kind) << " of " << edit.item.owner;
    }
    EXPECT_TRUE(std::ranges::none_of(step.drawn.layoutAfter.items, [](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Field && item.owner == "U1" && item.pin == "Value";
    }));
}

// The KiCad-free half of ShownFieldsTest.TheWorkerSetsKicadsFlagsFromTheMarksAndReadsThemBack: R1 (its Value
// hidden, its Val shown) and R2 drawn side by side; then R1 shows its Value and MPN and hides Val. Its fields
// stay where they stand, the newly shown ones at A6's places (the lead's decision of 2026-11-27); then every
// field at A6's places. R2 stands as close beside R1 as R1's fields of then allowed (A8), and a field has
// only A6's places beside its own part: neither form fits, so the change is SHEET_FULL ("the room it had"),
// with nothing changed, though the page is nearly empty (the cure: tidy the sheet).
// M8b2-T8d (T2.11 rule 5d): R1 shows more fields beside R2, so they fit neither where they stand nor at A6's
// places (until T8d: SHEET_FULL, "the room it had"); they take the next free places of A6's list. Only R1's
// fields move: R2's items and R1's symbol stay byte for byte, and the step's checks pass.
TEST(StepDrawingTest, ShowingMoreFieldsOfAResistorBesideAnotherTakesTheNextFreeFieldPlaces)
{
    DrawSession session;
    SchOp first =
        AddFromLibrary("r", "R", "Device:R", {{"Value", "R_10k_0402"}, {"Val", "10k"}, {"MPN", "RC0402"}});
    std::get<AddSymbol>(first.kind).shown = {{"Value", false}, {"Val", true}};
    const DrawResult drawn = session.Apply(
        {std::move(first), AddFromLibrary("s", "R", "Device:R", {{"Value", "1k"}, {"MPN", "RC1"}})});
    ASSERT_FALSE(drawn.refusal) << test_support::RefusalText(drawn);
    const SchematicLayout before = session.GetLayoutConst();
    const DrawResult marked =
        session.Apply({Op("f", SetFields{"R1", {}, {{"Value", true}, {"Val", false}, {"MPN", true}}})});
    ASSERT_FALSE(marked.refusal.has_value()) << test_support::RefusalText(marked);
    EXPECT_EQ(marked.layoutAfter.parts, before.parts) << "no part moves";
    for (const DrawnItem& item : before.items) {
        if (item.owner != "R1" || item.kind != DrawnKind::k_Field) {
            EXPECT_NE(std::ranges::find(marked.layoutAfter.items, item), marked.layoutAfter.items.end())
                << ToString(item.kind) << " of " << item.owner << " changed";
        }
    }
    const auto shown = std::ranges::count_if(marked.layoutAfter.items, [](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Field && item.owner == "R1";
    });
    EXPECT_EQ(shown, 3) << "the Reference, the Value and MPN";
}

// U2's first field moved one step along x.
SchematicLayout WithAFieldMoved(SchematicLayout layout)
{
    const auto field = std::ranges::find_if(layout.items, [](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Field && item.owner == "U2";
    });
    if (field != layout.items.end()) {
        field->aNm.xNm += k_gridNm;
        field->bNm.xNm += k_gridNm;
    }
    return layout;
}

// A wire of GND made one step longer.
SchematicLayout WithAWireChanged(SchematicLayout layout)
{
    const auto wire = std::ranges::find_if(layout.items, [](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Wire && item.text == "GND";
    });
    if (wire != layout.items.end()) {
        const bool isAlongX = wire->aNm.yNm == wire->bNm.yNm;
        wire->bNm =
            PointNm{wire->bNm.xNm + (isAlongX ? k_gridNm : 0), wire->bNm.yNm + (isAlongX ? 0 : k_gridNm)};
    }
    return layout;
}

// R1 and its net OUT moved so R1's origin sits on an end of a DATA wire.
SchematicLayout WithAPartOverAWire(SchematicLayout layout)
{
    const auto wire = std::ranges::find_if(layout.items, [](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Wire && item.text == "DATA";
    });
    const auto symbol = std::ranges::find_if(layout.items, [](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Symbol && item.owner == "R1";
    });
    if (wire == layout.items.end() || symbol == layout.items.end()) {
        ADD_FAILURE() << "no DATA wire or no R1";
        return layout;
    }
    const PointNm by{wire->aNm.xNm - symbol->aNm.xNm, wire->aNm.yNm - symbol->aNm.yNm};
    for (DrawnItem& item : layout.items) {
        if (item.owner == "R1" || item.text == "OUT") {
            item.aNm = PointNm{item.aNm.xNm + by.xNm, item.aNm.yNm + by.yNm};
            const bool hasEnd = item.kind == DrawnKind::k_Wire || item.kind == DrawnKind::k_Field;
            item.bNm = hasEnd ? PointNm{item.bNm.xNm + by.xNm, item.bNm.yNm + by.yNm} : item.bNm;
        }
    }
    return layout;
}

// U2's first power symbol, or its Value field, moved one step along x.
SchematicLayout WithAPowerItemMoved(SchematicLayout layout, const DrawnKind kind)
{
    const auto item = std::ranges::find_if(layout.items, [kind](const DrawnItem& one) {
        return one.kind == kind && one.owner == "U2" &&
               (kind == DrawnKind::k_PowerSymbol || one.pin.starts_with("power "));
    });
    if (item == layout.items.end()) {
        ADD_FAILURE() << "U2 has no power symbol";
        return layout;
    }
    item->aNm.xNm += k_gridNm;
    item->bNm.xNm += kind == DrawnKind::k_Field ? k_gridNm : 0;
    return layout;
}

// The faults the promises' checks must catch, planted after a real step: an old part's field moved one step,
// an untouched net's wire changed, a power symbol or its Value field of an old pin moved (M8b2-T7's review),
// a new part put over an old wire.
TEST(StepDrawingTest, TheChecksCatchAMovedFieldAChangedWireAMovedPowerSymbolAndAPartOverAWire)
{
    DrawSession session = TwoChips();
    const Stepped step = StepChecked(session, {AddFromLibrary("r", "R", "Device:R"),
                                               Op("o", Connect{{P("@r", "1"), P("U1", "5")}, "OUT"})});
    ASSERT_FALSE(step.drawn.refusal) << test_support::RefusalText(step.drawn);
    const SchematicLayout& after = step.drawn.layoutAfter;
    EXPECT_FALSE(
        test_support::MovedOldItems(step.before, WithAFieldMoved(after), step.plan, "planted").empty());
    EXPECT_FALSE(
        test_support::MovedOldItems(step.before, WithAWireChanged(after), step.plan, "planted").empty());
    EXPECT_FALSE(test_support::MovedOldItems(
                     step.before, WithAPowerItemMoved(after, DrawnKind::k_PowerSymbol), step.plan, "planted")
                     .empty());
    EXPECT_FALSE(test_support::MovedOldItems(step.before, WithAPowerItemMoved(after, DrawnKind::k_Field),
                                             step.plan, "planted")
                     .empty());
    EXPECT_FALSE(test_support::LegalityProblems(WithAPartOverAWire(after), session.GetDesignConst(),
                                                DrawLibrary(), "planted")
                     .empty());
}

} // namespace
