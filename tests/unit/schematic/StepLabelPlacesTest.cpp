// M8b2-T8b (T2.11 rule 5b, the lead's rule of 2026-11-28): the rule's steps and their order, on a page made
// by hand. One pin U1.1 points right; its net NET has a local label at the end of its stub, and the page's
// check (a stand-in for CheckLayoutPage) names that label while it stands there. A part X1 with no pins is a
// wall in front of the pin where a test needs one. Step 2 (out along the pin's lane, or at most
// k_labelStaggerRows rows aside, the text running outward) comes before step 3 (a free place within
// k_labelFreePlaceSteps of the pin), even when step 3 has a nearer place. A move is kept only when it brings
// in no finding of its own (IsBetter), and a place that failed is not tried again by the next step.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/RoutingGrid.hpp"
#include "perfboard/schematic/TidyBlocks.hpp"
#include "perfboard/schematic/TidyStep.hpp"
#include "perfboard/schematic/TidyStepRoom.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic;              // NOLINT(google-build-using-namespace): many types
using namespace perfboard::schematic::tidy_detail; // NOLINT(google-build-using-namespace): the same

constexpr std::int64_t k_halfStepNm = k_gridNm / 2;
// A wall's end, in half steps, past every step-2 place (k_placeScanSteps past the stub) and 10 steps more.
constexpr std::int64_t k_wallPastStepTwoHalves = std::int64_t{2} * (k_stubSteps + k_placeScanSteps + 10);
// The label the page's check names.
FindingLabel Named()
{
    return FindingLabel{"NET", "U1.1"};
}

// The pin's end: well inside A3's drawing area, room on every side.
PointNm PinEnd()
{
    return PointNm{k_pageAreaMinNm.xNm + (40 * k_gridNm), k_pageAreaMinNm.yNm + (90 * k_gridNm)};
}

// A point `x` and `y` half steps from the pin's end (y down).
PointNm Halves(const std::int64_t x, const std::int64_t y)
{
    return PointNm{PinEnd().xNm + (x * k_halfStepNm), PinEnd().yNm + (y * k_halfStepNm)};
}

PointNm StubEnd()
{
    return Halves(std::int64_t{2} * k_stubSteps, 0);
}

// The page: U1.1 (and X1's wall from 3.5 steps out to `wallEndHalves` half steps, 6.5 rows each side of
// the lane, when that is above 0).
PageDrawing PageWithWall(const std::int64_t wallEndHalves)
{
    PageDrawing drawing;
    PartDrawing chip;
    chip.refdes = "U1";
    PinPlace pin;
    pin.pin = PinRef{"U1", "1"};
    pin.atNm = PinEnd();
    pin.outward = Direction::k_Right;
    pin.net = "NET";
    pin.kind = PinKind::k_Room;
    pin.labelSteps = k_stubSteps;
    chip.pins.push_back(pin);
    drawing.parts.push_back(chip);
    if (wallEndHalves > 0) {
        PartDrawing wall;
        wall.refdes = "X1";
        wall.bodyBoxes.emplace(1, Box{Halves(7, -13), Halves(wallEndHalves, 13)});
        drawing.parts.push_back(wall);
    }
    return drawing;
}

// The items: the pin's stub and its label at the stub's end.
std::vector<DrawnItem> StubAndLabel()
{
    DrawnItem label;
    label.kind = DrawnKind::k_LocalLabel;
    label.owner = "U1";
    label.pin = "1";
    label.text = "NET";
    label.aNm = StubEnd();
    label.direction = Direction::k_Right;
    return {WireItem("", "NET", PinEnd(), StubEnd()), label};
}

// The label of NET in `items`.
LabelSpot LabelIn(const std::vector<DrawnItem>& items)
{
    const auto label = std::ranges::find(items, DrawnKind::k_LocalLabel, &DrawnItem::kind);
    EXPECT_NE(label, items.end());
    return label == items.end() ? LabelSpot{} : LabelSpot{label->aNm, label->direction};
}

// A finding of another net that is always there (so a kept move must keep it) and, while NET's label is at
// the end of its stub or `isAlwaysNamed`, one naming the label. Every place the label is checked at is put in
// `checked` (but the stub's end).
PageCheck CheckOf(std::vector<LabelSpot>& checked, const bool isAlwaysNamed)
{
    return [&checked, isAlwaysNamed](const std::vector<DrawnItem>& items) {
        std::vector<WiringFinding> found{WiringFinding{"x", "an old finding", {"ZZ"}, {}}};
        const LabelSpot at = LabelIn(items);
        if (at.atNm != StubEnd()) {
            checked.push_back(at);
        }
        if (at.atNm == StubEnd() || isAlwaysNamed) {
            found.push_back(WiringFinding{"box_overlap", "NET's label", {"NET"}, {Named()}});
        }
        std::ranges::sort(found);
        return found;
    };
}

