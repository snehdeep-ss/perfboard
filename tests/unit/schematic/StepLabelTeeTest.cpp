// M8b2-T8f (T2.11 rule 5e, the lead's rule of 2026-11-28; BACKLOG B911): a changed net's label at a lane's
// attach pin that does not fit, which rules 5b and 5c could not help, is carried by a short new stub of its
// own net that tees off its own lane past its part's body, one or more rows aside, with a junction. On a page
// made by hand, as in the fair runs' cases: U1's pin J4 points left, its net DIG runs on a lane 15 steps to
// SW2's pin 1, DIG's global label stands at U1.J4's end; a field of another part lies under the lane (the
// neighbour's label box in the fair runs), so only the rows above are free. A stand-in for the page's check
// names DIG's label while it stands at U1.J4's end, and always one old finding of another net. And B929 item
// 2: a tee in a room is the label's fault only when its room grew with the change.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/TidyBlocks.hpp"
#include "perfboard/schematic/TidyLayout.hpp"
#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/TidyStep.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic;              // NOLINT(google-build-using-namespace): many types
using namespace perfboard::schematic::tidy_detail; // NOLINT(google-build-using-namespace): the same

constexpr std::int32_t k_laneSteps = 15; // from U1.J4 to SW2.1

PointNm PinEnd()
{
    return PointNm{k_pageAreaMinNm.xNm + (100 * k_gridNm), k_pageAreaMinNm.yNm + (60 * k_gridNm)};
}

// A point `steps` out along the lane (to the left) and `rows` down from U1.J4's end (up for fewer than 0).
PointNm At(const std::int32_t steps, const std::int32_t rows)
{
    return PointNm{PinEnd().xNm - (steps * k_gridNm), PinEnd().yNm + (rows * k_gridNm)};
}

FindingLabel Named()
{
    return FindingLabel{"DIG", "U1.J4"};
}

PinPlace Pin(const std::string& refdes, const std::string& number, const PointNm at, const Direction outward)
{
    PinPlace pin;
    pin.pin = PinRef{refdes, number};
    pin.atNm = at;
    pin.outward = outward;
    pin.net = "DIG";
    pin.kind = PinKind::k_Room;
    pin.labelSteps = 0;
    pin.roomSteps = k_laneSteps + 1; // the whole lane lies in the room, as in 6 of the 7 cases
    return pin;
}

// U1 (its body to the right of J4's end) and SW2 (its body past the lane's far end).
PageDrawing Page()
{
    PageDrawing drawing;
    PartDrawing chip;
    chip.refdes = "U1";
    chip.pins = {Pin("U1", "J4", PinEnd(), Direction::k_Left)};
    chip.bodyBoxes.emplace(1, Box{At(0, -10), At(-10, 10)});
    drawing.parts.push_back(chip);
    PartDrawing sw;
    sw.refdes = "SW2";
    PinPlace end = Pin("SW2", "1", At(k_laneSteps, 0), Direction::k_Right);
    end.kind = PinKind::k_Joined;
    sw.pins = {end};
    sw.bodyBoxes.emplace(1, Box{At(k_laneSteps + 5, -2), At(k_laneSteps, 2)});
    drawing.parts.push_back(sw);
    return drawing;
}

DrawnItem Field(const std::string& name, const Box& box)
{
    DrawnItem field;
    field.kind = DrawnKind::k_Field;
    field.owner = "X1";
    field.pin = name;
    field.text = name;
    field.aNm = box.minNm;
    field.bNm = box.maxNm;
    return field;
}

// The lane, DIG's global label at U1.J4's end, and X1's field under the lane (half a row under it to 8 rows
// down, from U1's body out past every tee within reach).
std::vector<DrawnItem> Items()
{
    DrawnItem label;
    label.kind = DrawnKind::k_GlobalLabel;
    label.owner = "U1";
    label.pin = "J4";
    label.text = "DIG";
    label.aNm = PinEnd();
    label.direction = Direction::k_Left;
    const Box under{{At(k_labelFreePlaceSteps + 5, 0).xNm, PinEnd().yNm + (k_gridNm / 2)}, At(0, 8)};
    return {WireItem("", "DIG", PinEnd(), At(k_laneSteps, 0)), label, Field("Under", under)};
}

