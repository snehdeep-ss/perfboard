// schematic LayoutSheets, M8b2-T6a-1b step D3: the layout draws a part's shown fields (its marks): A6's two
// places hold the first two in the order Reference, Value, then the user's fields by name; a third and later
// one stands one text row farther out on the Value's side; D2's one row takes them all in that order.

#include "ItemBoxSupport.hpp"
#include "TidyTestSupport.hpp"
#include "perfboard/schematic/LayoutRules.hpp"

#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::P;
using test_support::TidyCase;
using tidy_detail::Box;

// The body box of `refdes` and its own fields' boxes by name (a power symbol's Value, "power 1", is not the
// part's).
struct PartBoxes
{
    Box body;
    std::map<std::string, Box> fields;

    [[nodiscard]] const Box& At(const std::string& name) const { return fields.at(name); }
};

PartBoxes BoxesOf(const TidyCase& tidy, const SchematicLayout& layout, const std::string& refdes)
{
    PartBoxes boxes;
    for (const DrawnItem& item : layout.items) {
        if (item.owner != refdes) {
            continue;
        }
        const Box box = test_support::ItemBoxNm(tidy.GetDesignConst(), tidy.GetTextsConst(), item);
        if (item.kind == DrawnKind::k_Symbol) {
            boxes.body = box;
        } else if (item.kind == DrawnKind::k_Field && !item.pin.starts_with("power ")) {
            boxes.fields.emplace(item.pin, box);
        }
    }
    return boxes;
}

// The names of the part's drawn fields, sorted.
std::vector<std::string> NamesOf(const PartBoxes& boxes)
{
    std::vector<std::string> names;
    names.reserve(boxes.fields.size());
    for (const auto& [name, box] : boxes.fields) {
        names.push_back(name);
    }
    return names;
}

std::int64_t MiddleY(const Box& box)
{
    return (box.minNm.yNm + box.maxNm.yNm) / 2;
}

// No two of the part's own fields lie over each other (H1 never counts a part's items against each other,
// so the test does).
void ExpectNoOwnOverlap(const PartBoxes& boxes, const std::string& refdes)
{
    for (const auto& [first, firstBox] : boxes.fields) {
        for (const auto& [second, secondBox] : boxes.fields) {
            if (first < second) {
                EXPECT_FALSE(tidy_detail::Overlaps(firstBox, secondBox))
                    << refdes << ": " << first << ", " << second;
            }
        }
    }
}

// MCU:Chip8 with a pull-up R1 on U1.2 and R2 in line on the same pin: R1 is a tap that is not alone, so it
// stands across the lane along y (A6's third table row, as TidyFieldRowTest's APartNotLyingOnALane...); the
// marks of U1 and R1 are set by `mark` before the layout.
template <typename TMark> SchematicLayout ChipWithPullUp(TidyCase& tidy, TMark mark)
{
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("R1", "Device:R");
    tidy.Add("R2", "Device:R");
    tidy.Connect("SIG", {P("U1", "2"), P("R1", "1"), P("R2", "1")});
    tidy.Connect("+3V3", {P("U1", "1"), P("R1", "2")});
    tidy.Connect("OUT", {P("R2", "2")});
    mark(tidy);
    const DrawResult result = tidy.Layout();
    EXPECT_FALSE(result.refusal) << test_support::TidyRefusalText(result);
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
    EXPECT_EQ(CountOverlaps(result.layoutAfter, tidy.GetDesignConst(), tidy.GetTextsConst(), "s"), 0);
    return result.layoutAfter;
}

TEST(TidyShownFieldsTest, APartWithOnlyItsReferenceShownHasOneFieldBox)
{
    TidyCase tidy;
    const SchematicLayout layout = ChipWithPullUp(tidy, [](TidyCase& marked) {
        marked.Show("U1", false);
        marked.Show("R1", false, {{"MPN", "RC0402", false}});
    });
    EXPECT_EQ(NamesOf(BoxesOf(tidy, layout, "U1")), std::vector<std::string>{"Reference"});
    EXPECT_EQ(NamesOf(BoxesOf(tidy, layout, "R1")), std::vector<std::string>{"Reference"});
}

