// analysis NetRoles (D1-T9): what names say, then typed pins, net classes and zones, each with its reason;
// the typed pins' own answer kept apart.

#include "perfboard/analysis/NetRoles.hpp"

#include "perfboard/model/BoardBuilder.hpp"

#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace perfboard;
using analysis::NetRole;
using analysis::RoleFromName;

TEST(NetRolesTest, NamesSayGroundOrPowerOrNothing)
{
    for (const char* name :
         {"GND", "AGND", "pgnd", "/MCU/GND", "GND_ISO", "MOTOR_GND", "VSS", "VSSA", "0V"}) {
        EXPECT_EQ(RoleFromName(name), NetRole::k_Ground) << name;
    }
    for (const char* name : {"+3V3", "/power/+5V", "-12V", "3V3", "1V8", "3.3V", "5V0", "VCC", "VCC_3V3",
                             "VDDIO", "VBAT", "VIN", "VBUS", "AVDD", "PWR"}) {
        EXPECT_EQ(RoleFromName(name), NetRole::k_Power) << name;
    }
    for (const char* name : {"SDA", "VBAT_SENSE", "VBUS_DET", "PWR_EN", "VCC_EN", "/VPP_ON", "Net-(U1-Pad3)",
                             "", "/MCU/", "V", "LED1"}) {
        EXPECT_EQ(RoleFromName(name), std::nullopt) << name;
    }
}

// Nets: GND, N1 (two power_in pins named VDD), N2 (power_in pins named VSS), N3 (class "Power"), N4 (a zone),
// SIG, VCC (power by name, but its typed pins are named GND).
model::Board RolesBoard()
{
    model::BoardBuilder builder({"GND", "N1", "N2", "N3", "N4", "SIG", "VCC"});
    model::PartInput part;
    part.id = "U1";
    part.refdes = "U1";
    part.pose = {{core::Nm(0), core::Nm(0)}, 0.0, 1.0, 1.0};
    part.courtyard =
        model::Box{{core::Nm(-1'000'000), core::Nm(-1'000'000)}, {core::Nm(1'000'000), core::Nm(1'000'000)}};
    const model::PartIndex u1 = builder.AddPart(part);
    const auto pad = [&](const std::uint32_t net, const std::string& pinName, const std::string& pinType) {
        model::PadInput input{u1, {core::Nm(0), core::Nm(0)}, model::NetIndex{net}, std::nullopt};
        input.pinName = pinName;
        input.pinType = pinType;
        static_cast<void>(builder.AddPad(input));
    };
    pad(0, "GND", "power_in");
    pad(1, "VDD", "power_in");
    pad(1, "VDD", "power_in");
    pad(2, "VSS", "power_in");
    pad(3, "IN", "input");
    pad(4, "SW", "passive");
    pad(5, "SDA", "bidirectional");
    pad(6, "GND", "power_in");
    builder.SetNetClasses({{"Default", std::nullopt, std::nullopt}, {"Power", std::nullopt, std::nullopt}},
                          {0, 0, 0, 1, 0, 0, 0});
    const std::vector<model::NetIndex> zones{{4}};
    builder.MarkNetsWithZones(zones);
    return builder.Build();
}

TEST(NetRolesTest, EachNetGetsARoleAndItsReason)
{
    const model::Board board = RolesBoard();
    const std::vector<analysis::NetRoleInfo> roles = analysis::FindNetRoles(board);
    ASSERT_EQ(roles.size(), 7U);
    EXPECT_EQ(roles[0].role, NetRole::k_Ground);
    EXPECT_EQ(roles[0].reason, "its name, GND, is a ground name");
    EXPECT_EQ(roles[0].pinRole, NetRole::k_Ground);
    EXPECT_EQ(roles[1].role, NetRole::k_Power);
    EXPECT_EQ(roles[1].reason, "2 typed power pins (VDD)");
    EXPECT_EQ(roles[2].role, NetRole::k_Ground);
    EXPECT_EQ(roles[2].reason, "1 typed power pin (VSS)");
    EXPECT_EQ(roles[3].role, NetRole::k_Power);
    EXPECT_EQ(roles[3].reason, "its net class, Power, is named for power");
    EXPECT_EQ(roles[3].pinRole, std::nullopt);
    EXPECT_EQ(roles[4].role, NetRole::k_Unknown); // a zone, but nothing names it
    EXPECT_EQ(roles[5].role, NetRole::k_Signal);
    EXPECT_EQ(roles[6].role, NetRole::k_Power); // the name wins, the disagreement is said
    EXPECT_EQ(roles[6].pinRole, NetRole::k_Ground);
    EXPECT_EQ(roles[6].reason, "its name, VCC, is a power name (but 1 typed power pin says ground)");
    EXPECT_EQ(analysis::RoleName(NetRole::k_Signal), "signal");
}

// Nets: LX (a typed power_in SW pin: a switching node, no evidence), N1 (class "Default,Power"), SHIELD,
// N2 (four typed power pins, four names), VCC (power by name, two typed pins named GND).
TEST(NetRolesTest, SwitchPinsClassesShieldsAndLongPinLists)
{
    model::BoardBuilder builder({"LX", "N1", "SHIELD", "N2", "VCC"});
    model::PartInput part;
    part.id = "U1";
    part.refdes = "U1";
    part.pose = {{core::Nm(0), core::Nm(0)}, 0.0, 1.0, 1.0};
    part.courtyard =
        model::Box{{core::Nm(-1'000'000), core::Nm(-1'000'000)}, {core::Nm(1'000'000), core::Nm(1'000'000)}};
    const model::PartIndex u1 = builder.AddPart(part);
    const auto pad = [&](const std::uint32_t net, const std::string& pinName, const std::string& pinType) {
        model::PadInput input{u1, {core::Nm(0), core::Nm(0)}, model::NetIndex{net}, std::nullopt};
        input.pinName = pinName;
        input.pinType = pinType;
        static_cast<void>(builder.AddPad(input));
    };
    pad(0, "SW", "power_in");
    pad(1, "IN", "input");
    pad(2, "SHIELD", "passive");
    for (const char* name : {"VDD", "VDDA", "VDDIO", "VCORE"}) {
        pad(3, name, "power_in");
    }
    pad(4, "GND", "power_in");
    pad(4, "GND", "power_in");
    builder.SetNetClasses(
        {{"Default", std::nullopt, std::nullopt}, {"Default,Power", std::nullopt, std::nullopt}},
        {0, 1, 0, 0, 0});
    const model::Board board = builder.Build();
    const std::vector<analysis::NetRoleInfo> roles = analysis::FindNetRoles(board);
    EXPECT_EQ(roles[0].role, NetRole::k_Signal); // the SW pin says nothing
    EXPECT_EQ(roles[0].pinRole, std::nullopt);
    EXPECT_EQ(roles[1].role, NetRole::k_Power);
    EXPECT_EQ(roles[1].reason, "its net class, Default,Power, is named for power");
    EXPECT_EQ(roles[2].role, NetRole::k_Ground);
    EXPECT_EQ(roles[3].reason, "4 typed power pins (VCORE, VDD, VDDA, ...)");
    EXPECT_EQ(roles[4].reason, "its name, VCC, is a power name (but 2 typed power pins say ground)");
}

} // namespace
