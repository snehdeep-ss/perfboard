// The KiCad-like joining check of the runner's pages (LayoutJoins.hpp, B881 item 2): it finds a net split in
// two and two nets joined on a laid-out page, and nothing on a good one.

#include "LayoutJoins.hpp"

#include "TidyTestSupport.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::CheckLayoutJoins;
using test_support::EndOf;
using test_support::P;
using test_support::TidyCase;
using test_support::TidyRefusalText;

// Two chips facing each other, three nets wired by one straight wire each (TidyWiringTest's FacingChips).
TidyCase FacingChips()
{
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("U2", "MCU:Chip8");
    tidy.Connect("A", {P("U1", "7"), P("U2", "2")});
    tidy.Connect("B", {P("U1", "6"), P("U2", "3")});
    tidy.Connect("C", {P("U1", "5"), P("U2", "4")});
    return tidy;
}

std::vector<std::string> Joins(const TidyCase& tidy, const SchematicLayout& layout)
{
    return CheckLayoutJoins(layout, tidy.GetDesignConst(), tidy.GetTextsConst(), "s");
}

TEST(LayoutJoinsTest, AGoodPageHasNoProblem)
{
    TidyCase tidy = FacingChips();
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    EXPECT_EQ(Joins(tidy, result.layoutAfter), std::vector<std::string>{});
}

TEST(LayoutJoinsTest, AWireTakenAwayIsANetSplit)
{
    TidyCase tidy = FacingChips();
    DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    std::erase_if(result.layoutAfter.items,
                  [](const DrawnItem& item) { return item.kind == DrawnKind::k_Wire && item.text == "A"; });
    EXPECT_EQ(Joins(tidy, result.layoutAfter),
              std::vector<std::string>{"page \"s\": net A's pins are in 2 joined sets"});
}

TEST(LayoutJoinsTest, AWireBetweenTwoNetsJoinsThem)
{
    TidyCase tidy = FacingChips();
    DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    DrawnItem wire;
    wire.kind = DrawnKind::k_Wire;
    wire.sheet = "s";
    wire.text = "A";
    wire.aNm = EndOf(tidy, result.layoutAfter, P("U1", "7"));
    wire.bNm = EndOf(tidy, result.layoutAfter, P("U1", "6"));
    result.layoutAfter.items.push_back(wire);
    const std::vector<std::string> problems = Joins(tidy, result.layoutAfter);
    ASSERT_FALSE(problems.empty());
    EXPECT_TRUE(std::ranges::any_of(problems, [](const std::string& problem) {
        return problem.find("nets joined") != std::string::npos;
    })) << problems.front();
}

} // namespace
