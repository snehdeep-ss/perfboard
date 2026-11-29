// M8b2-T8d (T2.11 rule 5d, the lead's rule of 2026-11-28): a changed net's power symbol made again at an old
// pin that does not fit the room the old one had is placed again like a label of rule 5b; a changed part's
// fields that fit neither where they stand nor at A6's places take the next free place of A6's list; a kept
// power net's longer Value text has its symbol placed again the same way, or the refusal says why not. On the
// live pages of PowerRoomSupport.hpp: P1's power pin 1 points up (+3V3 made again by A13); P1's pin 2, far to
// the right, has its no-connect mark made again too, and that mark must stay as it is; a part X1 holds the
// fields that stand in the way. Nothing kept may change. The search's own tests (a bent stub, a box rounded
// out over the stub's end) are in StepPowerRoomSearchTest.cpp.

#include "PowerRoomSupport.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic;                          // NOLINT(google-build-using-namespace)
using namespace perfboard::schematic::tidy_detail;             // NOLINT(google-build-using-namespace)
using namespace perfboard::schematic::tidy_detail::power_room; // NOLINT(google-build-using-namespace)

// The A13 symbol's body is met by a field beside the lane (it holds no lane point): the symbol goes further
// out along the lane on a longer straight stub (one step), pointing across away from the field (A13's ways
// in its order); nothing kept changes, and P1.2's no-connect mark stays as it was made.
TEST(StepPowerRoomTest, APowerSymbolThatDoesNotFitIsPlacedFurtherOut)
{
    LivePage page = Page();
    const Box body = PowerBodyBoxNm("+3V3", StubEnd(), Direction::k_Up);
    const Box beside{{StubEnd().xNm + 1, body.minNm.yNm}, {body.maxNm.xNm + k_gridNm, body.maxNm.yNm}};
    page.kept = {TextField("X1", "Value", beside)};
    const std::vector<DrawnItem> kept = page.kept;
    page.remade = PowerItems();
    page.remade.push_back(NoConnectItems().front());
    const std::optional<SchErrorInfo> refusal = CheckRemade(Inputs(), page, OwnItems());
    ASSERT_FALSE(refusal.has_value()) << refusal.value_or(SchErrorInfo{}).message;
    EXPECT_EQ(page.kept, kept) << "nothing kept moves";
    EXPECT_NE(std::ranges::find(page.remade, NoConnectItems().front()), page.remade.end())
        << "the other pin's item made again stays as it was made";
    const DrawnItem* symbol = SymbolOf(page.remade);
    ASSERT_NE(symbol, nullptr);
    EXPECT_EQ(symbol->aNm.xNm, PowerPinEnd().xNm) << "on the pin's lane";
    EXPECT_LT(symbol->aNm.yNm, StubEnd().yNm) << "further out than A13's place";
    EXPECT_EQ(symbol->direction, Direction::k_Left)
        << "A13's order: the nearest length first, with the first way free there (up, then across)";
    EXPECT_FALSE(Overlaps(PowerBodyBoxNm("+3V3", symbol->aNm, symbol->direction), beside));
    const auto wires = std::ranges::count(page.remade, DrawnKind::k_Wire, &DrawnItem::kind);
    EXPECT_EQ(wires, 1) << "one straight stub";
    EXPECT_NE(std::ranges::find_if(page.remade,
                                   [&](const DrawnItem& item) {
                                       return item.kind == DrawnKind::k_Wire && item.aNm == symbol->aNm &&
                                              item.bNm == PowerPinEnd();
                                   }),
              page.remade.end())
        << "the stub runs from the symbol to the pin's end";
    EXPECT_EQ(page.remade.size(), PowerItems().size() + NoConnectItems().size());
}

