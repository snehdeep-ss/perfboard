// The live pages made by hand that T2.11 rule 5d's tests share (M8b2-T8d; moved out of StepPowerRoomTest.cpp
// at M8b2-T8e when the search's tests got a file of their own): P1's power pin 1 at PowerPinEnd() points up,
// its net +3V3 made again by A13 (a stub of k_stubSteps, the symbol pointing up, its Value along it), its
// body under it; P1's pin 2, far to the right, is marked no-connect, and its mark is made again too. Test
// code only.
#pragma once

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyBlocks.hpp"
#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/TidyStep.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace perfboard::schematic::tidy_detail::power_room {

inline constexpr std::int64_t k_farNm = 60 * k_gridNm; // past every place rule 5d may try

inline PointNm PowerPinEnd()
{
    return PointNm{k_pageAreaMinNm.xNm + (100 * k_gridNm), k_pageAreaMinNm.yNm + (100 * k_gridNm)};
}

inline PointNm StubEnd()
{
    return Step(PowerPinEnd(), Direction::k_Up, k_stubSteps * k_gridNm);
}

// P1's pin 2: its end, far to the right of pin 1, pointing right.
inline PointNm OtherPinEnd()
{
    return Step(PowerPinEnd(), Direction::k_Right, 40 * k_gridNm);
}

inline DrawnItem TextField(const std::string& owner, const std::string& name, const Box& box)
{
    DrawnItem field;
    field.kind = DrawnKind::k_Field;
    field.sheet = "s";
    field.owner = owner;
    field.pin = name;
    field.text = name;
    field.aNm = box.minNm;
    field.bNm = box.maxNm;
    return field;
}

// The live page: P1 with its two pins, its body under pin 1; nothing kept yet.
inline LivePage Page()
{
    LivePage page;
    page.size = PageSize::k_A3;
    PartDrawing part;
    part.refdes = "P1";
    part.sheet = "s";
    PinPlace pin;
    pin.pin = PinRef{"P1", "1"};
    pin.atNm = PowerPinEnd();
    pin.outward = Direction::k_Up;
    pin.net = "+3V3";
    pin.kind = PinKind::k_Power;
    pin.stubSteps = k_stubSteps;
    part.pins.push_back(pin);
    PinPlace other;
    other.pin = PinRef{"P1", "2"};
    other.atNm = OtherPinEnd();
    other.outward = Direction::k_Right;
    other.kind = PinKind::k_NoConnect;
    part.pins.push_back(other);
    part.unitOrigins.emplace(1, PowerPinEnd());
    const PointNm low = Step(PowerPinEnd(), Direction::k_Down, k_gridNm);
    part.bodyBoxes.emplace(
        1, Box{{low.xNm - (2 * k_gridNm), low.yNm}, {low.xNm + (2 * k_gridNm), low.yNm + (4 * k_gridNm)}});
    page.oldParts.push_back(part);
    return page;
}

// A13's items of P1.1 for net `net`: its stub, its power symbol at the stub's end pointing up, its Value
// along it.
inline std::vector<DrawnItem> PowerItems(const std::string& net = "+3V3")
{
    DrawnItem symbol;
    symbol.kind = DrawnKind::k_PowerSymbol;
    symbol.sheet = "s";
    symbol.owner = "P1";
    symbol.pin = "1";
    symbol.text = net;
    symbol.aNm = StubEnd();
    symbol.direction = Direction::k_Up;
    DrawnItem value = TextField("P1", PowerFieldName(DrawnKind::k_PowerSymbol, "1"),
                                PowerValueBoxNm(net, StubEnd(), Direction::k_Up, ValueForm::k_Along));
    value.text = net;
    return {WireItem("s", net, PowerPinEnd(), StubEnd()), symbol, value};
}

// P1.2's own item made again: its no-connect mark.
inline std::vector<DrawnItem> NoConnectItems()
{
    DrawnItem mark;
    mark.kind = DrawnKind::k_NoConnect;
    mark.sheet = "s";
    mark.owner = "P1";
    mark.pin = "2";
    mark.aNm = OtherPinEnd();
    return {mark};
}

// Both pins' own items made again, by pin, as CheckRemade takes them.
inline std::map<PinRef, std::vector<DrawnItem>> OwnItems()
{
    return {{PinRef{"P1", "1"}, PowerItems()}, {PinRef{"P1", "2"}, NoConnectItems()}};
}

inline SheetInputs Inputs()
{
    SheetInputs inputs;
    inputs.sheet = "s";
    return inputs;
}

inline const DrawnItem* SymbolOf(const std::vector<DrawnItem>& items)
{
    const auto found = std::ranges::find(items, DrawnKind::k_PowerSymbol, &DrawnItem::kind);
    return found == items.end() ? nullptr : &*found;
}

} // namespace perfboard::schematic::tidy_detail::power_room
