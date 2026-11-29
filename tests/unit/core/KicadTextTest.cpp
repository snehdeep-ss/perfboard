// core::UnescapeKicadText (B837): KiCad's UnescapeString, the cases of KiCad's own test (qa/tests/common/
// test_string_utils.cpp, StringEscape's round trip) and every rule of the function at our pin.

#include "perfboard/core/KicadText.hpp"

#include <gtest/gtest.h>
#include <string>

namespace {

using perfboard::core::UnescapeKicadText;

TEST(KicadTextTest, KicadsOwnRoundTripCases)
{
    EXPECT_EQ(UnescapeKicadText(""), "");
    EXPECT_EQ(UnescapeKicadText("abc"), "abc");
    EXPECT_EQ(UnescapeKicadText("a{slash},b"), "a/,b");
    EXPECT_EQ(UnescapeKicadText("a{b}c"), "a{b}c");
    EXPECT_EQ(UnescapeKicadText("a{bc"), "a{bc");
    EXPECT_EQ(UnescapeKicadText("abc}"), "abc}");
}

TEST(KicadTextTest, ANetNameReadsAsKicadShowsIt)
{
    EXPECT_EQ(UnescapeKicadText("Net-(U4-RXD2{slash}RMIISEL)"), "Net-(U4-RXD2/RMIISEL)");
    EXPECT_EQ(UnescapeKicadText("unconnected-(U8-I{slash}O8-Pad8)"), "unconnected-(U8-I/O8-Pad8)");
    EXPECT_EQ(UnescapeKicadText("/sheet/SDA"), "/sheet/SDA"); // a sheet path's "/" is a real one
    EXPECT_EQ(UnescapeKicadText("GND"), "GND");
}

TEST(KicadTextTest, EveryTokenBecomesItsCharacter)
{
    EXPECT_EQ(UnescapeKicadText("{dblquote}{quote}{lt}{gt}{backslash}{slash}{bar}"), "\"'<>\\/|");
    EXPECT_EQ(UnescapeKicadText("{comma}{colon}{space}{dollar}{tab}{return}{brace}"), ",: $\t\n{");
}

TEST(KicadTextTest, MarkupAndUnknownTokensStay)
{
    EXPECT_EQ(UnescapeKicadText("${VAR}"), "${VAR}");
    EXPECT_EQ(UnescapeKicadText("~{RESET}"), "~{RESET}");
    EXPECT_EQ(UnescapeKicadText("x^{slash}"), "x^{slash}"); // markup, not a token
    EXPECT_EQ(UnescapeKicadText("_{2}"), "_{2}");
    EXPECT_EQ(UnescapeKicadText("a{unknown}b"), "a{unknown}b");
    EXPECT_EQ(UnescapeKicadText("{a{slash}b}"), "{a/b}"); // an unknown token's inside is unescaped
    EXPECT_EQ(UnescapeKicadText("x{slash"), "x{slash");   // never closed
}

TEST(KicadTextTest, LongerUtf8CharactersPassUnchanged)
{
    EXPECT_EQ(UnescapeKicadText("Ω{slash}µA"), "Ω/µA");
}

// B848: the reviewer's hand-made cases, the same as the adapter's test_kicadnames.py (which also checks 5,000
// seeded random texts against a line-by-line copy of KiCad's rule).
TEST(KicadTextTest, HandMadeCasesGiveKicadsResults)
{
    EXPECT_EQ(UnescapeKicadText("{a{b}c}"), "{a{b}c}");
    EXPECT_EQ(UnescapeKicadText("{slash"), "{slash");
    EXPECT_EQ(UnescapeKicadText("a}b"), "a}b");
    EXPECT_EQ(UnescapeKicadText("{a{slash}b}"), "{a/b}");
    EXPECT_EQ(UnescapeKicadText("~{slash}"), "~{slash}");
    EXPECT_EQ(UnescapeKicadText("^{slash}"), "^{slash}");
    EXPECT_EQ(UnescapeKicadText("_{slash}"), "_{slash}");
    EXPECT_EQ(UnescapeKicadText("${slash}"), "${slash}");
    EXPECT_EQ(UnescapeKicadText("{}"), "{}");
    EXPECT_EQ(UnescapeKicadText("{{slash}}"), "{/}");
    EXPECT_EQ(UnescapeKicadText("x{brace}slash}"), "x{slash}");
    EXPECT_EQ(UnescapeKicadText("}{slash}{"), "}/{");
    EXPECT_EQ(UnescapeKicadText("Ω{slash}µA"), "Ω/µA");
}

// B848: deep nesting is unescaped by a loop, not a call per level: no stack overflow, the same rule.
TEST(KicadTextTest, DeepNestingNeedsNoCallPerLevel)
{
    const std::string open(100'000, '{');
    EXPECT_EQ(UnescapeKicadText(open + "x"), open + "x"); // never closed
    const std::string left(1'200, '{');
    const std::string right(1'200, '}');
    EXPECT_EQ(UnescapeKicadText(left + "{slash}" + right), left + "/" + right);
    EXPECT_EQ(UnescapeKicadText("{{slash}}"), "{/}");
    EXPECT_EQ(UnescapeKicadText("{a{b{slash}c}d}{colon}"), "{a{b/c}d}:");
}

} // namespace