// B929 item 1 (M8b2-T8f): a part's fields checked after a power pin are not kept as "can never move" while
// that pin is placed again, as rule 5d moves fields too. X1's fields stand on P1.1's lane one step past A13's
// place, where the symbol goes when that place is taken (the test above): the symbol takes it, and X1's
// fields, met by it in their turn, take their second form (every field at its A6 place). With X1's fields
// held as fixed, the symbol would go a step further and X1's fields would stay.
TEST(StepPowerRoomTest, ALaterPartsFieldsDoNotHoldAPlaceTheyMayLeave)
{
    LivePage page = Page();
    const Box body = PowerBodyBoxNm("+3V3", StubEnd(), Direction::k_Up);
    page.kept = {
        TextField("X1", "Value",
                  Box{{StubEnd().xNm + 1, body.minNm.yNm}, {body.maxNm.xNm + k_gridNm, body.maxNm.yNm}})};
    const PointNm next = Step(StubEnd(), Direction::k_Up, k_gridNm);
    const std::int64_t quarterNm = k_gridNm / 4;
    const DrawnItem standing =
        TextField("X1", "Reference",
                  Box{{next.xNm - quarterNm, next.yNm - quarterNm}, {next.xNm + quarterNm, next.yNm}});
    const PointNm far = Step(PowerPinEnd(), Direction::k_Right, 20 * k_gridNm);
    const DrawnItem byA6 =
        TextField("X1", "Reference", Box{far, {far.xNm + (3 * k_gridNm), far.yNm + quarterNm}});
    page.remade = PowerItems();
    page.remade.push_back(standing);
    const std::map<PinRef, std::vector<DrawnItem>> own{{PinRef{"P1", "1"}, PowerItems()},
                                                       {PinRef{"X1", std::string(k_fields)}, {standing}},
                                                       {PinRef{"X1", std::string(k_fieldsByA6)}, {byA6}}};
    const std::optional<SchErrorInfo> refusal = CheckRemade(Inputs(), page, own);
    ASSERT_FALSE(refusal.has_value()) << refusal.value_or(SchErrorInfo{}).message;
    const DrawnItem* symbol = SymbolOf(page.remade);
    ASSERT_NE(symbol, nullptr);
    EXPECT_EQ(symbol->aNm, next) << "the place X1's fields held while they could still move";
    EXPECT_EQ(std::ranges::find(page.remade, standing), page.remade.end()) << "X1's fields left it";
    EXPECT_NE(std::ranges::find(page.remade, byA6), page.remade.end()) << "for their A6 places";
}

// Fields beside the lane on both sides and over it: no place within reach. Refused SHEET_FULL with why, and
// nothing changes.
TEST(StepPowerRoomTest, APowerSymbolWithNoPlaceIsRefusedWithWhy)
{
    LivePage page = Page();
    const std::int64_t gapNm = k_gridNm / 4;
    page.kept = {TextField("X1", "A",
                           Box{{PowerPinEnd().xNm - k_farNm, StubEnd().yNm - k_farNm},
                               {PowerPinEnd().xNm + k_farNm, StubEnd().yNm - gapNm}}),
                 TextField("X1", "B",
                           Box{{PowerPinEnd().xNm - k_farNm, StubEnd().yNm - gapNm},
                               {PowerPinEnd().xNm - gapNm, PowerPinEnd().yNm + k_farNm}}),
                 TextField("X1", "C",
                           Box{{PowerPinEnd().xNm + gapNm, StubEnd().yNm - gapNm},
                               {PowerPinEnd().xNm + k_farNm, PowerPinEnd().yNm + k_farNm}})};
    page.remade = PowerItems();
    const std::vector<DrawnItem> remade = page.remade;
    const std::map<PinRef, std::vector<DrawnItem>> own{{PinRef{"P1", "1"}, PowerItems()}};
    const std::optional<SchErrorInfo> refusal = CheckRemade(Inputs(), page, own);
    ASSERT_TRUE(refusal.has_value());
    const SchErrorInfo why = refusal.value_or(SchErrorInfo{});
    EXPECT_EQ(why.code, "SHEET_FULL");
    EXPECT_EQ(
        why.message,
        R"(pin P1.1 on the page of sheet "s" is drawn again for its change, and what it shows now )"
        "(its power symbol or flag, or its fields) does not fit the room it had: its power symbol meets "
        "the field X1.A; not placed elsewhere: the wiring search reaches no free place for its power "
        "symbol and its Value text from the pin");
    EXPECT_EQ(page.remade, remade) << "a refusal changes nothing";
}