struct Outcome
{
    LabelRoom room;
    LabelSpot label;
    std::vector<LabelSpot> checked;
};

Outcome MakeRoom(const std::int64_t wallEndHalves, const bool isAlwaysNamed = false)
{
    Outcome outcome;
    std::vector<DrawnItem> items = StubAndLabel();
    NetChanges changes;
    changes.redrawn = {"NET"};
    outcome.room = MakeRoomForLabels(PageWithWall(wallEndHalves), PageSize::k_A3, changes,
                                     CheckOf(outcome.checked, isAlwaysNamed), items);
    outcome.label = LabelIn(items);
    return outcome;
}

// Steps out from the pin's end and rows aside of its lane.
std::int64_t StepsOut(const LabelSpot& spot)
{
    return (spot.atNm.xNm - PinEnd().xNm) / k_gridNm;
}
std::int64_t RowsAside(const LabelSpot& spot)
{
    return std::abs(spot.atNm.yNm - PinEnd().yNm) / k_gridNm;
}

// A step-2 place: past the stub, on the lane or at most k_labelStaggerRows rows aside, the text outward.
bool IsStepTwoPlace(const LabelSpot& spot)
{
    return StepsOut(spot) > k_stubSteps && RowsAside(spot) <= k_labelStaggerRows &&
           spot.runs == Direction::k_Right;
}

TEST(StepLabelPlacesTest, StepTwosPlacesArePastTheStubAtMostTheStaggerRowsAsideTextOutwardNearestFirst)
{
    const PinPlace pin = PageWithWall(0).parts.front().pins.front();
    const std::vector<LabelSpot> spots = StaggerSpots(pin);
    ASSERT_FALSE(spots.empty());
    EXPECT_TRUE(std::ranges::all_of(spots, IsStepTwoPlace));
    EXPECT_TRUE(std::ranges::is_sorted(spots, {}, StepsOut)) << "nearest first, by the steps out";
    EXPECT_EQ(std::set<LabelSpot>(spots.begin(), spots.end()).size(), spots.size());
    for (const bool isOutward : {true, false}) {
        for (const LabelSpot& spot : NearSpots(pin, isOutward)) {
            EXPECT_LE(std::abs(StepsOut(spot)), k_labelFreePlaceSteps);
            EXPECT_LE(RowsAside(spot), k_labelFreePlaceSteps);
            EXPECT_EQ(spot.runs == pin.outward, isOutward) << "B913: the outward ones first, apart";
        }
    }
}

TEST(StepLabelPlacesTest, OnAFreePageStepTwoMovesTheLabelOutAlongItsLaneOrAside)
{
    const Outcome outcome = MakeRoom(0);
    EXPECT_EQ(outcome.room.moved, 1);
    EXPECT_TRUE(outcome.room.notMoved.empty());
    EXPECT_TRUE(IsStepTwoPlace(outcome.label))
        << StepsOut(outcome.label) << " out, " << RowsAside(outcome.label) << " aside";
}

// The wall closes every step-2 place up to 50 steps out; past it step 2 still reaches one (a long way round),
// while step 3 has nearer places (behind the wall's front, as the next test shows): step 2 wins.
TEST(StepLabelPlacesTest, StepTwoWinsOverANearerStepThreePlace)
{
    const Outcome stepTwo = MakeRoom(101);
    const Outcome stepThree = MakeRoom(k_wallPastStepTwoHalves);
    ASSERT_EQ(stepTwo.room.moved, 1);
    ASSERT_EQ(stepThree.room.moved, 1);
    EXPECT_TRUE(IsStepTwoPlace(stepTwo.label));
    EXPECT_GT(StepsOut(stepTwo.label), 50);
    EXPECT_LT(std::abs(StepsOut(stepThree.label)) + RowsAside(stepThree.label),
              StepsOut(stepTwo.label) + RowsAside(stepTwo.label))
        << "the step-3 place (free on both pages: the first page's wall is the smaller) is the nearer";
}

// The wall closes every step-2 place: step 3 puts the label at a free place within its reach, its text
// running outward (B913: those places first), and never over its own stub or pin end.
TEST(StepLabelPlacesTest, WithTheLaneClosedStepThreeTakesAFreePlaceNearThePin)
{
    const Outcome outcome = MakeRoom(k_wallPastStepTwoHalves);
    ASSERT_EQ(outcome.room.moved, 1);
    EXPECT_FALSE(IsStepTwoPlace(outcome.label)) << StepsOut(outcome.label) << " out";
    EXPECT_LE(std::abs(StepsOut(outcome.label)), k_labelFreePlaceSteps);
    EXPECT_LE(RowsAside(outcome.label), k_labelFreePlaceSteps);
    EXPECT_EQ(outcome.label.runs, Direction::k_Right) << "B913: the text runs outward";
    const PinPlace pin = PageWithWall(0).parts.front().pins.front();
    EXPECT_FALSE(CoversOwnPin(pin, StubAndLabel().back(), outcome.label));
}

