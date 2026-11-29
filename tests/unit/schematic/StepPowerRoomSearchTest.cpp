// T2.11 rule 5d's search (M8b2-T8e; BACKLOG B919 and B923 items 1 and 2), on the live pages of
// PowerRoomSupport.hpp: P1's power pin 1 points up, its A13 symbol at the stub's end meets a field over the
// pin's lane, so no place further out on the lane is free and the search must leave the stub's end sideways
// (SpotTests::leaves: the stub bends at its end). In the first page the field's box lies on the grid, so the
// router's grid closes what the box does; in the second its edges lie between grid points, and the grid,
// which rounds a text box out (T2.8 rule 2), closes the stub's end and every point round it while the box as
// it is leaves the stub's end and its sides free (IO's C2.1 and R2.Value): the search must start all the
// same. And the symbol's own Value text never lies on its own wire.

#include "PowerRoomSupport.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <vector>

namespace {

using namespace perfboard::schematic;                          // NOLINT(google-build-using-namespace)
using namespace perfboard::schematic::tidy_detail;             // NOLINT(google-build-using-namespace)
using namespace perfboard::schematic::tidy_detail::power_room; // NOLINT(google-build-using-namespace)

// Rule 5d on the page with `blocker` kept: P1.1's items placed again, or the refusal's message.
struct Placed
{
    std::vector<DrawnItem> items;
    std::optional<SchErrorInfo> refusal;
};
Placed PlaceWith(const Box& blocker)
{
    LivePage page = Page();
    page.kept = {TextField("X1", "Value", blocker)};
    page.remade = PowerItems();
    Placed placed;
    placed.refusal = CheckRemade(Inputs(), page, {{PinRef{"P1", "1"}, PowerItems()}});
    placed.items = page.remade;
    return placed;
}

// What every bent placement must show: the symbol off the lane, the first wire on the stub from the pin's end
// to its end and on straight no further (it bends there), the field's box clear of the symbol and its Value,
// and nothing of it on its own wire.
void ExpectBentAtTheStubsEnd(const Placed& placed, const Box& blocker)
{
    ASSERT_FALSE(placed.refusal.has_value()) << placed.refusal.value_or(SchErrorInfo{}).message;
    const DrawnItem* symbol = SymbolOf(placed.items);
    ASSERT_NE(symbol, nullptr);
    EXPECT_NE(symbol->aNm.xNm, PowerPinEnd().xNm) << "off the pin's lane";
    const auto stub = std::ranges::find_if(placed.items, [](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Wire && (item.aNm == PowerPinEnd() || item.bNm == PowerPinEnd());
    });
    ASSERT_NE(stub, placed.items.end());
    EXPECT_TRUE(stub->aNm == StubEnd() || stub->bNm == StubEnd()) << "the stub bends at its own end";
    EXPECT_GE(std::ranges::count(placed.items, DrawnKind::k_Wire, &DrawnItem::kind), 2);
    for (const DrawnItem& item : placed.items) {
        if (item.kind == DrawnKind::k_Field) {
            EXPECT_FALSE(Overlaps(Box{item.aNm, item.bNm}, blocker)) << "its Value clear of the field";
        }
    }
    EXPECT_FALSE(Overlaps(PowerBodyBoxNm("+3V3", symbol->aNm, symbol->direction), blocker));
    EXPECT_FALSE(IsValueOnOwnWires(placed.items));
}

// B923 item 1: a field over the lane, its box on the grid (half a step either side of the lane, from one step
// above the stub's end up): the lane is closed, the stub's sides are free; the symbol is reached by a wire
// that leaves the stub's end sideways.
TEST(StepPowerRoomSearchTest, AStubBendsAtItsEndWhenTheWayOnIsClosed)
{
    const Box blocker{{StubEnd().xNm - (k_gridNm / 2), StubEnd().yNm - k_farNm},
                      {StubEnd().xNm + (k_gridNm / 2), StubEnd().yNm - k_gridNm}};
    ExpectBentAtTheStubsEnd(PlaceWith(blocker), blocker);
}

// B919: a field whose box ends a quarter step above the stub's end and a tenth of a step left of the lane,
// reaching far right. Rounded out on the grid it closes the stub's end and both its sides; as it is, it
// leaves them free. The search starts there all the same and finds its way out to the left.
TEST(StepPowerRoomSearchTest, ABoxRoundedOutOverTheStubsEndDoesNotStopTheSearch)
{
    const Box blocker{{StubEnd().xNm - (k_gridNm / 10), StubEnd().yNm - k_farNm},
                      {StubEnd().xNm + k_farNm, StubEnd().yNm - (k_gridNm / 4)}};
    const Placed placed = PlaceWith(blocker);
    ExpectBentAtTheStubsEnd(placed, blocker);
    const DrawnItem* symbol = SymbolOf(placed.items);
    ASSERT_NE(symbol, nullptr);
    EXPECT_LT(symbol->aNm.xNm, PowerPinEnd().xNm) << "out to the left, where the field is not";
}

// multichannel_mixer's C4.2 (M8b2-T8e): a part whose body box reaches past its own pin's end (A3: the box
// holds the pins with a margin), here one step past the stub's end, and fields at both sides of the stub's
// end and over the lane after that. The stub's way out of its own body is opened along its lane, so the
// search leaves its own body straight on and bends after it.
TEST(StepPowerRoomSearchTest, AStubThatEndsInsideItsOwnPartsBodyFindsItsWayOut)
{
    LivePage page = Page();
    const std::int64_t xNm = StubEnd().xNm;
    const std::int64_t yNm = StubEnd().yNm;
    page.oldParts.front().bodyBoxes[1] = Box{{xNm - (k_gridNm / 2), yNm - k_gridNm},
                                             {xNm + (k_gridNm / 2), PowerPinEnd().yNm + (4 * k_gridNm)}};
    page.kept = {
        TextField("X1", "Over",
                  Box{{xNm - (k_gridNm / 2), yNm - k_farNm}, {xNm + (k_gridNm / 2), yNm - (2 * k_gridNm)}}),
        TextField("X1", "Left", Box{{xNm - k_farNm, yNm}, {xNm - k_gridNm, yNm + (k_gridNm / 2)}}),
        TextField("X1", "Right", Box{{xNm + k_gridNm, yNm}, {xNm + k_farNm, yNm + (k_gridNm / 2)}})};
    page.remade = PowerItems();
    const std::optional<SchErrorInfo> refusal =
        CheckRemade(Inputs(), page, {{PinRef{"P1", "1"}, PowerItems()}});
    ASSERT_FALSE(refusal.has_value()) << refusal.value_or(SchErrorInfo{}).message;
    const DrawnItem* symbol = SymbolOf(page.remade);
    ASSERT_NE(symbol, nullptr);
    EXPECT_NE(symbol->aNm.xNm, xNm) << "off the pin's lane, past its own body";
    EXPECT_NE(std::ranges::find_if(page.remade,
                                   [&](const DrawnItem& item) {
                                       return item.kind == DrawnKind::k_Wire &&
                                              (item.aNm == PointNm{xNm, yNm - k_gridNm} ||
                                               item.bNm == PointNm{xNm, yNm - k_gridNm});
                                   }),
              page.remade.end())
        << "its wire goes on straight to the first point out of its own body and bends there";
}

// B923 item 2: the symbol's Value text on its own wire is found (the canvas sees the candidate's items as
// one), its edge alone is not.
TEST(StepPowerRoomSearchTest, AValueTextOnItsOwnWireIsFound)
{
    std::vector<DrawnItem> items = PowerItems();
    EXPECT_FALSE(IsValueOnOwnWires(items)) << "A13's own drawing";
    DrawnItem& value = items.back();
    const PointNm middle = Step(PowerPinEnd(), Direction::k_Up, k_gridNm);
    value.aNm = {middle.xNm - k_gridNm, middle.yNm - (k_gridNm / 4)};
    value.bNm = {middle.xNm + k_gridNm, middle.yNm + (k_gridNm / 4)};
    EXPECT_TRUE(IsValueOnOwnWires(items)) << "across the stub";
    value.aNm = {PowerPinEnd().xNm, middle.yNm - (k_gridNm / 4)};
    value.bNm = {PowerPinEnd().xNm + k_gridNm, middle.yNm + (k_gridNm / 4)};
    EXPECT_FALSE(IsValueOnOwnWires(items)) << "its edge on the stub only";
}

} // namespace