// B923 (M8b2-T8e): rule 5d takes exactly one power symbol with its one Value; anything more is not its.
TEST(StepPowerRoomTest, OnlyOnePowerSymbolWithItsValueIsPlacedAgain)
{
    const PinPlace pin = Page().oldParts.front().pins.front();
    EXPECT_TRUE(IsOnePowerSymbol(pin, PowerItems()));
    std::vector<DrawnItem> two = PowerItems();
    two.push_back(*SymbolOf(PowerItems()));
    EXPECT_FALSE(IsOnePowerSymbol(pin, two)) << "two symbols";
    std::vector<DrawnItem> flagged = PowerItems();
    DrawnItem flag = *SymbolOf(PowerItems());
    flag.kind = DrawnKind::k_PwrFlag;
    flagged.push_back(flag);
    EXPECT_FALSE(IsOnePowerSymbol(pin, flagged)) << "a PWR_FLAG";
}

// A part lying (its pins along x, more than 2): its Reference's A6 place (above it) is taken, so it takes
// the next place of A6's list, one step further up at a time; its Value keeps A6's place. With every place
// of the list taken: none.
TEST(StepPowerRoomTest, FieldsTakeTheNextFreePlaceOfA6sList)
{
    LivePage page = Page();
    PartDrawing& part = page.oldParts.front();
    part.pinsBoxes.emplace(1, Box{{PowerPinEnd().xNm - (4 * k_gridNm), PowerPinEnd().yNm},
                                  {PowerPinEnd().xNm + (4 * k_gridNm), PowerPinEnd().yNm + (2 * k_gridNm)}});
    const PointNm far = Step(PowerPinEnd(), Direction::k_Right, 30 * k_gridNm);
    const Box referenceBox{{far.xNm, far.yNm - (2 * k_gridNm)},
                           {far.xNm + (3 * k_gridNm), far.yNm - k_gridNm}};
    const Box valueBox{{far.xNm, far.yNm + k_gridNm}, {far.xNm + (3 * k_gridNm), far.yNm + (2 * k_gridNm)}};
    const std::vector<DrawnItem> byA6{TextField("P1", "Reference", referenceBox),
                                      TextField("P1", "Value", valueBox)};
    page.kept = {TextField("X1", "Value", referenceBox)};
    const std::vector<DrawnItem> placed =
        PlaceFieldsAgain(page, part, false, byA6).value_or(std::vector<DrawnItem>{});
    ASSERT_EQ(placed.size(), std::size_t{2}) << "both placed";
    EXPECT_EQ(placed.at(0).aNm.xNm, referenceBox.minNm.xNm);
    EXPECT_LE(placed.at(0).bNm.yNm, referenceBox.minNm.yNm) << "moved up past the field in the way";
    EXPECT_EQ(placed.at(1), byA6.at(1)) << "the Value keeps A6's place";
    page.kept.push_back(TextField(
        "X1", "Wall", Box{{referenceBox.minNm.xNm, referenceBox.minNm.yNm - k_farNm}, referenceBox.maxNm}));
    EXPECT_FALSE(PlaceFieldsAgain(page, part, false, byA6).has_value());
}

// B923 (M8b2-T8e): A6's third field stands one row under where the one before landed. The Value's A6 place
// is taken, so it goes one step down; the third field, whose own A6 place is free, goes down as far.
TEST(StepPowerRoomTest, AThirdFieldStandsOneRowUnderWhereTheValueLanded)
{
    LivePage page = Page();
    PartDrawing& part = page.oldParts.front();
    part.pinsBoxes.emplace(1, Box{{PowerPinEnd().xNm - (4 * k_gridNm), PowerPinEnd().yNm},
                                  {PowerPinEnd().xNm + (4 * k_gridNm), PowerPinEnd().yNm + (2 * k_gridNm)}});
    const PointNm far = Step(PowerPinEnd(), Direction::k_Right, 30 * k_gridNm);
    const auto row = [&far](const std::int64_t topNm) {
        return Box{{far.xNm, far.yNm + topNm}, {far.xNm + (3 * k_gridNm), far.yNm + topNm + (k_gridNm / 2)}};
    };
    const std::vector<DrawnItem> byA6{TextField("P1", "Reference", row(-2 * k_gridNm)),
                                      TextField("P1", "Value", row(k_gridNm)),
                                      TextField("P1", "MPN", row(k_gridNm + k_fieldRowNm))};
    page.kept = {TextField(
        "X1", "Value",
        Box{{far.xNm, far.yNm + k_gridNm}, {far.xNm + (3 * k_gridNm), far.yNm + k_gridNm + (k_gridNm / 4)}})};
    const std::vector<DrawnItem> placed =
        PlaceFieldsAgain(page, part, false, byA6).value_or(std::vector<DrawnItem>{});
    ASSERT_EQ(placed.size(), std::size_t{3});
    EXPECT_EQ(placed.at(0), byA6.at(0));
    EXPECT_EQ(placed.at(1).aNm.yNm - byA6.at(1).aNm.yNm, k_gridNm) << "the Value one step down";
    EXPECT_EQ(placed.at(2).aNm.yNm - byA6.at(2).aNm.yNm, k_gridNm) << "the third field as far down";
    EXPECT_EQ(placed.at(2).aNm.yNm - placed.at(1).aNm.yNm, k_fieldRowNm) << "one row under the Value";
}

