// The page grows by itself (M8b2-T6a-1b's last step, the user's answer Q103 a; T2.9 A1 and A17 of
// docs/plan/milestones/M8b2-readable-drawing.md): a sheet is laid out on A3, and only when A3 is full on A2,
// then on A1; each sheet of a design chooses its own page; the layout text names a page bigger than A3; H2 is
// judged on the sheet's own page; the answer says which page in plain words; a sheet too big for A1 is
// refused with the cure of its own case (B873 item 1).

#include "TidyTestSupport.hpp"
#include "perfboard/schematic/SchematicPage.hpp"
#include "perfboard/schematic/WiringChecks.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::GeoSymbol;
using test_support::P;
using test_support::TidyCase;
using test_support::TidyRefusalText;

// Made-up chips, each a block of its own; measured on 2026-11-23: on one sheet 49 of them fit A3, 50 to 80
// need A2, 100 to 200 need A1, 220 do not fit A1.
constexpr std::int32_t k_chipsOnA3 = 49;
constexpr std::int32_t k_chipsOnA2 = 50;
constexpr std::int32_t k_chipsOnA1 = 100;

// `count` chips on `sheet`, each with one net of its own.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a sheet and a name prefix, named at each call.
void AddChips(TidyCase& tidy, const std::int32_t count, const std::string& sheet, const std::string& prefix)
{
    for (std::int32_t index = 1; index <= count; ++index) {
        const std::string refdes = prefix + std::to_string(index);
        tidy.Add(refdes, "MCU:Chip8", "v", sheet);
        tidy.Connect("NET_" + refdes, {P(refdes, "2")});
    }
}

SheetLayoutNote NoteOf(const DrawResult& result, const std::string& sheet)
{
    const auto found = std::ranges::find(result.sheetNotes, sheet, &SheetLayoutNote::sheet);
    return found == result.sheetNotes.end() ? SheetLayoutNote{} : *found;
}

// Every item point of `sheet` inside `area`; true when one of them is outside `smaller` (the room the
// bigger page gives is used).
bool UsesTheBiggerPage(const SchematicLayout& layout, const std::string& sheet, const PageArea& area,
                       const PageArea& smaller)
{
    bool isOutsideSmaller = false;
    for (const DrawnItem& item : layout.items) {
        if (item.sheet != sheet) {
            continue;
        }
        EXPECT_TRUE(area.Holds(item.aNm)) << ToString(item.kind) << " " << item.owner;
        isOutsideSmaller = isOutsideSmaller || !smaller.Holds(item.aNm);
    }
    return isOutsideSmaller;
}

std::string ProblemOf(const std::string& text)
{
    auto read = ReadLayoutText(text);
    return std::holds_alternative<std::string>(read) ? std::get<std::string>(read) : "";
}

TEST(TidyPageSizeTest, ThePageTableFollowsPartOnesRule)
{
    // A3 is part 1's area to the nm; A2 and A1 by the same margins (KiCad's 10 mm frame, the 43 mm title
    // block), in whole cells of 12.7 mm, landscape, KiCad's paper sizes.
    EXPECT_EQ(AreaOf(PageSize::k_A3).MaxNm(), (PointNm{406'400'000, 254'000'000}));
    EXPECT_EQ(AreaOf(PageSize::k_A2).MaxNm(), (PointNm{571'500'000, 368'300'000}));
    EXPECT_EQ(AreaOf(PageSize::k_A1).MaxNm(), (PointNm{825'500'000, 546'100'000}));
    for (const PageArea& area : k_pageAreas) {
        EXPECT_LE(area.MaxNm().xNm, area.widthNm - k_pageFrameNm) << area.name;
        EXPECT_GT(area.MaxNm().xNm + k_pageCellNm, area.widthNm - k_pageFrameNm) << area.name;
        EXPECT_LE(area.MaxNm().yNm, area.heightNm - k_pageTitleBlockNm) << area.name;
        EXPECT_GT(area.MaxNm().yNm + k_pageCellNm, area.heightNm - k_pageTitleBlockNm) << area.name;
        EXPECT_GT(area.widthNm, area.heightNm) << area.name;
        EXPECT_EQ(PageSizeNamed(area.name), std::optional<PageSize>(area.size));
    }
    EXPECT_EQ(PageSizeNamed("A4"), std::nullopt);
}

