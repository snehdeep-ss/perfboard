// M8b2-T8, the re-layout op's pure half (RelayoutSheets; the lead's rules: T2.11 T8 of
// docs/plan/milestones/M8b2-readable-drawing.md): which pages a request names (an empty list every page, the
// root page too; "/" the root page; a name twice once), that a page not named stays byte for byte, the
// refusals with nothing changed (UNKNOWN_SHEET with the sheets in its hint; SHEET_FULL on A1), the answer's
// note and its page sentences (a page that shrinks), and the cure's limit: a change that needs more room than
// its sheet gives now is refused again after a tidy. The KiCad half (one push, the guards, the proof, the
// journal entry, undo and replay) is kicad_sch's SessionRelayoutTest; over gRPC, SchematicLayoutApiTest.

#include "DrawingTestSupport.hpp"
#include "PlannerTestSupport.hpp"
#include "SchematicTestSupport.hpp"
#include "StepSessionSupport.hpp"
#include "perfboard/schematic/SchematicRelayout.hpp"
#include "perfboard/schematic/TidyLayout.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::AddFromLibrary;
using test_support::DrawLibrary;
using test_support::DrawSession;
using test_support::Op;
using test_support::P;

// A root page with a chip and a resistor on SIG, and a sheet "power" with an LDO on GND.
DrawSession TwoPages()
{
    DrawSession session;
    const DrawResult drawn = session.Apply(
        {AddFromLibrary("u", "U", "MCU:Chip8"), AddFromLibrary("r", "R", "Device:R"),
         Op("s", AddSheet{"power", ""}), AddFromLibrary("l", "U", "Regulator:LDO", {}, "power"),
         Op("sig", Connect{{P("@u", "2"), P("@r", "1")}, "SIG"}), Op("g", Connect{{P("@l", "2")}, "GND"})});
    EXPECT_FALSE(drawn.refusal) << test_support::RefusalText(drawn);
    return session;
}

// The items, parts and sheet symbols of one page (the root page's sheet symbols with it).
SchematicLayout PageOf(const SchematicLayout& layout, const std::string& page)
{
    SchematicLayout only;
    std::ranges::copy_if(layout.items, std::back_inserter(only.items),
                         [&page](const DrawnItem& item) { return item.sheet == page; });
    std::ranges::copy_if(layout.parts, std::back_inserter(only.parts),
                         [&page](const PartPlacement& part) { return part.sheet == page; });
    if (page.empty()) {
        only.sheets = layout.sheets;
    }
    return only;
}

TEST(RelayoutTest, AnEmptyListLaysOutEveryPageTheRootPageToo)
{
    DrawSession session = TwoPages();
    const Relayout relayout = session.Tidy({});
    ASSERT_FALSE(relayout.drawn.refusal) << test_support::RefusalText(relayout.drawn);
    EXPECT_TRUE(relayout.requested.empty());
    EXPECT_EQ(relayout.pages, (std::vector<std::string>{"", "power"}));
    EXPECT_EQ(relayout.note,
              "laid out anew at once by the tidy rules: the root page and sheet power; 3 part(s) "
              "placed anew, so every part on them may have moved; an undo brings the drawing "
              "before back");
    EXPECT_TRUE(relayout.pageNotes.empty()); // both pages stay on A3
    EXPECT_EQ(CheckLayout(session.GetLayoutConst(), session.GetDesignConst(), DrawLibrary(), {"", "power"}),
              std::vector<DrawingProblem>{});
    EXPECT_EQ(relayout.drawn.edits, DiffLayouts(TwoPages().GetLayoutConst(), session.GetLayoutConst(),
                                                session.GetDesignConst(), DrawLibrary()));
}