// A kept power net renamed to a longer name (T2.11 rule 5's "a power net that stays a power net"): P1.1's
// symbol stays on its lone stub; the Value grown with the name meets a field. NetChanges for it.
NetChanges Renamed()
{
    NetChanges changes;
    changes.retexted.emplace("+3V3", "+3V3_LONGER_NAME");
    return changes;
}

LivePage RenamedPage()
{
    LivePage page = Page();
    page.kept = PowerItems("+3V3_LONGER_NAME");
    const Box value{page.kept.back().aNm, page.kept.back().bNm};
    page.kept.push_back(TextField("X1", "Value",
                                  Box{{value.maxNm.xNm - (k_gridNm / 2), value.minNm.yNm},
                                      {value.maxNm.xNm + k_gridNm, value.maxNm.yNm}}));
    return page;
}

// CheckRetexted -> rule 5d (B923 item 1): the symbol and its Value are placed again with the new text; the
// stub, symbol and Value leave the kept items, the new ones are made again; the field in the way stays.
TEST(StepPowerRoomTest, AKeptPowerNetsLongerValueHasItsSymbolPlacedAgain)
{
    LivePage page = RenamedPage();
    const DrawnItem field = page.kept.back();
    const NetChanges changes = Renamed();
    StepInputs step;
    step.changes = &changes;
    const std::optional<SchErrorInfo> refusal = CheckRetexted(Inputs(), step, page);
    ASSERT_FALSE(refusal.has_value()) << refusal.value_or(SchErrorInfo{}).message;
    EXPECT_EQ(page.kept, std::vector<DrawnItem>{field}) << "only the field in the way is still kept";
    const DrawnItem* symbol = SymbolOf(page.remade);
    ASSERT_NE(symbol, nullptr);
    EXPECT_EQ(symbol->text, "+3V3_LONGER_NAME");
    EXPECT_NE(symbol->aNm, StubEnd()) << "placed elsewhere";
}

// B923 items 3 and 4: a PWR_FLAG on the pin's stub makes the symbol not rule 5d's, and the refusal says that
// reason alone.
TEST(StepPowerRoomTest, AKeptPowerSymbolWithAFlagIsRefusedSayingSo)
{
    LivePage page = RenamedPage();
    DrawnItem flag = *SymbolOf(PowerItems("+3V3_LONGER_NAME"));
    flag.kind = DrawnKind::k_PwrFlag;
    flag.aNm = Step(PowerPinEnd(), Direction::k_Up, k_gridNm);
    flag.direction = Direction::k_Right;
    page.kept.push_back(flag);
    const std::vector<DrawnItem> kept = page.kept;
    const NetChanges changes = Renamed();
    StepInputs step;
    step.changes = &changes;
    const std::optional<SchErrorInfo> refusal = CheckRetexted(Inputs(), step, page);
    ASSERT_TRUE(refusal.has_value());
    EXPECT_EQ(refusal.value_or(SchErrorInfo{}).message,
              R"(the power symbol of net "+3V3_LONGER_NAME" at P1.power 1 on the page of sheet "s" shows a )"
              R"(name that does not fit where it stands: the "name too long for its room" case; not placed )"
              "elsewhere: a PWR_FLAG stands on its pin's stub with it, and only a power symbol standing "
              "alone is placed elsewhere");
    EXPECT_EQ(page.kept, kept) << "a refusal changes nothing";
}

} // namespace
