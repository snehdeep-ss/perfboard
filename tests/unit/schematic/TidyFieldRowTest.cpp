// schematic LayoutSheets, M8b2-T6a-1b step D2: a part of 2 pins lying on a lane shows its fields in one text
// row, on the side whose neighbouring lane has no part in line within its length (above on a tie), so two
// parts on neighbouring lanes can stand at one distance (A6's first table row as D2 rewrites it).

#include "ItemBoxSupport.hpp"
#include "TidyTestSupport.hpp"
#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidySmallParts.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::EndOf;
using test_support::Of;
using test_support::P;
using test_support::TidyCase;

std::string RefusalText(const DrawResult& result)
{
    return test_support::TidyRefusalText(result);
}

tidy_detail::Box BoxOf(const TidyCase& tidy, const DrawnItem& item)
{
    return test_support::ItemBoxNm(tidy.GetDesignConst(), tidy.GetTextsConst(), item);
}

// The body box of `refdes` and the boxes of its two fields on the page.
struct PartBoxes
{
    tidy_detail::Box body;
    tidy_detail::Box reference;
    tidy_detail::Box value;
};
PartBoxes BoxesOf(const TidyCase& tidy, const SchematicLayout& layout, const std::string& refdes)
{
    PartBoxes boxes;
    for (const DrawnItem& item : layout.items) {
        if (item.owner != refdes) {
            continue;
        }
        if (item.kind == DrawnKind::k_Symbol) {
            boxes.body = BoxOf(tidy, item);
        } else if (item.kind == DrawnKind::k_Field && item.pin == "Reference") {
            boxes.reference = BoxOf(tidy, item);
        } else if (item.kind == DrawnKind::k_Field && item.pin == "Value") {
            boxes.value = BoxOf(tidy, item);
        }
    }
    return boxes;
}

// One text row: both fields on one line, the Reference first, one step (1.27 mm) between the two.
void ExpectOneRow(const PartBoxes& boxes, const std::string& refdes)
{
    EXPECT_EQ(boxes.reference.minNm.yNm, boxes.value.minNm.yNm) << refdes;
    EXPECT_EQ(boxes.value.minNm.xNm - boxes.reference.maxNm.xNm, k_gridNm) << refdes;
}

// MCU:Chip8 with a resistor in line on each of `pins` (R1 on the first), each pin on a net of its own with a
// name of one length. Each resistor's far pin is on a net of its own (a label at its end), or open when
// `isFarOpen` (a room with no label).
DrawResult ChipWithPartsInLine(TidyCase& tidy, const std::vector<std::string>& pins, const bool isFarOpen)
{
    tidy.Add("U1", "MCU:Chip8");
    for (std::size_t index = 0; index < pins.size(); ++index) {
        const std::string refdes = "R" + std::to_string(index + 1);
        tidy.Add(refdes, "Device:R");
        tidy.Connect("SIG" + std::to_string(index + 1), {P("U1", pins[index]), P(refdes, "1")});
        if (!isFarOpen) {
            tidy.Connect("OUT" + std::to_string(index + 1), {P(refdes, "2")});
        }
    }
    return tidy.Layout();
}

TEST(TidyFieldRowTest, TwoLyingPartsOnNeighbouringLanesStandAtOneDistanceOneRowAboveOneBelow)
{
    // U1.7 and U1.6 are neighbours on the chip's right side, 2.54 mm apart, U1.7 the higher. A8 places R1 (on
    // U1.7) first: no part is in line beside it yet, so its row is above. R2 (on U1.6) then has a part in
    // line on the lane above within its length, so its row is below, and it stands at R1's distance. (Their
    // far pins are open: a local label at R2's far end would lean up over R1's body and push R2 a step
    // out.)
    TidyCase tidy;
    const DrawResult result = ChipWithPartsInLine(tidy, {"7", "6"}, true);
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
    const PointNm upper = EndOf(tidy, layout, P("R1", "1"));
    const PointNm lower = EndOf(tidy, layout, P("R2", "1"));
    EXPECT_EQ(upper.yNm, EndOf(tidy, layout, P("U1", "7")).yNm) << "R1 is not in line";
    EXPECT_EQ(lower.yNm, EndOf(tidy, layout, P("U1", "6")).yNm) << "R2 is not in line";
    EXPECT_EQ(upper.xNm, lower.xNm) << "the two do not stand at one distance";
    const PartBoxes first = BoxesOf(tidy, layout, "R1");
    const PartBoxes second = BoxesOf(tidy, layout, "R2");
    ExpectOneRow(first, "R1");
    ExpectOneRow(second, "R2");
    EXPECT_LT(first.reference.maxNm.yNm, first.body.minNm.yNm) << "R1's row is not above it";
    EXPECT_GT(second.reference.minNm.yNm, second.body.maxNm.yNm) << "R2's row is not below it";
}

