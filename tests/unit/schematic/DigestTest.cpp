// schematic Digest (M8b-T2): the same design gives the same number whatever the order of its lists (Digest
// hashes the canonical order, SortDesign); any one change changes it; length prefixes keep moved bytes apart.

#include "perfboard/schematic/Digest.hpp"

#include "SchematicTestSupport.hpp"

#include <algorithm>
#include <gtest/gtest.h>

namespace {

using perfboard::schematic::Design;
using perfboard::schematic::Digest;
using perfboard::schematic::Net;
using perfboard::schematic::PinType;
using perfboard::schematic::test_support::P;
using perfboard::schematic::test_support::ThreeResistorsAndAChip;

Design Base()
{
    Design design = ThreeResistorsAndAChip();
    design.sheets = {{"/", ""}};
    design.noConnectPins = {P("U9", "1")};
    return design;
}

TEST(DigestTest, SameDesignInAnotherOrderSameNumber)
{
    Design reversed = Base();
    std::ranges::reverse(reversed.parts);
    std::ranges::reverse(reversed.nets);
    for (Net& net : reversed.nets) {
        std::ranges::reverse(net.pins);
    }
    std::ranges::reverse(reversed.parts[0].pins);
    EXPECT_EQ(Digest(reversed), Digest(Base()));
    EXPECT_EQ(Digest(Base()), Digest(Base()));
}

TEST(DigestTest, AnyOneChangeChangesIt)
{
    const auto base = Digest(Base());
    Design field = Base();
    field.parts[3].fields[0].value = "CHIP-2";
    Design pinType = Base();
    pinType.parts[3].pins[2].type = PinType::k_Bidirectional;
    Design netName = Base();
    netName.nets[1].name = "OUT2";
    Design netPin = Base();
    netPin.nets[0].pins.pop_back();
    Design value = Base();
    value.parts[0].value = "4k7";
    Design datasheet = Base();
    datasheet.parts[3].datasheet = "chip-rev2.pdf";
    Design description = Base();
    description.parts[0].description = "Resistor, 1%";
    Design sheet = Base();
    sheet.parts[0].sheet = "/";
    Design noConnect = Base();
    noConnect.noConnectPins.clear();
    for (const Design* changed :
         {&field, &pinType, &netName, &netPin, &value, &datasheet, &description, &sheet, &noConnect}) {
        EXPECT_NE(Digest(*changed), base);
    }
}

TEST(DigestTest, BytesMovedBetweenFieldsChangeIt)
{
    Design a = Base();
    a.parts[0].value = "10";
    a.parts[0].footprint = "kR";
    Design b = Base();
    b.parts[0].value = "10k";
    b.parts[0].footprint = "R";
    EXPECT_NE(Digest(a), Digest(b));
}

} // namespace
