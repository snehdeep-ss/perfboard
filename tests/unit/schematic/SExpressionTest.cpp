// schematic SExpression (M8b-T2): lists, strings with KiCad's escapes, atoms, line numbers, and every bad
// text refused with its line.

#include "perfboard/schematic/SExpression.hpp"

#include "perfboard/core/EngineException.hpp"

#include <gtest/gtest.h>
#include <string>
#include <string_view>

namespace {

using perfboard::core::EngineException;
using perfboard::core::ErrorCode;
using perfboard::schematic::ParseSExpression;
using perfboard::schematic::SNode;

// The message of the error ParseSExpression throws on `text`; empty when it reads.
std::string ErrorOf(const std::string_view text)
{
    try {
        static_cast<void>(ParseSExpression(text));
    } catch (const EngineException& e) {
        EXPECT_EQ(e.GetCode(), ErrorCode::k_InvalidArgument);
        return e.what();
    }
    return {};
}

TEST(SExpressionTest, ReadsListsStringsAndAtoms)
{
    const SNode root = ParseSExpression("  (net (code 7) (name \"GND\")\n  (node (ref \"R1\")))\n");
    ASSERT_TRUE(root.IsList());
    EXPECT_EQ(root.GetHead(), "net");
    ASSERT_EQ(root.children.size(), 4U);
    EXPECT_EQ(root.children[1].GetHead(), "code");
    EXPECT_EQ(root.children[1].children[1].kind, SNode::Kind::k_Atom);
    EXPECT_EQ(root.children[1].children[1].text, "7");
    EXPECT_EQ(root.children[2].children[1].kind, SNode::Kind::k_String);
    EXPECT_EQ(root.children[2].children[1].text, "GND");
    EXPECT_EQ(root.children[3].line, 2);
}

TEST(SExpressionTest, UndoesKicadsEscapes)
{
    // OUTPUTFORMATTER::Quotes (common/richio.cpp) writes \n, \r, \\ and \".
    const SNode root = ParseSExpression(R"x((v "a\"b\\c\nd\re\tf" "(not a list)"))x");
    EXPECT_EQ(root.children[1].text, "a\"b\\c\nd\re\tf");
    EXPECT_EQ(root.children[2].text, "(not a list)");
}

TEST(SExpressionTest, HeadIsEmptyWithNoLeadingAtom)
{
    EXPECT_EQ(ParseSExpression("()").GetHead(), "");
    EXPECT_EQ(ParseSExpression("(\"x\" y)").GetHead(), "");
}

TEST(SExpressionTest, BadTextsNameTheirLine)
{
    EXPECT_EQ(ErrorOf(""), "line 1: expected a list in parentheses, found no text");
    EXPECT_EQ(ErrorOf("(a\n(b"), "line 2: the text ends inside a list opened on line 2");
    EXPECT_EQ(ErrorOf("(a)\n)"), "line 2: found ')' with no list open");
    EXPECT_EQ(ErrorOf("(a)\n(b)"),
              "line 2: expected the end of the text after the first list, found another '('");
    EXPECT_EQ(ErrorOf("export"), "line 1: expected '(', found \"export\" outside any list");
    EXPECT_EQ(ErrorOf("(a \"b\nc"), "line 1: the text ends inside a string that starts here");
    EXPECT_EQ(ErrorOf(R"x((a "b\q"))x"),
              R"x(line 1: unknown escape "\q" in a string (known: \" \\ \n \r \t))x");
    EXPECT_EQ(ErrorOf("(a \"b\\"), "line 1: the text ends inside a string, after a backslash");
}

TEST(SExpressionTest, RefusesNestingDeeperThanTheLimit)
{
    const std::string deep(static_cast<std::size_t>(perfboard::schematic::k_maxSExpressionDepth) + 1, '(');
    EXPECT_EQ(ErrorOf(deep), "line 1: lists nested deeper than 100");
    std::string atLimit(static_cast<std::size_t>(perfboard::schematic::k_maxSExpressionDepth), '(');
    atLimit += std::string(atLimit.size(), ')');
    EXPECT_EQ(ErrorOf(atLimit), "");
}

} // namespace
