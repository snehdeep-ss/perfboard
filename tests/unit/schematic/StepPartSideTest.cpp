// M8b2-T8c (T2.11 rule 5c, the lead's rule of 2026-11-28): a changed net's label boxed in at its pin by the
// label rooms of its part's other pins, which rule 5b found no place for, gets room by the lone labels at
// that side of the part drawn again by the at-once rule (each at its pin's A5 place, PinPlace::labelSteps).
// On a page made by hand: U1's pins 1, 2 and 3 point left, one step apart; net NEW (changed) at pin 2 has its
// label at the end of its stub, and the A5 places of pins 1 and 3 stand 3 steps further out (staggered past
// NEW's label). A part X1 with one pin has its own label. A stand-in for the page's check names NEW's label
// with each neighbour's label that still stands at the end of its stub, and always one old finding of another
// net.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/TidyBlocks.hpp"
#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/TidyStep.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace perfboard::schematic;              // NOLINT(google-build-using-namespace): many types
using namespace perfboard::schematic::tidy_detail; // NOLINT(google-build-using-namespace): the same

constexpr std::int32_t k_staggerSteps = k_stubSteps + 3; // the neighbours' A5 places

PointNm PinEnd(const std::int32_t row)
{
    return PointNm{k_pageAreaMinNm.xNm + (60 * k_gridNm), k_pageAreaMinNm.yNm + ((40 + row) * k_gridNm)};
}

PointNm Out(const std::int32_t row, const std::int32_t steps)
{
    return Step(PinEnd(row), Direction::k_Left, steps * k_gridNm);
}

PinPlace Pin(const std::string& refdes, const std::string& number, const PointNm at, const std::string& net,
             const std::int32_t labelSteps)
{
    PinPlace pin;
    pin.pin = PinRef{refdes, number};
    pin.atNm = at;
    pin.outward = Direction::k_Left;
    pin.net = net;
    pin.kind = PinKind::k_Room;
    pin.labelSteps = labelSteps;
    pin.roomSteps = labelSteps + 6;
    pin.isStaggered = labelSteps != k_stubSteps;
    return pin;
}

// U1 (pins 1 to 3, nets OLD1, NEW, OLD3) and X1 (pin 1, net XX, 20 rows under U1).
PageDrawing Page()
{
    PageDrawing drawing;
    PartDrawing chip;
    chip.refdes = "U1";
    chip.pins = {Pin("U1", "1", PinEnd(0), "OLD1", k_staggerSteps),
                 Pin("U1", "2", PinEnd(1), "NEW", k_stubSteps),
                 Pin("U1", "3", PinEnd(2), "OLD3", k_staggerSteps)};
    drawing.parts.push_back(chip);
    PartDrawing other;
    other.refdes = "X1";
    other.pins = {Pin("X1", "1", PinEnd(20), "XX", k_staggerSteps)};
    drawing.parts.push_back(other);
    return drawing;
}

DrawnItem Label(const std::string& owner, const std::string& pin, const std::string& net, const PointNm at)
{
    DrawnItem label;
    label.kind = DrawnKind::k_LocalLabel;
    label.owner = owner;
    label.pin = pin;
    label.text = net;
    label.aNm = at;
    label.direction = Direction::k_Left;
    return label;
}

// Every pin's stub and label at the end of its stub (X1's too: it must not move).
std::vector<DrawnItem> Items()
{
    std::vector<DrawnItem> items;
    for (const auto& [owner, pin, net, row] :
         std::vector<std::tuple<std::string, std::string, std::string, std::int32_t>>{
             {"U1", "1", "OLD1", 0}, {"U1", "2", "NEW", 1}, {"U1", "3", "OLD3", 2}, {"X1", "1", "XX", 20}}) {
        items.push_back(WireItem("", net, Out(row, k_stubSteps), PinEnd(row)));
        items.push_back(Label(owner, pin, net, Out(row, k_stubSteps)));
    }
    return items;
}

FindingLabel Named(const std::string& pin, const std::string& net)
{
    return FindingLabel{net, "U1." + pin};
}

