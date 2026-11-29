// api::ClosestNames (D1-T15): the names an UNKNOWN_NET hint offers; B837, B848: a net named in either form,
// and two nets that read the same. Links no KiCad.

#include "perfboard/api/ClosestNames.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using perfboard::api::AmbiguousNetMessage;
using perfboard::api::BoardNetName;
using perfboard::api::ClosestNames;
using perfboard::api::JoinNames;
using perfboard::api::NetsReadingAs;
using perfboard::api::ReadAlikeNetNames;
using perfboard::api::UnknownNetHint;

TEST(ClosestNamesTest, TheNearestComeFirstCaseIgnored)
{
    const std::vector<std::string> nets = {"", "GND", "/VCC", "VCC_3V3", "/SDA", "/SCL", "vdd"};
    EXPECT_EQ(ClosestNames("VCC", nets, 3), (std::vector<std::string>{"/VCC", "vdd", "/SCL"}));
    EXPECT_EQ(ClosestNames("gnd", nets, 1), std::vector<std::string>{"GND"});
    EXPECT_EQ(ClosestNames("SDA", nets, 10).size(), 6U); // every name but the empty one
    EXPECT_TRUE(ClosestNames("X", {}, 3).empty());
}

TEST(ClosestNamesTest, NamesAreJoinedForAHint)
{
    EXPECT_EQ(JoinNames({"a", "b", "c"}), "a, b, c");
    EXPECT_EQ(JoinNames({}), "");
}

// B837: a net named in KiCad's form or as people read it is the same net; anything else is left as given.
TEST(ClosestNamesTest, ANetNameIsTakenInBothForms)
{
    const std::vector<std::string> nets = {"GND", "/sheet/SDA", "Net-(U4-RXD2{slash}RMIISEL)", "A{slash}B",
                                           "A/B"};
    EXPECT_EQ(BoardNetName(nets, "Net-(U4-RXD2{slash}RMIISEL)"), "Net-(U4-RXD2{slash}RMIISEL)");
    EXPECT_EQ(BoardNetName(nets, "Net-(U4-RXD2/RMIISEL)"), "Net-(U4-RXD2{slash}RMIISEL)");
    EXPECT_EQ(BoardNetName(nets, "/sheet/SDA"), "/sheet/SDA");
    EXPECT_EQ(BoardNetName(nets, "GND"), "GND");
    EXPECT_EQ(BoardNetName(nets, "VCC"), "VCC"); // no such net: the caller says so
    EXPECT_EQ(BoardNetName(nets, "A/B"), "A/B"); // the net of exactly that name first
    EXPECT_EQ(BoardNetName(nets, "A{slash}B"), "A{slash}B");
    EXPECT_EQ(BoardNetName({}, "GND"), "GND");
}

// B848: when two nets read as the name given and none is named so, it names none (the API refuses it,
// AMBIGUOUS_NET, never takes the first); KiCad's form of either always works.
TEST(ClosestNamesTest, TwoNetsThatReadTheSameAreNamedOnlyInKicadsForm)
{
    const std::vector<std::string> nets = {"x{slash}{colon}", "GND", "x/{colon}"}; // both read "x/:"
    EXPECT_EQ(BoardNetName(nets, "x/:"), "x/:");
    EXPECT_EQ(NetsReadingAs(nets, "x/:"), (std::vector<std::string>{"x{slash}{colon}", "x/{colon}"}));
    EXPECT_EQ(BoardNetName(nets, "x/{colon}"), "x/{colon}");
    EXPECT_EQ(BoardNetName(nets, "x{slash}{colon}"), "x{slash}{colon}");
    EXPECT_TRUE(NetsReadingAs(nets, "x{slash}{colon}").empty()); // exact: nothing to choose
    EXPECT_TRUE(NetsReadingAs(nets, "VCC").empty());
    const std::vector<std::string> oneEscaped = {"A{slash}B"};
    EXPECT_EQ(NetsReadingAs(oneEscaped, "A/B"), oneEscaped);
}

// B848: an exact name wins, so "/A/B" is the net of that name, also when "/A{slash}B" reads so too.
TEST(ClosestNamesTest, AnExactNameAlwaysWins)
{
    const std::vector<std::string> nets = {"/A{slash}B", "/A/B"};
    EXPECT_EQ(BoardNetName(nets, "/A/B"), "/A/B");
    EXPECT_TRUE(NetsReadingAs(nets, "/A/B").empty());
    EXPECT_EQ(BoardNetName(nets, "/A{slash}B"), "/A{slash}B");
}

// B848: the names a client keeps in KiCad's form: those that read like another's, and one that reads as
// another's KiCad form; in the board's order. Every other name, shown unescaped, still names one net.
TEST(ClosestNamesTest, NamesThatReadAlikeAreFound)
{
    EXPECT_EQ(ReadAlikeNetNames(std::vector<std::string>{"GND", "/A{slash}B", "VCC", "/A/B"}),
              (std::vector<std::string>{"/A{slash}B", "/A/B"}));
    // "x{brace}slash}" reads "x{slash}", the KiCad form of another net (which itself reads "x/").
    EXPECT_EQ(ReadAlikeNetNames(std::vector<std::string>{"x{slash}", "x{brace}slash}"}),
              std::vector<std::string>{"x{brace}slash}"});
    EXPECT_TRUE(ReadAlikeNetNames(std::vector<std::string>{"GND", "Net-(U4-RXD2{slash}RMIISEL)"}).empty());
    EXPECT_TRUE(ReadAlikeNetNames({}).empty());
}

// B848: the refusals' words: a hint that is true of how a net is named, each closest name once; two nets
// named in KiCad's form.
TEST(ClosestNamesTest, TheRefusalsSayHowANetIsNamed)
{
    const std::vector<std::string> nets = {"/A{slash}B", "/A/B", "GND"};
    EXPECT_EQ(
        UnknownNetHint("/A/C", nets, 3),
        "a net is named as KiCad shows it or as the board file keeps it; the closest: /A/B, GND, /A{slash}B");
    EXPECT_EQ(AmbiguousNetMessage("x/:", {"x{slash}{colon}", "x/{colon}"}),
              "two nets read the same, 'x/:': x{slash}{colon}, x/{colon} (as KiCad keeps them)");
    EXPECT_EQ(AmbiguousNetMessage("x", {"a", "b", "c"}),
              "3 nets read the same, 'x': a, b, c (as KiCad keeps them)");
}

} // namespace