TEST(RelayoutTest, ASheetNotNamedStaysByteForByteAndANameTwiceCountsOnce)
{
    DrawSession session = TwoPages();
    const SchematicLayout before = session.GetLayoutConst();
    const Relayout power = session.Tidy({"power", "power"});
    ASSERT_FALSE(power.drawn.refusal) << test_support::RefusalText(power.drawn);
    EXPECT_EQ(power.requested, std::vector<std::string>{"power"});
    EXPECT_EQ(power.pages, std::vector<std::string>{"power"});
    EXPECT_EQ(PageOf(session.GetLayoutConst(), ""), PageOf(before, ""));
    EXPECT_EQ(power.note,
              "laid out anew at once by the tidy rules: sheet power; 1 part(s) placed anew, so every "
              "part on it may have moved; an undo brings the drawing before back");
    const SchematicLayout afterPower = session.GetLayoutConst();
    const Relayout root = session.Tidy({"/"});
    ASSERT_FALSE(root.drawn.refusal) << test_support::RefusalText(root.drawn);
    EXPECT_EQ(root.pages, std::vector<std::string>{""});
    EXPECT_EQ(PageOf(session.GetLayoutConst(), "power"), PageOf(afterPower, "power"));
    for (const DrawEdit& edit : root.drawn.edits) {
        EXPECT_EQ(edit.item.sheet, "") << ToString(edit.item.kind) << " of " << edit.item.owner;
    }
}

TEST(RelayoutTest, AnUnknownSheetIsRefusedWithTheSheetsInItsHintAndNothingChanged)
{
    for (const std::string& name : {std::string("nope"), std::string()}) {
        DrawSession session = TwoPages();
        const SchematicLayout before = session.GetLayoutConst();
        const Relayout refused = session.Tidy({"power", name});
        ASSERT_TRUE(refused.drawn.refusal.has_value()) << name;
        EXPECT_EQ(refused.drawn.refusal.value_or(SchErrorInfo{}).code, "UNKNOWN_SHEET");
        EXPECT_EQ(refused.drawn.refusal.value_or(SchErrorInfo{}).message,
                  std::format(R"(the design has no sheet "{}")", name));
        EXPECT_EQ(
            test_support::HintText(refused.drawn),
            R"(name a sheet the design has: "/" (the root page), "power"; or name none to lay out every )"
            "page");
        EXPECT_EQ(refused.drawn.layoutAfter, before);
        EXPECT_TRUE(refused.drawn.edits.empty());
        EXPECT_EQ(session.GetLayoutConst(), before);
    }
}

TEST(RelayoutTest, APageTheTidyFitsOnA3ShrinksAndTheAnswerSaysSo)
{
    // B873 item 2: the one place a page shrinks. The root page made up as A2 (as step-by-step growth leaves
    // it): laid out again, its parts fit A3.
    DrawSession session = TwoPages();
    SchematicLayout grown = session.GetLayoutConst();
    SetPageOfSheet(grown, "", PageSize::k_A2);
    session.SetLayout(grown);
    const Relayout relayout = session.Tidy({"/", "power"});
    ASSERT_FALSE(relayout.drawn.refusal) << test_support::RefusalText(relayout.drawn);
    EXPECT_EQ(PageOfSheet(session.GetLayoutConst(), ""), PageSize::k_A3);
    const std::vector<PageNote> shrunk{
        {PageNoteKind::k_Shrunk, "the root page shrank from A2 to A3: laid out again, it fits A3"}};
    EXPECT_EQ(relayout.pageNotes, shrunk);
}