TEST(TidyShownFieldsTest, AUserFieldShownForTheValueTakesTheValuesPlace)
{
    TidyCase plain;
    const SchematicLayout before = ChipWithPullUp(plain, [](TidyCase&) {});
    TidyCase tidy;
    const SchematicLayout after = ChipWithPullUp(tidy, [](TidyCase& marked) {
        marked.Show("U1", false, {{"Val", "STM32", true}});
        marked.Show("R1", false, {{"MPN", "RC0402", false}, {"Val", "10k", true}});
    });
    // The chip: A6's corner places, each ending at the body's left edge, the second under the bottom edge.
    const PartBoxes chipBefore = BoxesOf(plain, before, "U1");
    const PartBoxes chip = BoxesOf(tidy, after, "U1");
    ASSERT_EQ(NamesOf(chip), (std::vector<std::string>{"Reference", "Val"}));
    ASSERT_EQ(NamesOf(chipBefore), (std::vector<std::string>{"Reference", "Value"}));
    EXPECT_EQ(chip.At("Val").maxNm.xNm, chip.body.minNm.xNm);
    EXPECT_EQ(MiddleY(chip.At("Val")) - chip.body.maxNm.yNm,
              MiddleY(chipBefore.At("Value")) - chipBefore.body.maxNm.yNm);
    // The pull-up standing along y: both start one step right of the body, Val a row under the Reference.
    const PartBoxes pullUpBefore = BoxesOf(plain, before, "R1");
    const PartBoxes pullUp = BoxesOf(tidy, after, "R1");
    ASSERT_EQ(NamesOf(pullUp), (std::vector<std::string>{"Reference", "Val"}));
    EXPECT_EQ(pullUp.At("Val").minNm.xNm - pullUp.body.maxNm.xNm,
              pullUpBefore.At("Value").minNm.xNm - pullUpBefore.body.maxNm.xNm);
    EXPECT_EQ(MiddleY(pullUp.At("Val")) - MiddleY(pullUp.At("Reference")), k_fieldRowNm);
}

TEST(TidyShownFieldsTest, AThirdAndFourthShownFieldStandOneRowFartherOutEach)
{
    TidyCase tidy;
    const SchematicLayout layout = ChipWithPullUp(tidy, [](TidyCase& marked) {
        marked.Show("U1", true, {{"Val", "STM32", true}, {"MPN", "STM32F103C8T6", true}});
        marked.Show("R1", true, {{"MPN", "RC0402", true}, {"Val", "10k", true}});
    });
    // The user's fields by name after the Reference and the Value: MPN, then Val.
    const std::vector<std::string> order{"Value", "MPN", "Val"};
    for (const std::string refdes : {"U1", "R1"}) {
        const PartBoxes boxes = BoxesOf(tidy, layout, refdes);
        ASSERT_EQ(NamesOf(boxes), (std::vector<std::string>{"MPN", "Reference", "Val", "Value"})) << refdes;
        for (std::size_t index = 1; index < order.size(); ++index) {
            const Box& box = boxes.At(order[index]);
            EXPECT_EQ(MiddleY(box) - MiddleY(boxes.At(order[index - 1])), k_fieldRowNm)
                << refdes << ": " << order[index];
            if (refdes == "U1") { // the corner: each ends at the body's left edge
                EXPECT_EQ(box.maxNm.xNm, boxes.body.minNm.xNm) << order[index];
            } else { // standing: each starts where the Value starts
                EXPECT_EQ(box.minNm.xNm, boxes.At("Value").minNm.xNm) << order[index];
            }
        }
        ExpectNoOwnOverlap(boxes, refdes);
    }
}

TEST(TidyShownFieldsTest, ALyingPartOnALaneShowsEveryShownFieldInItsOneRow)
{
    // R1 lies in line on U1.6 (D2): its row holds the Reference, then MPN and Val (the Value hidden), one
    // step between two.
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("R1", "Device:R");
    tidy.Connect("SIG1", {P("U1", "6"), P("R1", "1")});
    tidy.Show("R1", false, {{"MPN", "RC0402", true}, {"Val", "10k", true}});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << test_support::TidyRefusalText(result);
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
    const PartBoxes boxes = BoxesOf(tidy, result.layoutAfter, "R1");
    ASSERT_EQ(NamesOf(boxes), (std::vector<std::string>{"MPN", "Reference", "Val"}));
    const std::vector<std::string> order{"Reference", "MPN", "Val"};
    for (std::size_t index = 1; index < order.size(); ++index) {
        const Box& box = boxes.At(order[index]);
        EXPECT_EQ(box.minNm.yNm, boxes.At("Reference").minNm.yNm) << order[index];
        EXPECT_EQ(box.minNm.xNm - boxes.At(order[index - 1]).maxNm.xNm, k_gridNm) << order[index];
    }
}

} // namespace