TEST(TidyPageSizeTest, ASheetThatFitsA3StaysOnA3)
{
    TidyCase tidy;
    AddChips(tidy, k_chipsOnA3, "s", "U");
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    EXPECT_EQ(PageOfSheet(result.layoutAfter, "s"), PageSize::k_A3);
    EXPECT_TRUE(result.layoutAfter.pages.empty()); // no page record: the text is version 2, as before
    EXPECT_TRUE(ToLayoutText(result.layoutAfter).starts_with("perfboard-schematic-layout 2\n"));
    EXPECT_EQ(NoteOf(result, "s").page, PageSize::k_A3);
    EXPECT_TRUE(SheetPageNotes(result.sheetNotes).empty());
}

TEST(TidyPageSizeTest, ASheetTooBigForA3LandsOnA2AndSaysSo)
{
    TidyCase tidy;
    AddChips(tidy, k_chipsOnA2, "s", "U");
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    EXPECT_EQ(PageOfSheet(result.layoutAfter, "s"), PageSize::k_A2);
    EXPECT_EQ(result.layoutAfter.pages, (std::vector<SheetPage>{{"s", PageSize::k_A2}}));
    EXPECT_EQ(NoteOf(result, "s").page, PageSize::k_A2);
    EXPECT_EQ(SheetPageNotes(result.sheetNotes),
              std::vector<std::string>{"sheet s is drawn on A2: it did not fit A3"});
    // It uses the room A2 gives (outside A3's area), stays inside A2's, and holds every check.
    EXPECT_TRUE(UsesTheBiggerPage(result.layoutAfter, "s", AreaOf(PageSize::k_A2), AreaOf(PageSize::k_A3)));
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
    EXPECT_EQ(CountOverlaps(result.layoutAfter, tidy.GetDesignConst(), tidy.GetTextsConst(), "s"), 0);
}

TEST(TidyPageSizeTest, ASheetTooBigForA2LandsOnA1)
{
    TidyCase tidy;
    AddChips(tidy, k_chipsOnA1, "s", "U");
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    EXPECT_EQ(PageOfSheet(result.layoutAfter, "s"), PageSize::k_A1);
    EXPECT_EQ(SheetPageNotes(result.sheetNotes),
              std::vector<std::string>{"sheet s is drawn on A1: it did not fit A3 or A2"});
    EXPECT_TRUE(UsesTheBiggerPage(result.layoutAfter, "s", AreaOf(PageSize::k_A1), AreaOf(PageSize::k_A2)));
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
}

TEST(TidyPageSizeTest, EachSheetChoosesItsOwnPage)
{
    // The root page needs A1, sheet s A2, sheet t only A3: each is told apart, and the answer names the two
    // that grew, the root page in its own words.
    TidyCase tidy;
    AddChips(tidy, k_chipsOnA1, "", "U");
    AddChips(tidy, k_chipsOnA2, "s", "V");
    AddChips(tidy, 2, "t", "W");
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    EXPECT_EQ(result.layoutAfter.pages,
              (std::vector<SheetPage>{{"", PageSize::k_A1}, {"s", PageSize::k_A2}}));
    EXPECT_EQ(PageOfSheet(result.layoutAfter, "t"), PageSize::k_A3);
    EXPECT_EQ(NoteOf(result, "t").page, PageSize::k_A3);
    EXPECT_EQ(SheetPageNotes(result.sheetNotes),
              (std::vector<std::string>{"the root page is drawn on A1: it did not fit A3 or A2",
                                        "sheet s is drawn on A2: it did not fit A3"}));
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
}