// The stand-in check: DIG's label while it stands at U1.J4's end, and an old finding of another net.
PageCheck CheckOf()
{
    return [](const std::vector<DrawnItem>& items) {
        std::vector<WiringFinding> found{WiringFinding{"x", "an old finding", {"ZZ"}, {}}};
        const bool isAtPin = std::ranges::any_of(items, [](const DrawnItem& item) {
            return item.kind == DrawnKind::k_GlobalLabel && item.text == "DIG" && item.aNm == PinEnd();
        });
        if (isAtPin) {
            found.push_back(
                WiringFinding{"box_overlap", "DIG's label and the neighbour's", {"DIG"}, {Named()}});
        }
        std::ranges::sort(found);
        return found;
    };
}

const DrawnItem* LabelOf(const std::vector<DrawnItem>& items)
{
    const auto found = std::ranges::find(items, DrawnKind::k_GlobalLabel, &DrawnItem::kind);
    return found == items.end() ? nullptr : &*found;
}

bool HasWire(const std::vector<DrawnItem>& items, const PointNm a, const PointNm b)
{
    return std::ranges::any_of(items, [&](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Wire && item.text == "DIG" &&
               ((item.aNm == a && item.bNm == b) || (item.aNm == b && item.bNm == a));
    });
}

TEST(StepLabelTeeTest, ALanesLabelIsTeedOffItsLaneOneOrMoreRowsAside)
{
    std::vector<DrawnItem> items = Items();
    const TeeRoom room = TeeOffWires(Page(), PageSize::k_A3, {Named()}, CheckOf(), items);
    ASSERT_EQ(room.teed.size(), std::size_t{1});
    EXPECT_TRUE(room.notTeed.empty());
    const LabelTeed& teed = room.teed.front();
    EXPECT_EQ(teed.net, "DIG");
    EXPECT_EQ(teed.pin, "U1.J4");
    EXPECT_EQ(teed.stepsOut, 1) << "the nearest point past U1's body";
    EXPECT_GE(teed.rowsAside, 1);
    EXPECT_LE(teed.rowsAside, k_labelStaggerRows);
    EXPECT_EQ(teed.reads, LabelReads::k_AwayFromItsPart) << "its text runs away from its part";
    const DrawnItem* label = LabelOf(items);
    ASSERT_NE(label, nullptr);
    const PointNm tee = At(1, 0);
    EXPECT_EQ(label->aNm, At(1, -teed.rowsAside)) << "above the lane: the rows under it are the field's";
    EXPECT_EQ(label->direction, Direction::k_Left);
    EXPECT_EQ(label->owner, "U1");
    EXPECT_EQ(label->pin, "J4");
    // The lane stays where it was, cut at the tee in KiCad's form; the new stub and the junction; X1's field
    // the same bytes.
    EXPECT_TRUE(HasWire(items, PinEnd(), tee));
    EXPECT_TRUE(HasWire(items, tee, At(k_laneSteps, 0)));
    EXPECT_TRUE(HasWire(items, tee, label->aNm));
    EXPECT_EQ(std::ranges::count(items, DrawnKind::k_Wire, &DrawnItem::kind), 3);
    EXPECT_TRUE(std::ranges::any_of(items, [&tee](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Junction && item.text == "DIG" && item.aNm == tee;
    }));
    EXPECT_NE(std::ranges::find(items, Items().back()), items.end());
    EXPECT_EQ(CheckOf()(items).size(), std::size_t{1}) << "only the old finding is left";
    EXPECT_EQ(
        LabelTeedNote(LabelTeed{"radio", "DIG", "U1.J4", 1, 2, LabelReads::k_AwayFromItsPart}),
        R"(to make room for the label of net "DIG" at pin U1.J4 on sheet radio, the label now stands on )"
        "a short stub of its own net, 2 row(s) aside, that tees off its wire 1 step(s) out from the pin, "
        "with a junction; nothing of another net, no part and no other wire moved");
}