// B913: a place whose label box lies over the pin's own stub or pin end is never a place.
TEST(StepLabelPlacesTest, APlaceOverItsOwnStubIsNoPlace)
{
    const PinPlace pin = PageWithWall(0).parts.front().pins.front();
    const DrawnItem label = StubAndLabel().back();
    EXPECT_TRUE(CoversOwnPin(pin, label, LabelSpot{Halves(-2, 0), Direction::k_Right}))
        << "behind the pin, running right over its end and stub";
    EXPECT_TRUE(CoversOwnPin(pin, label, LabelSpot{Halves(6, 0), Direction::k_Left}))
        << "past the stub's end, running back over it";
    EXPECT_FALSE(CoversOwnPin(pin, label, LabelSpot{Halves(6, 0), Direction::k_Right}));
    EXPECT_FALSE(CoversOwnPin(pin, label, LabelSpot{Halves(0, 6), Direction::k_Right}))
        << "three rows under the pin";
}

// A wall right at the end of the stub: no wire leaves it, so neither step reaches a place.
TEST(StepLabelPlacesTest, APinBoxedInIsNotMovedForNoPlace)
{
    std::vector<DrawnItem> items = StubAndLabel();
    PageDrawing drawing = PageWithWall(0);
    PartDrawing wall;
    wall.refdes = "X1";
    wall.bodyBoxes.emplace(1, Box{Halves(5, -100), Halves(300, 100)});
    drawing.parts.push_back(wall);
    NetChanges changes;
    changes.redrawn = {"NET"};
    std::vector<LabelSpot> checked;
    const LabelRoom room =
        MakeRoomForLabels(drawing, PageSize::k_A3, changes, CheckOf(checked, false), items);
    EXPECT_EQ(room.moved, 0);
    EXPECT_EQ(room.notMoved, (std::map<FindingLabel, LabelNotMoved>{{Named(), LabelNotMoved::k_NoPlace}}));
    EXPECT_EQ(items, StubAndLabel());
    EXPECT_TRUE(checked.empty());
}

// Every place fails the checks: each step tries k_labelPlaceTries places, step 3 none of step 2's, and the
// label stays with the reason that says so.
TEST(StepLabelPlacesTest, APlaceThatFailedIsNotTriedAgainByTheNextStep)
{
    const Outcome outcome = MakeRoom(0, true);
    EXPECT_EQ(outcome.room.moved, 0);
    EXPECT_EQ(outcome.room.notMoved,
              (std::map<FindingLabel, LabelNotMoved>{{Named(), LabelNotMoved::k_FailsChecks}}));
    EXPECT_EQ(outcome.label, (LabelSpot{StubEnd(), Direction::k_Right}));
    EXPECT_EQ(outcome.checked.size(), std::size_t{2} * k_labelPlaceTries);
    EXPECT_EQ(std::set<LabelSpot>(outcome.checked.begin(), outcome.checked.end()).size(),
              outcome.checked.size())
        << "a place was tried twice";
}

// B929 item 3 (M8b2-T8f): a wall narrower than a grid step stands across the lane between the stub's end and
// the next point, reaching 6.5 rows each side: X1's body box, which the router's grid does not see (it lies
// between grid points and holds none). No wire of the moved label may cross it, though the grid lets one
// through: the label is moved round it, or not at all.
TEST(StepLabelPlacesTest, NoNewWireCrossesABoxNarrowerThanAGridStep)
{
    const std::int64_t leftNm = StubEnd().xNm + ((3 * k_gridNm) / 10);
    const Box narrow{{leftNm, Halves(0, -13).yNm}, {leftNm + ((3 * k_gridNm) / 10), Halves(0, 13).yNm}};
    PageDrawing drawing = PageWithWall(0);
    PartDrawing wall;
    wall.refdes = "X1";
    wall.bodyBoxes.emplace(1, narrow);
    drawing.parts.push_back(wall);
    std::vector<DrawnItem> items = StubAndLabel();
    NetChanges changes;
    changes.redrawn = {"NET"};
    std::vector<LabelSpot> checked;
    const LabelRoom room =
        MakeRoomForLabels(drawing, PageSize::k_A3, changes, CheckOf(checked, false), items);
    const auto crosses = [&narrow](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Wire && std::min(item.aNm.xNm, item.bNm.xNm) <= narrow.maxNm.xNm &&
               std::max(item.aNm.xNm, item.bNm.xNm) >= narrow.minNm.xNm &&
               std::min(item.aNm.yNm, item.bNm.yNm) <= narrow.maxNm.yNm &&
               std::max(item.aNm.yNm, item.bNm.yNm) >= narrow.minNm.yNm;
    };
    EXPECT_TRUE(std::ranges::none_of(items, crosses)) << "moved: " << room.moved;
}