// The stand-in check: NEW's label with each neighbour label of U1 (or `neighbour`'s) still at its stub's end.
PageCheck CheckOf(const std::string& neighbour = "U1")
{
    return [neighbour](const std::vector<DrawnItem>& items) {
        std::vector<WiringFinding> found{WiringFinding{"x", "an old finding", {"ZZ"}, {}}};
        for (const DrawnItem& item : items) {
            const bool isAtStubEnd = item.kind == DrawnKind::k_LocalLabel && item.owner == neighbour &&
                                     item.text != "NEW" && (item.aNm.xNm == Out(0, k_stubSteps).xNm);
            if (isAtStubEnd) {
                found.push_back(
                    WiringFinding{"box_overlap",
                                  "NEW's label and a neighbour's",
                                  {"NEW", item.text},
                                  {Named("2", "NEW"), FindingLabel{item.text, item.owner + "." + item.pin}}});
            }
        }
        std::ranges::sort(found);
        return found;
    };
}

LabelRoom RuleFiveBLeftIt()
{
    LabelRoom room;
    room.notMoved.emplace(Named("2", "NEW"), LabelNotMoved::k_NoPlace);
    return room;
}

const DrawnItem& LabelAt(const std::vector<DrawnItem>& items, const std::string& owner,
                         const std::string& pin)
{
    return *std::ranges::find_if(items, [&](const DrawnItem& item) {
        return item.kind == DrawnKind::k_LocalLabel && item.owner == owner && item.pin == pin;
    });
}

TEST(StepPartSideTest, ABoxedInLabelIsCuredByItsSideDrawnAgainAtOnce)
{
    std::vector<DrawnItem> items = Items();
    const SideRoom side = RedrawPartSides(Page(), RuleFiveBLeftIt(), CheckOf(), items);
    ASSERT_EQ(side.redrawn.size(), std::size_t{1});
    EXPECT_TRUE(side.notRedrawn.empty());
    const LabelsRedrawn& redrawn = side.redrawn.front();
    EXPECT_EQ(redrawn.refdes, "U1");
    EXPECT_EQ(redrawn.side, Direction::k_Left);
    EXPECT_EQ(redrawn.net, "NEW");
    EXPECT_EQ(redrawn.lone, 3);
    EXPECT_EQ(redrawn.pins, (std::vector<std::string>{"1", "3"}))
        << "NEW's label stood at its A5 place already";
    EXPECT_EQ(LabelAt(items, "U1", "1").aNm, Out(0, k_staggerSteps));
    EXPECT_EQ(LabelAt(items, "U1", "3").aNm, Out(2, k_staggerSteps));
    EXPECT_EQ(LabelAt(items, "U1", "2").aNm, Out(1, k_stubSteps));
    // Only U1's side changed: X1's items and NEW's are the same bytes, and each moved label has its stub.
    const std::vector<DrawnItem> before = Items();
    for (const std::size_t index : {std::size_t{2}, std::size_t{3}, std::size_t{6}, std::size_t{7}}) {
        EXPECT_NE(std::ranges::find(items, before[index]), items.end()) << "item " << index << " changed";
    }
    for (const std::int32_t row : {0, 2}) {
        EXPECT_TRUE(std::ranges::any_of(
            items,
            [row](const DrawnItem& item) {
                return item.kind == DrawnKind::k_Wire &&
                       ((item.aNm == PinEnd(row) && item.bNm == Out(row, k_staggerSteps)) ||
                        (item.bNm == PinEnd(row) && item.aNm == Out(row, k_staggerSteps)));
            }))
            << "row " << row << "'s stub reaches its label";
    }
    EXPECT_EQ(items.size(), before.size());
    EXPECT_EQ(CheckOf()(items).size(), std::size_t{1}) << "only the old finding is left";
    const std::string sentence =
        LabelsRedrawnNote(LabelsRedrawn{"radio", "U1", 1, Direction::k_Left, "NEW", {"1", "3"}, 3});
    EXPECT_EQ(sentence,
              R"(to make room for the label of net "NEW", the labels at the left side of U1 on sheet )"
              "radio were drawn again the way a fresh layout would draw them: 2 label(s) of other nets "
              "moved with their stubs (U1.1, U1.3); no part, nothing at another part and no routed wire "
              "moved");
}