// The review of M8b2-T8f: only the wire teed off may lie under the label's box. A stub of DIG's own net (a
// tap, 3 steps out, from one to two rows above the lane) lies where the nearest places would put the label's
// box: those places are not free, and the label goes where its box clears the stub.
TEST(StepLabelTeeTest, AnotherWireOfItsOwnNetUnderTheLabelMakesThePlaceNotFree)
{
    std::vector<DrawnItem> items = Items();
    items.push_back(WireItem("", "DIG", At(3, -1), At(3, -2)));
    const TeeRoom room = TeeOffWires(Page(), PageSize::k_A3, {Named()}, CheckOf(), items);
    ASSERT_EQ(room.teed.size(), std::size_t{1});
    const DrawnItem* label = LabelOf(items);
    ASSERT_NE(label, nullptr);
    const Box box = LabelBoxNm(true, "DIG", label->aNm, label->direction);
    for (const PointNm point : {At(3, -1), At(3, -2)}) {
        EXPECT_FALSE(Holds(box, point))
            << "the tap's stub lies under the label at " << room.teed.front().rowsAside << " row(s) aside";
    }
    EXPECT_GT(room.teed.front().rowsAside, 1) << "one row aside is no longer free";
}

// The same input gives the same bytes.
TEST(StepLabelTeeTest, TheTeeIsTheSameEveryTime)
{
    std::vector<DrawnItem> first = Items();
    std::vector<DrawnItem> second = Items();
    const TeeRoom one = TeeOffWires(Page(), PageSize::k_A3, {Named()}, CheckOf(), first);
    const TeeRoom two = TeeOffWires(Page(), PageSize::k_A3, {Named()}, CheckOf(), second);
    EXPECT_EQ(first, second);
    EXPECT_EQ(one.teed, two.teed);
    EXPECT_NE(first, Items()) << "it was teed";
}

// Fields over the lane too, up to every row within reach: no point has a free place. Refused with why, and
// nothing changes.
TEST(StepLabelTeeTest, ALabelWithNoFreePlaceAsideStaysWithWhy)
{
    std::vector<DrawnItem> items = Items();
    items.push_back(
        Field("Over", Box{At(k_labelFreePlaceSteps + 5, -8), {At(0, 0).xNm, PinEnd().yNm - (k_gridNm / 2)}}));
    const std::vector<DrawnItem> before = items;
    const TeeRoom room = TeeOffWires(Page(), PageSize::k_A3, {Named()}, CheckOf(), items);
    EXPECT_TRUE(room.teed.empty());
    EXPECT_EQ(room.notTeed, (std::map<FindingLabel, TeeNotPlaced>{{Named(), TeeNotPlaced::k_NoPlace}}));
    EXPECT_EQ(items, before);
    EXPECT_EQ(
        ToText(TeeNotPlaced::k_NoPlace),
        "no point of its wire past its part's body, within reach of the pin, has a free place for it one "
        "or more rows aside");
}

// A tee that cures the label but brings in a finding of its own is not kept (IsBetter): each free place is
// tried, at most k_labelPlaceTries, and the label stays where it was with the reason.
TEST(StepLabelTeeTest, ATeeThatAddsAFindingIsNotKept)
{
    const PageCheck base = CheckOf();
    std::int32_t checks = 0;
    const PageCheck check = [&base, &checks](const std::vector<DrawnItem>& drawn) {
        ++checks;
        std::vector<WiringFinding> found = base(drawn);
        if (std::ranges::any_of(drawn,
                                [](const DrawnItem& item) { return item.kind == DrawnKind::k_Junction; })) {
            found.push_back(WiringFinding{"x", "a new finding", {"YY"}, {}});
            std::ranges::sort(found);
        }
        return found;
    };
    std::vector<DrawnItem> items = Items();
    const TeeRoom room = TeeOffWires(Page(), PageSize::k_A3, {Named()}, check, items);
    EXPECT_TRUE(room.teed.empty());
    EXPECT_EQ(room.notTeed, (std::map<FindingLabel, TeeNotPlaced>{{Named(), TeeNotPlaced::k_FailsChecks}}));
    EXPECT_EQ(items, Items()) << "a tee not kept changes nothing";
    EXPECT_EQ(checks, 1 + k_labelPlaceTries) << "the page before, then each place tried";
}