TEST(TidyFieldRowTest, ALoneLyingPartHasItsRowAbove)
{
    TidyCase tidy;
    const DrawResult result = ChipWithPartsInLine(tidy, {"6"}, false);
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
    const PartBoxes boxes = BoxesOf(tidy, layout, "R1");
    ExpectOneRow(boxes, "R1");
    EXPECT_LT(boxes.reference.maxNm.yNm, boxes.body.minNm.yNm);
    // Centred over the body (A6's row): the row's middle within half a step of the body's.
    const std::int64_t rowMiddle = (boxes.reference.minNm.xNm + boxes.value.maxNm.xNm) / 2;
    const std::int64_t bodyMiddle = (boxes.body.minNm.xNm + boxes.body.maxNm.xNm) / 2;
    EXPECT_LE(std::abs(rowMiddle - bodyMiddle), k_gridNm / 2);
}

TEST(TidyFieldRowTest, APartNotLyingOnALaneKeepsASixPlaces)
{
    // A pull-up is a tap: it stands across the lane (A8), not along it, so its fields stay at A6's places for
    // a part standing along y: both start one step right of its body, the Reference a row above the Value.
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("R1", "Device:R");
    tidy.Add("R2", "Device:R");
    tidy.Connect("SIG", {P("U1", "2"), P("R1", "1"), P("R2", "1")});
    tidy.Connect("+3V3", {P("U1", "1"), P("R1", "2")});
    tidy.Connect("OUT", {P("R2", "2")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
    const PartBoxes tap = BoxesOf(tidy, layout, "R1");
    EXPECT_GT(tap.reference.minNm.xNm, tap.body.maxNm.xNm);
    EXPECT_EQ(tap.reference.minNm.xNm, tap.value.minNm.xNm);
    EXPECT_LT(tap.reference.maxNm.yNm, tap.value.minNm.yNm);
}

TEST(TidyFieldRowTest, AFieldRowNeverCoversAnotherPinsLaneOrLabel)
{
    // R1 lies on U1.3's lane with nothing in line beside it, so its row is above, the side of U1.2. U1.2
    // has no part but a long net name: its label, on its stub's end and leaning up, runs past where R1 wants
    // to be. The row may not lie on that label (A7): R1 stands past it, or off its lane, never under it.
    TidyCase tidy;
    tidy.Connect("A_LONG_NAME_OF_THE_NEIGHBOUR", {P("U1", "2")});
    const DrawResult result = ChipWithPartsInLine(tidy, {"3"}, false);
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
    std::vector<tidy_detail::Box> fields;
    for (const DrawnItem& item : Of(layout, DrawnKind::k_Field)) {
        if (item.owner == "R1") {
            fields.push_back(BoxOf(tidy, item));
        }
    }
    ASSERT_EQ(fields.size(), 2U);
    for (const tidy_detail::Box& field : fields) {
        for (const DrawnItem& wire : Of(layout, DrawnKind::k_Wire)) {
            const tidy_detail::Box line{
                {std::min(wire.aNm.xNm, wire.bNm.xNm), std::min(wire.aNm.yNm, wire.bNm.yNm)},
                {std::max(wire.aNm.xNm, wire.bNm.xNm), std::max(wire.aNm.yNm, wire.bNm.yNm)}};
            const bool isCrossing = line.minNm.xNm <= field.maxNm.xNm && field.minNm.xNm <= line.maxNm.xNm &&
                                    line.minNm.yNm <= field.maxNm.yNm && field.minNm.yNm <= line.maxNm.yNm;
            EXPECT_FALSE(isCrossing) << "a field lies on the wire of " << wire.text;
        }
        for (const DrawnItem& label : Of(layout, DrawnKind::k_LocalLabel)) {
            EXPECT_FALSE(tidy_detail::Overlaps(field, BoxOf(tidy, label)))
                << "a field lies on " << label.text;
        }
    }
}

TEST(TidyFieldRowTest, TwoLyingPartsOnNeighbouringLanesAlongYStandAtOneDistanceOneRowLeftOneRight)
{
    // Test:Quad's top pins 8 and 7 are neighbours 2.54 mm apart, their lanes running up (along y). A8 places
    // R1 (on U1.8, the left one) first: no part in line beside it, so its row is on the left (the tie's
    // side). R2 (on U1.7) then has a part in line on the lane to its left within its length, so its row is on
    // the right, and it stands at R1's distance.
    TidyCase tidy;
    tidy.Add("U1", "Test:Quad");
    tidy.Add("R1", "Device:R");
    tidy.Add("R2", "Device:R");
    tidy.Connect("SIG1", {P("U1", "8"), P("R1", "1")});
    tidy.Connect("SIG2", {P("U1", "7"), P("R2", "1")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
    const PointNm left = EndOf(tidy, layout, P("R1", "1"));
    const PointNm right = EndOf(tidy, layout, P("R2", "1"));
    EXPECT_EQ(left.xNm, EndOf(tidy, layout, P("U1", "8")).xNm) << "R1 is not in line";
    EXPECT_EQ(right.xNm, EndOf(tidy, layout, P("U1", "7")).xNm) << "R2 is not in line";
    EXPECT_EQ(left.yNm, right.yNm) << "the two do not stand at one distance";
    const PartBoxes first = BoxesOf(tidy, layout, "R1");
    const PartBoxes second = BoxesOf(tidy, layout, "R2");
    ExpectOneRow(first, "R1");
    ExpectOneRow(second, "R2");
    EXPECT_LT(first.value.maxNm.xNm, first.body.minNm.xNm) << "R1's row is not left of it";
    EXPECT_GT(second.reference.minNm.xNm, second.body.maxNm.xNm) << "R2's row is not right of it";
}

// A lane of the block for FieldRowSide: from `from`, running `way`, with the spans of the parts in line on
// it.
tidy_detail::Lane LaneAt(const PointNm from, const Direction way,
                         std::vector<std::pair<std::int64_t, std::int64_t>> spans)
{
    tidy_detail::Lane lane;
    lane.fromNm = from;
    lane.way = way;
    lane.inLineSpans = std::move(spans);
    return lane;
}

TEST(TidyFieldRowTest, FieldRowSideTakesTheFreeSideAndAboveOrLeftOnATie)
{
    using tidy_detail::FieldRowSide;
    const std::int64_t pitch = 2 * k_gridNm;
    const std::vector<std::pair<std::int64_t, std::int64_t>> taken{{10 * k_gridNm, 14 * k_gridNm}};
    for (const Direction way : {Direction::k_Right, Direction::k_Up}) {
        const bool isAlongX = way == Direction::k_Right;
        const auto across = [isAlongX](const std::int64_t offset) {
            return isAlongX ? PointNm{0, offset} : PointNm{offset, 0};
        };
        const Direction before = isAlongX ? Direction::k_Up : Direction::k_Left;
        const Direction after = isAlongX ? Direction::k_Down : Direction::k_Right;
        const tidy_detail::Lane own = LaneAt(across(0), way, {});
        const auto side = [&](const bool isBeforeTaken, const bool isAfterTaken) {
            const std::vector<tidy_detail::Lane> lanes{
                own, LaneAt(across(-pitch), way, isBeforeTaken ? taken : decltype(taken){}),
                LaneAt(across(pitch), way, isAfterTaken ? taken : decltype(taken){})};
            return FieldRowSide(lanes, own, 12 * k_gridNm, 16 * k_gridNm);
        };
        EXPECT_EQ(side(false, false), before) << isAlongX;
        EXPECT_EQ(side(true, false), after) << isAlongX;
        EXPECT_EQ(side(false, true), before) << isAlongX;
        EXPECT_EQ(side(true, true), before) << isAlongX; // both taken: the tie's side
        // A part in line on a neighbouring lane but not within this part's span does not count.
        const std::vector<tidy_detail::Lane> apart{
            own, LaneAt(across(-pitch), way, {{20 * k_gridNm, 24 * k_gridNm}}),
            LaneAt(across(pitch), way, {})};
        EXPECT_EQ(FieldRowSide(apart, own, 12 * k_gridNm, 16 * k_gridNm), before) << isAlongX;
    }
}

} // namespace