TEST(RelayoutTest, ADesignTooBigForAOneIsSheetFullWithNothingChanged)
{
    // A part wider than A1's drawing area (SchematicDrawingTest's): the design holds it, the tidy can't.
    std::vector<test_support::GeoPin> pins;
    pins.reserve(4);
    for (int index = 0; index < 4; ++index) {
        pins.push_back(
            {std::to_string(index + 1), "passive", std::format("{:.1f} 0 0", -508.0 + (index * 330.2))});
    }
    const std::string huge = test_support::GeoSymbol("Odd:Huge", pins);
    const SchematicPlan plan = PlanSchematicTransaction(
        test_support::Transaction({Op("h", AddSymbol{"H", "", huge, "", {}})}), Design{}, 0, {});
    ASSERT_TRUE(plan.HasChanges());
    SymbolTexts texts = DrawLibrary();
    texts.emplace("Odd:Huge", huge);
    const SchematicLayout before;
    const Relayout refused = RelayoutSheets(before, plan.designAfter, texts, {});
    ASSERT_TRUE(refused.drawn.refusal.has_value());
    EXPECT_EQ(refused.drawn.refusal.value_or(SchErrorInfo{}).code, "SHEET_FULL");
    EXPECT_NE(test_support::RefusalText(refused.drawn).find("A1"), std::string::npos)
        << test_support::RefusalText(refused.drawn);
    EXPECT_EQ(refused.drawn.layoutAfter, before);
    EXPECT_TRUE(refused.drawn.edits.empty());
}

TEST(RelayoutTest, AChangeOnceRefusedForTheRoomItHadIsDrawnLegallyAndATidyAfterItIsLegal)
{
    // StepDrawingTest's resistor that shows more fields beside another: until M8b2-T8d it was refused ("the
    // room it had") and a tidy did not cure it (the plan's "M8b2-T8 notes"). Since T2.11 rule 5d its fields
    // take the next free places of A6's list, so the step draws it, legally; a tidy of the root page after it
    // is legal too.
    DrawSession session;
    SchOp first =
        AddFromLibrary("r", "R", "Device:R", {{"Value", "R_10k_0402"}, {"Val", "10k"}, {"MPN", "RC0402"}});
    std::get<AddSymbol>(first.kind).shown = {{"Value", false}, {"Val", true}};
    ASSERT_FALSE(session
                     .Apply({std::move(first),
                             AddFromLibrary("s", "R", "Device:R", {{"Value", "1k"}, {"MPN", "RC1"}})})
                     .refusal);
    const DrawResult drawn =
        session.Apply({Op("f", SetFields{"R1", {}, {{"Value", true}, {"Val", false}, {"MPN", true}}})});
    ASSERT_FALSE(drawn.refusal.has_value()) << test_support::RefusalText(drawn);
    EXPECT_EQ(test_support::LegalityProblems(session.GetLayoutConst(), session.GetDesignConst(),
                                             DrawLibrary(), "after the step"),
              std::vector<std::string>{});
    ASSERT_FALSE(session.Tidy({"/"}).drawn.refusal);
    EXPECT_EQ(test_support::LegalityProblems(session.GetLayoutConst(), session.GetDesignConst(),
                                             DrawLibrary(), "after the tidy"),
              std::vector<std::string>{});
}

TEST(RelayoutTest, ANameTooLongForAnyRoomIsRefusedAgainAfterATidy)
{
    // The cure's limit (M8b2-T8's measurement): a tidy sizes every room for the names the sheet has now, so a
    // change that needs more room than the sheet gives is refused once more after it, and nothing changes.
    DrawSession session = TwoPages();
    const SchOp rename = Op("n", NameNet{"SIG", std::string(250, 'S')});
    const DrawResult refused = session.Apply({rename});
    ASSERT_TRUE(refused.refusal.has_value());
    EXPECT_EQ(refused.refusal.value_or(SchErrorInfo{}).code, "SHEET_FULL");
    ASSERT_FALSE(session.Tidy({"/"}).drawn.refusal);
    const SchematicLayout tidied = session.GetLayoutConst();
    const DrawResult again = session.Apply({rename});
    ASSERT_TRUE(again.refusal.has_value()) << "a tidy does not make room for a name wider than the page";
    EXPECT_EQ(again.refusal.value_or(SchErrorInfo{}).code, "SHEET_FULL");
    EXPECT_EQ(session.GetLayoutConst(), tidied);
}

} // namespace