TEST(TidyPageSizeTest, ARefusalOfAnotherKindIsNotTriedOnABiggerPage)
{
    // TidyPlacementTest's AFieldThatFindsNoFreePlaceIsRefused: DRAWING_OVERLAP on every page. It is given as
    // A3 gave it, never as the biggest page's, and never with the cure of a full sheet.
    TidyCase tidy;
    std::string text = GeoSymbol("Test:Corner", {{"1", "bidirectional", "-3.81 10.16 270"},
                                                 {"2", "bidirectional", "10.16 0 180"},
                                                 {"3", "bidirectional", "10.16 -2.54 180"},
                                                 {"4", "bidirectional", "10.16 -5.08 180"},
                                                 {"5", "bidirectional", "10.16 2.54 180"}});
    text.insert(text.find("  (symbol \"Corner_1_1\""), "  (symbol \"Corner_0_1\" (rectangle (start -4.445 "
                                                       "7.62) (end 7.62 -7.62) (stroke (width 0.254))))\n");
    tidy.AddSymbol("Test:Corner", text);
    tidy.Add("U1", "Test:Corner");
    tidy.Add("U2", "Test:Corner");
    tidy.Connect("A_VERY_LONG_NET_NAME_OF_FORTY_CHARACTERS", {P("U1", "1"), P("U2", "1")});
    const DrawResult result = tidy.Layout();
    ASSERT_TRUE(result.refusal);
    const SchErrorInfo refusal = result.refusal.value_or(SchErrorInfo{});
    EXPECT_EQ(refusal.code, draw_error_code::k_drawingOverlap) << refusal.message;
    EXPECT_EQ(refusal.message.find("biggest page"), std::string::npos) << refusal.message;
    EXPECT_EQ(refusal.hint.find("split the sheet"), std::string::npos) << refusal.hint;
    EXPECT_TRUE(result.sheetNotes.empty());
}

TEST(TidyPageSizeTest, TheLayoutTextNamesABiggerPageAndReadsBack)
{
    TidyCase tidy;
    AddChips(tidy, k_chipsOnA2, "s", "U");
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    const std::string text = ToLayoutText(result.layoutAfter);
    EXPECT_TRUE(
        text.starts_with("perfboard-schematic-layout 3\nnext_power 1\nnext_flag 1\npage \"s\" A2\npart "))
        << text.substr(0, 120);
    const auto read = ReadLayoutText(text);
    ASSERT_TRUE(std::holds_alternative<SchematicLayout>(read)) << std::get<std::string>(read);
    EXPECT_EQ(std::get<SchematicLayout>(read), result.layoutAfter);

    // Version 2 reads with every page on A3; a page record needs version 3, and version 3 needs one.
    const std::string two = "perfboard-schematic-layout 2\nnext_power 1\nnext_flag 1\n";
    const std::string three = "perfboard-schematic-layout 3\nnext_power 1\nnext_flag 1\n";
    const auto old = ReadLayoutText(two + "part \"R1\" \"s\" 0 0 0 0\n");
    ASSERT_TRUE(std::holds_alternative<SchematicLayout>(old));
    EXPECT_EQ(PageOfSheet(std::get<SchematicLayout>(old), "s"), PageSize::k_A3);
    EXPECT_EQ(ProblemOf(two + "page \"s\" A2\n"),
              R"(line 4: a page record needs version 3 (line 1 "perfboard-schematic-layout 3"))");
    EXPECT_EQ(
        ProblemOf(three + "part \"R1\" \"s\" 0 0 0 0\n"),
        R"(line 1: version 3 has no page record; a layout on A3 only is "perfboard-schematic-layout 2")");
    const std::string notBigger = "line 4: page needs a sheet and a page bigger than A3: A2 or A1 (a sheet "
                                  "with no page record is on A3)";
    EXPECT_EQ(ProblemOf(three + "page \"s\" A3\n"), notBigger);
    EXPECT_EQ(ProblemOf(three + "page \"s\" A4\n"), notBigger);
    EXPECT_EQ(ProblemOf(three + "page \"s\"\n"), notBigger);
    EXPECT_EQ(ProblemOf(three + "page \"t\" A2\npage \"s\" A1\n"),
              "line 5: a page repeated or out of its order (each list is sorted by its name or key)");
    EXPECT_EQ(ProblemOf(three + "page \"s\" A2\npart \"R1\" \"s\" 0 0 0 0\npage \"t\" A2\n"),
              "line 6: a page after a part (page records come first, then part, sheet, item)");
}

