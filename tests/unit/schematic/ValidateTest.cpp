// schematic Validate (M8b-T2): a consistent design has no problem; each problem code once, with its text; the
// list sorted by code, then text.

#include "perfboard/schematic/Validate.hpp"

#include "SchematicTestSupport.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using perfboard::schematic::Design;
using perfboard::schematic::DesignProblem;
using perfboard::schematic::DesignProblemCode;
using perfboard::schematic::Validate;
using perfboard::schematic::test_support::P;
using perfboard::schematic::test_support::Resistor;
using perfboard::schematic::test_support::ThreeResistorsAndAChip;

TEST(ValidateTest, AConsistentDesignHasNoProblem)
{
    Design design = ThreeResistorsAndAChip();
    design.sheets = {{"/", ""}, {"/power/", "/"}};
    design.parts[0].sheet = "/power/";
    design.nets.pop_back();
    design.noConnectPins = {P("R3", "2"), P("U1", "4")};
    EXPECT_TRUE(Validate(design).empty());
}

TEST(ValidateTest, DuplicateRefdes)
{
    Design design = ThreeResistorsAndAChip();
    design.parts.push_back(Resistor("R2"));
    EXPECT_EQ(Validate(design), (std::vector<DesignProblem>{
                                    {DesignProblemCode::k_DuplicateRefdes, "refdes R2 is used by 2 parts"}}));
}

TEST(ValidateTest, UnknownPartAndUnknownPin)
{
    Design design = ThreeResistorsAndAChip();
    design.nets[0].pins.push_back(P("U9", "1"));
    design.nets[0].pins.push_back(P("R1", "3"));
    design.noConnectPins = {P("Q1", "1")};
    EXPECT_EQ(
        Validate(design),
        (std::vector<DesignProblem>{
            {DesignProblemCode::k_UnknownPart, "net VCC names pin U9.1, but there is no part U9"},
            {DesignProblemCode::k_UnknownPart, "the no-connect mark names pin Q1.1, but there is no part Q1"},
            {DesignProblemCode::k_UnknownPin, "net VCC names pin R1.3, but part R1 has no pin 3"},
        }));
}

TEST(ValidateTest, PinOnTwoNets)
{
    Design design = ThreeResistorsAndAChip();
    design.nets[3].pins.push_back(P("R1", "1"));
    EXPECT_EQ(Validate(design), (std::vector<DesignProblem>{
                                    {DesignProblemCode::k_PinOnTwoNets, "pin R1.1 is on 2 nets: GND, VCC"}}));
}

TEST(ValidateTest, NoConnectOnNet)
{
    Design design = ThreeResistorsAndAChip();
    design.noConnectPins = {P("U1", "3")};
    EXPECT_EQ(Validate(design),
              (std::vector<DesignProblem>{
                  {DesignProblemCode::k_NoConnectOnNet, "pin U1.3 is marked no-connect but is on net IN"}}));
}

TEST(ValidateTest, UnknownSheet)
{
    Design design = ThreeResistorsAndAChip();
    design.sheets = {{"/", ""}};
    design.parts[1].sheet = "/power/";
    EXPECT_EQ(Validate(design),
              (std::vector<DesignProblem>{
                  {DesignProblemCode::k_UnknownSheet, "part R2 is on sheet /power/, which does not exist"}}));
}

TEST(ValidateTest, EmptyNetName)
{
    Design design = ThreeResistorsAndAChip();
    design.nets[3].name.clear();
    EXPECT_EQ(Validate(design), (std::vector<DesignProblem>{{DesignProblemCode::k_EmptyNetName,
                                                             "a net has no name; it joins R3.2, U1.4"}}));
}

TEST(ValidateTest, DuplicateNetName)
{
    Design design = ThreeResistorsAndAChip();
    design.nets[3].name = "IN";
    EXPECT_EQ(Validate(design), (std::vector<DesignProblem>{{DesignProblemCode::k_DuplicateNetName,
                                                             "net name IN is used by 2 nets"}}));
}

TEST(ValidateTest, DuplicatePinNumber)
{
    Design design = ThreeResistorsAndAChip();
    design.parts[3].pins.push_back({"2", "OUT2", perfboard::schematic::PinType::k_Output});
    EXPECT_EQ(Validate(design), (std::vector<DesignProblem>{{DesignProblemCode::k_DuplicatePinNumber,
                                                             "part U1 has 2 pins numbered 2"}}));
}

TEST(ValidateTest, EmptyNet)
{
    Design design = ThreeResistorsAndAChip();
    design.nets.push_back({"SPARE", {}});
    EXPECT_EQ(Validate(design),
              (std::vector<DesignProblem>{{DesignProblemCode::k_EmptyNet, "net SPARE has no pin"}}));
}

TEST(ValidateTest, DuplicateSheetNameAndUnknownParentSheet)
{
    Design design = ThreeResistorsAndAChip();
    design.sheets = {{"/", ""}, {"/io/", "/"}, {"/io/", "/"}, {"/power/", "/top/"}};
    EXPECT_EQ(
        Validate(design),
        (std::vector<DesignProblem>{
            {DesignProblemCode::k_DuplicateSheetName, "sheet name /io/ is used by 2 sheets"},
            {DesignProblemCode::k_UnknownParentSheet, "sheet /power/ has parent /top/, which does not exist"},
        }));
}

TEST(ValidateTest, CodeNamesAreStable)
{
    EXPECT_EQ(ToString(DesignProblemCode::k_DuplicateRefdes), "duplicate_refdes");
    EXPECT_EQ(ToString(DesignProblemCode::k_UnknownPart), "unknown_part");
    EXPECT_EQ(ToString(DesignProblemCode::k_UnknownPin), "unknown_pin");
    EXPECT_EQ(ToString(DesignProblemCode::k_PinOnTwoNets), "pin_on_two_nets");
    EXPECT_EQ(ToString(DesignProblemCode::k_NoConnectOnNet), "no_connect_on_net");
    EXPECT_EQ(ToString(DesignProblemCode::k_UnknownSheet), "unknown_sheet");
    EXPECT_EQ(ToString(DesignProblemCode::k_EmptyNetName), "empty_net_name");
    EXPECT_EQ(ToString(DesignProblemCode::k_DuplicateNetName), "duplicate_net_name");
    EXPECT_EQ(ToString(DesignProblemCode::k_DuplicatePinNumber), "duplicate_pin_number");
    EXPECT_EQ(ToString(DesignProblemCode::k_EmptyNet), "empty_net");
    EXPECT_EQ(ToString(DesignProblemCode::k_DuplicateSheetName), "duplicate_sheet_name");
    EXPECT_EQ(ToString(DesignProblemCode::k_UnknownParentSheet), "unknown_parent_sheet");
}

} // namespace