// MeetsAWall: along the whole wire, not only at its grid points; the pin's own body only off its own lane.
TEST(StepLabelPlacesTest, AWireMeetsAWallAnywhereAlongItButItsOwnWayOut)
{
    const PinPlace pin = PageWithWall(0).parts.front().pins.front();
    const std::int64_t leftNm = StubEnd().xNm + ((3 * k_gridNm) / 10);
    StartWalls walls;
    walls.others = {Box{{leftNm, Halves(0, -1).yNm}, {leftNm + (k_gridNm / 4), Halves(0, 1).yNm}}};
    EXPECT_TRUE(MeetsAWall(walls, pin, WireNm{StubEnd(), Halves(4 + (std::int64_t{2} * k_stubSteps), 0)}))
        << "across it, between two grid points";
    EXPECT_FALSE(MeetsAWall(walls, pin, WireNm{Halves(0, -4), Halves(20, -4)})) << "two rows above it";
    walls.others.clear();
    walls.ownBody = Box{Halves(-6, -4), Halves(std::int64_t{2} * (k_stubSteps + 2), 4)};
    EXPECT_FALSE(MeetsAWall(walls, pin, WireNm{StubEnd(), Halves(std::int64_t{2} * (k_stubSteps + 1), 0)}))
        << "straight on along its own lane, inside its own body";
    EXPECT_TRUE(MeetsAWall(walls, pin, WireNm{StubEnd(), Halves(std::int64_t{2} * k_stubSteps, 2)}))
        << "aside inside its own body";
}

// The review of M8b2-T8f: a place dropped because its wire crosses a wall is not said to fail the page's
// checks. A wall narrower than a grid step stands across every row past the stub's end (the grid does not see
// it); each place the search reaches lies past it, so each one's wire crosses it, uses up a try, and the
// reason says so in its own words.
TEST(StepLabelPlacesTest, APlaceWhoseWireCrossesAWallSaysSo)
{
    const PinPlace pin = PageWithWall(0).parts.front().pins.front();
    const std::int64_t leftNm = StubEnd().xNm + ((13 * k_gridNm) / 10);
    StartWalls walls;
    walls.others = {Box{{leftNm, Halves(0, -200).yNm}, {leftNm + (k_gridNm / 4), Halves(0, 200).yNm}}};
    std::vector<LabelSpot> spots;
    for (std::int64_t rows = 0; rows <= 2; ++rows) {
        spots.push_back(LabelSpot{Halves((std::int64_t{2} * k_stubSteps) + 8, 2 * rows), Direction::k_Right});
    }
    SpotTests tests;
    std::int32_t kept = 0;
    tests.quickLook = [](const LabelSpot&) { return true; };
    tests.isFree = [](const LabelSpot&) { return true; };
    tests.keep = [&kept](const LabelSpot&,
                         const std::vector<WireNm>&) -> std::optional<std::vector<DrawnItem>> {
        ++kept;
        return std::vector<DrawnItem>{};
    };
    LabelNotMoved why = LabelNotMoved::k_NoPlace;
    const std::optional<std::vector<DrawnItem>> placed =
        SearchPlaces(RoutingGrid(PageSize::k_A3), walls, "NET", pin, {SpotPass{spots, true}}, tests, why);
    EXPECT_FALSE(placed.has_value());
    EXPECT_EQ(kept, 0) << "no drawing whose wire crosses the wall is made";
    EXPECT_EQ(why, LabelNotMoved::k_WireMeetsAWall);
    EXPECT_EQ(ToText(why),
              "each place the wiring search reached for it has its wire cross a box of the page");
}

TEST(StepLabelPlacesTest, AMoveIsKeptOnlyWhenItBringsInNoFindingOfItsOwn)
{
    const WiringFinding named{"box_overlap", "NET's label", {"NET"}, {Named()}};
    const WiringFinding old{"x", "an old finding", {"ZZ"}, {}};
    const WiringFinding fresh{"x", "a new finding", {"YY"}, {}};
    EXPECT_TRUE(IsBetter({named, old}, {old}, Named()));
    EXPECT_TRUE(IsBetter({old, named}, {}, Named()));
    EXPECT_FALSE(IsBetter({named, old}, {fresh}, Named())) << "fewer, but one is new";
    EXPECT_FALSE(IsBetter({named, old, old}, {fresh, old}, Named())) << "fewer, but one is new";
    EXPECT_FALSE(IsBetter({named, old}, {named}, Named())) << "the label is still named";
    EXPECT_FALSE(IsBetter({named}, {named}, Named()));
    EXPECT_FALSE(IsBetter({named, old}, {old, old}, Named())) << "not fewer";
}

} // namespace