TEST(TidyPageSizeTest, HTwoIsJudgedOnTheSheetsOwnPage)
{
    // A wire below A3's area: outside on A3, inside on A2.
    SheetWiring sheet;
    const PointNm low{25'400'000, 300'000'000};
    const PointNm end{low.xNm + 2'540'000, low.yNm};
    sheet.wires.push_back(SheetWire{"A", WireNm{low, end}});
    sheet.labels.push_back(SheetLabel{"A", low});
    sheet.labels.push_back(SheetLabel{"A", end});
    const auto outside = [](const std::vector<WiringFinding>& findings) {
        return std::ranges::count(findings, std::string("outside_area"), &WiringFinding::kind);
    };
    EXPECT_GT(outside(CheckWiring(sheet)), 0);
    sheet.page = PageSize::k_A2;
    EXPECT_EQ(outside(CheckWiring(sheet)), 0);

    // The same through CheckLayout: a sheet laid out on A2 holds every check there, and has points outside
    // the area once its page record is taken away (as if it were on A3).
    TidyCase tidy;
    AddChips(tidy, k_chipsOnA2, "s", "U");
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
    SchematicLayout onA3 = result.layoutAfter;
    SetPageOfSheet(onA3, "s", PageSize::k_A3);
    EXPECT_TRUE(onA3.pages.empty());
    const std::vector<DrawingProblem> problems = tidy.Check(onA3);
    EXPECT_TRUE(std::ranges::any_of(
        problems, [](const DrawingProblem& problem) { return problem.kind == "outside_area"; }));
}

TEST(TidyPageSizeTest, ASheetTooFullForAOneIsRefusedWithItsOwnCure)
{
    // Q103 a: too full for A1, the biggest page tried (200 such chips fit A1). The case is named: the rows of
    // blocks pass A1's bottom, A1 is the biggest page tried, and the hint is that case's own cure (B873 item
    // 1: the page's own hint, only the sentence about A1 added).
    TidyCase tidy;
    AddChips(tidy, 220, "s", "U");
    const DrawResult result = tidy.Layout();
    ASSERT_TRUE(result.refusal);
    const SchErrorInfo refusal = result.refusal.value_or(SchErrorInfo{});
    EXPECT_EQ(refusal.code, "SHEET_FULL");
    EXPECT_EQ(
        refusal.message,
        R"(the page of sheet "s" is full: the rows of blocks pass the page's bottom at the block of U203 )"
        "(on A1, the biggest page tried; A3 and A2 were full too)");
    EXPECT_EQ(refusal.hint, "add a sheet (AddSheet) and put some of this sheet's parts there");
    EXPECT_EQ(result.layoutAfter, SchematicLayout{}); // nothing changed
    EXPECT_TRUE(result.edits.empty());
}

TEST(TidyPageSizeTest, ARootPageWithTooManySheetSymbolsKeepsItsOwnCureOnAOne)
{
    // A1's area is 812.8 mm across: 21 sheet symbols of 27.94 mm with 10.16 mm between fit in its row, the
    // 22nd passes the right edge on every page. Adding a sheet makes that worse, so the hint stays the root
    // page's own (B873 item 1); before the fix it was "split the sheet: add a sheet".
    TidyCase tidy;
    for (std::int32_t index = 1; index <= 20; ++index) {
        tidy.AddSheet("x" + std::to_string(index)); // with "s" and "t": 22 sheets
    }
    const DrawResult result = tidy.Layout();
    ASSERT_TRUE(result.refusal);
    const SchErrorInfo refusal = result.refusal.value_or(SchErrorInfo{});
    EXPECT_EQ(refusal.code, "SHEET_FULL");
    EXPECT_NE(refusal.message.find("the sheet symbols pass the page's right edge"), std::string::npos)
        << refusal.message;
    EXPECT_TRUE(refusal.message.ends_with("(on A1, the biggest page tried; A3 and A2 were full too)"))
        << refusal.message;
    EXPECT_EQ(refusal.hint, "use fewer sheets under this one");
}

} // namespace