// A label that does not stand at its pin's end (a lone pin's, at the end of its stub) is not this rule's.
TEST(StepLabelTeeTest, OnlyALabelAtItsPinsEndIsTeedOff)
{
    std::vector<DrawnItem> items = Items();
    items[1].aNm = At(2, 0);
    const std::vector<DrawnItem> before = items;
    const TeeRoom room = TeeOffWires(
        Page(), PageSize::k_A3, {Named()},
        [](const std::vector<DrawnItem>&) {
            return std::vector<WiringFinding>{
                WiringFinding{"box_overlap", "DIG's label", {"DIG"}, {Named()}}};
        },
        items);
    EXPECT_EQ(room.notTeed, (std::map<FindingLabel, TeeNotPlaced>{{Named(), TeeNotPlaced::k_NotOnItsWire}}));
    EXPECT_EQ(items, before);
}

// B929 item 2: a tee in a room is the room's label's fault only when that room is larger than before the
// change; one in a room that kept its size is our own (INTERNAL), as is any finding of no changed net.
TEST(StepLabelTeeTest, ATeeInARoomIsTheLabelsFaultOnlyWhenItsRoomGrew)
{
    NetChanges changes;
    changes.redrawn = {"DIG"};
    const WiringFinding tee{"tee_in_room", "3 exits meet in the room of U1.J4", {"DIG"}, {Named()}};
    EXPECT_EQ(OutgrownLabel(tee, changes, {"U1.J4"}), Named()) << "its room grew over the tee";
    EXPECT_FALSE(OutgrownLabel(tee, changes, {}).has_value()) << "its room kept its size";
    EXPECT_FALSE(OutgrownLabel(tee, changes, {"U1.K4"}).has_value()) << "another pin's room grew";
    const WiringFinding box{"box_overlap", "two labels", {"DIG"}, {Named()}};
    EXPECT_EQ(OutgrownLabel(box, changes, {}), Named()) << "every other kind as before";
    EXPECT_FALSE(OutgrownLabel(box, NetChanges{}, {}).has_value()) << "not a changed net's";
}

// A room `steps` lane points long from `at`, to the left, on net `net`.
PinRoom Room(const std::string& net, const PointNm at, const std::int32_t steps)
{
    PinRoom room{net, {}};
    for (std::int32_t step = 0; step < steps; ++step) {
        room.lanePointsNm.push_back(Step(at, Direction::k_Left, step * k_gridNm));
    }
    return room;
}

// B929 item 2 and the review of M8b2-T8f: a room grew over a tee only when it is longer than before, its part
// was drawn before, and each junction of its net on its lane stood there before the change (a tee of its own
// lane drawn before). A tee the step's own new wire drew in a room that grew stays our own fault.
TEST(StepLabelTeeTest, ARoomGrewOverATeeOnlyWhenTheTeeStoodThereBefore)
{
    const PointNm oldTee = At(20, 0);
    PageRooms before;
    before.rooms = {{"U1.J4", Room("DIG", PinEnd(), 18)}, {"U1.K4", Room("K", At(0, 2), 21)}};
    before.junctions = {{"DIG", oldTee}};
    PageRooms after = before;
    after.rooms["U1.J4"] = Room("DIG", PinEnd(), 22); // grew over the old tee
    after.rooms["U1.K4"] = Room("K", At(0, 2), 24);   // grew over a tee the step drew
    after.rooms["R9.2"] = Room("DIG", At(20, 8), 4);  // a new part's room
    after.rooms["U1.A1"] = Room("A", At(0, -8), 10);  // a room with no tee in it
    after.junctions = {{"DIG", oldTee}, {"K", At(22, 2)}, {"DIG", At(20, 8)}};
    EXPECT_EQ(GrownRooms(before, after, {"R9"}), (std::set<std::string>{"U1.J4"}));
    after.rooms["U1.J4"] = Room("DIG", PinEnd(), 18);
    EXPECT_EQ(GrownRooms(before, after, {"R9"}), (std::set<std::string>{})) << "the room kept its size";
}

} // namespace