// B918 item 3: the side drawn again cures NEW's label but brings in a finding of its own (the stand-in check
// finds U1.1's label at its A5 place in the way of something else): not kept (IsBetter), the items as they
// were, and the reason is that the side does not fit.
TEST(StepPartSideTest, ARedrawThatCuresTheLabelButAddsAFindingIsNotKept)
{
    std::vector<DrawnItem> items = Items();
    const PageCheck base = CheckOf();
    const PageCheck check = [&base](const std::vector<DrawnItem>& drawn) {
        std::vector<WiringFinding> found = base(drawn);
        if (std::ranges::any_of(drawn, [](const DrawnItem& item) {
                return item.kind == DrawnKind::k_LocalLabel && item.text == "OLD1" &&
                       item.aNm == Out(0, k_staggerSteps);
            })) {
            found.push_back(WiringFinding{"box_overlap", "a new finding", {"OLD1", "YY"}, {}});
            std::ranges::sort(found);
        }
        return found;
    };
    const SideRoom side = RedrawPartSides(Page(), RuleFiveBLeftIt(), check, items);
    EXPECT_TRUE(side.redrawn.empty());
    ASSERT_EQ(side.notRedrawn.size(), std::size_t{1});
    EXPECT_EQ(side.notRedrawn.begin()->second.why, SideNotRedrawn::k_DoesNotFit);
    EXPECT_EQ(SideRefusalText(side.notRedrawn.begin()->second),
              "the side's labels do not fit the way a fresh layout would draw them either");
    EXPECT_EQ(items, Items()) << "a side not kept changes nothing";
}

// B918 item 1: a label of the same part on another side (or unit) does not box NEW's label in.
TEST(StepPartSideTest, APinOfTheSamePartOnAnotherSideIsNotANeighbour)
{
    PageDrawing page = Page();
    page.parts.front().pins[0].outward = Direction::k_Right; // U1.1 now on the right side
    page.parts.front().pins[2].unit = 2;                     // U1.3 in another unit
    std::vector<DrawnItem> items = Items();
    const SideRoom side = RedrawPartSides(page, RuleFiveBLeftIt(), CheckOf(), items);
    EXPECT_TRUE(side.redrawn.empty());
    ASSERT_EQ(side.notRedrawn.size(), std::size_t{1});
    EXPECT_EQ(side.notRedrawn.begin()->second.why, SideNotRedrawn::k_NotBoxedByItsPart);
    EXPECT_EQ(items, Items());
}

// A lane's label at U1.3 (its wire goes on to another pin): it is not lone, stays, and stands in the way.
TEST(StepPartSideTest, ALabelThatIsNotLoneInTheWayIsRefusedWithWhy)
{
    std::vector<DrawnItem> items = Items();
    items.push_back(WireItem("", "OLD3", PinEnd(2), Step(PinEnd(2), Direction::k_Down, 10 * k_gridNm)));
    const std::vector<DrawnItem> before = items;
    const SideRoom side = RedrawPartSides(Page(), RuleFiveBLeftIt(), CheckOf(), items);
    EXPECT_TRUE(side.redrawn.empty());
    ASSERT_EQ(side.notRedrawn.size(), std::size_t{1});
    const SideRefusal& why = side.notRedrawn.begin()->second;
    EXPECT_EQ(why.why, SideNotRedrawn::k_NotLoneInTheWay);
    EXPECT_EQ(why.inTheWay, Named("3", "OLD3"));
    EXPECT_EQ(SideRefusalText(why),
              R"(the label of net "OLD3" at pin U1.3 there is not a lone one and stands in the way)");
    EXPECT_EQ(items, before) << "a refused side changes nothing";
}

// NEW's label boxed in by another part's label: not this rule's case.
TEST(StepPartSideTest, ALabelBoxedInByAnotherPartIsNotThisRulesCase)
{
    std::vector<DrawnItem> items = Items();
    const SideRoom side = RedrawPartSides(Page(), RuleFiveBLeftIt(), CheckOf("X1"), items);
    EXPECT_TRUE(side.redrawn.empty());
    ASSERT_EQ(side.notRedrawn.size(), std::size_t{1});
    EXPECT_EQ(side.notRedrawn.begin()->second.why, SideNotRedrawn::k_NotBoxedByItsPart);
    EXPECT_EQ(items, Items());
}

// A label rule 5b moved (or one of a lane, which 5b leaves as k_NotLone) is not this rule's.
TEST(StepPartSideTest, OnlyLabelsRuleFiveBLeftForWantOfAPlaceAreTried)
{
    std::vector<DrawnItem> items = Items();
    LabelRoom room;
    room.notMoved.emplace(Named("2", "NEW"), LabelNotMoved::k_NotLone);
    const SideRoom side = RedrawPartSides(Page(), room, CheckOf(), items);
    EXPECT_TRUE(side.redrawn.empty());
    EXPECT_TRUE(side.notRedrawn.empty());
    EXPECT_EQ(items, Items());
    EXPECT_TRUE(RedrawPartSides(Page(), LabelRoom{}, CheckOf(), items).redrawn.empty());
}

} // namespace
