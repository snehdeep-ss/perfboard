// calc InputChecks (SK-T4): the checks every calculator makes first, in the contract's order
// (docs/design/calculators.md, "Refusals").

#include "perfboard/calc/InputChecks.hpp"

#include "CalcTestSupport.hpp"

#include <array>
#include <gtest/gtest.h>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace {

using perfboard::calc::CheckCount;
using perfboard::calc::CheckGiven;
using perfboard::calc::CheckNameLength;
using perfboard::calc::CheckNames;
using perfboard::calc::CheckRanges;
using perfboard::calc::CheckSources;
using perfboard::calc::CitedNumber;
using perfboard::calc::EchoInputs;
using perfboard::calc::InputSlot;
using perfboard::calc::InputUse;
using perfboard::calc::k_maxNameBytes;
using perfboard::calc::k_sourceKinds;
using perfboard::calc::Range;
using perfboard::calc::Refusal;
using perfboard::calc::RefusalCode;
using perfboard::calc::test_support::Cited;
using perfboard::calc::test_support::Ours;

// The source's problem, or "" when CheckSources accepts it.
std::string SourceProblem(const CitedNumber& number)
{
    const std::optional<CitedNumber> given = number;
    const std::array slots{InputSlot{"x.value_v", "V", &given, InputUse::k_Required}};
    const std::optional refusal = CheckSources(slots);
    if (!refusal.has_value()) {
        return {};
    }
    EXPECT_EQ(refusal->code, RefusalCode::k_SourceMissing);
    EXPECT_EQ(refusal->input, "x.value_v");
    return refusal->message;
}

TEST(InputChecksTest, ASourceNeedsAKnownKindATitleAndALocator)
{
    for (const std::string_view kind : k_sourceKinds) {
        CitedNumber number = Ours(1.0);
        number.source.kind = kind;
        EXPECT_EQ(SourceProblem(number), "") << kind;
    }
    CitedNumber number = Ours(1.0);
    number.source.kind = "";
    EXPECT_EQ(SourceProblem(number), "x.value_v: no source kind");
    number.source.kind = "blog";
    EXPECT_TRUE(SourceProblem(number).starts_with("x.value_v: source kind \"blog\", not one of datasheet, "));
    number = Ours(1.0);
    number.source.title = "  ";
    EXPECT_EQ(SourceProblem(number), "x.value_v: no source title");
    number = Ours(1.0);
    number.source.locator = "\t";
    EXPECT_TRUE(SourceProblem(number).starts_with("x.value_v: no source locator")) << SourceProblem(number);
    number = Ours(1.0);
    number.source.title = "\xC2\xA0\v\f"; // no-break space, vertical tab, form feed
    EXPECT_EQ(SourceProblem(number), "x.value_v: no source title");
    number = Ours(1.0);
    number.source.quote = ""; // a quote is optional
    EXPECT_EQ(SourceProblem(number), "");
}

TEST(InputChecksTest, GivenChecksRunMissingThenUnusedThenNotFinite)
{
    const std::optional<CitedNumber> absent;
    const std::optional<CitedNumber> given = Ours(1.0);
    const std::optional<CitedNumber> infinite = Ours(std::numeric_limits<double>::infinity());
    const std::array slots{
        InputSlot{"x.a", "V", &infinite, InputUse::k_Required},
        InputSlot{"x.b", "V", &given, InputUse::k_Unused},
        InputSlot{"x.c", "V", &absent, InputUse::k_Required},
        InputSlot{"x.d", "V", &absent, InputUse::k_Optional},
    };
    EXPECT_EQ(CheckGiven(slots).value_or(Refusal{}).input, "x.c");
    EXPECT_EQ(CheckGiven(std::span(slots).first(2)).value_or(Refusal{}).input, "x.b");
    EXPECT_EQ(CheckGiven(std::span(slots).first(1)).value_or(Refusal{}).input, "x.a");
    EXPECT_FALSE(CheckGiven(std::span(slots).last(1)).has_value());
}

TEST(InputChecksTest, EchoListsTheGivenInputsInOrder)
{
    const std::optional<CitedNumber> absent;
    const std::optional<CitedNumber> first = Cited(2.0, "datasheet A", "p. 1");
    const std::optional<CitedNumber> second = Cited(3.0, "datasheet B", "p. 2");
    const std::array slots{
        InputSlot{"x.a", "mA", &first, InputUse::k_Required},
        InputSlot{"x.b", "mW", &absent, InputUse::k_Optional},
        InputSlot{"x.c", "°C", &second, InputUse::k_Required},
    };
    const auto inputs = EchoInputs(slots);
    ASSERT_EQ(inputs.size(), 2U);
    EXPECT_EQ(inputs[0].name, "x.a");
    EXPECT_EQ(inputs[0].unit, "mA");
    EXPECT_EQ(inputs[0].source.title, "datasheet A");
    EXPECT_EQ(inputs[1].name, "x.c");
    EXPECT_DOUBLE_EQ(inputs[1].value, 3.0);
    EXPECT_EQ(inputs[1].unit, "°C");
}

TEST(InputChecksTest, ListsNeedACountInRangeAndNamesOfTheirOwn)
{
    EXPECT_EQ(CheckCount("x.items", 0, 3).value_or(Refusal{}).message,
              "x.items has 0 items: it takes 1 to 3");
    EXPECT_EQ(CheckCount("x.items", 4, 3).value_or(Refusal{}).input, "x.items");
    EXPECT_FALSE(CheckCount("x.items", 3, 3).has_value());

    const std::array<std::string_view, 3> blank{"a", "\xC2\xA0 ", "b"};
    EXPECT_EQ(CheckNames("x.items", blank).value_or(Refusal{}).message, "x.items: item 2 has no name");
    const std::array<std::string_view, 3> twice{"a", "b", "a"};
    const Refusal repeated = CheckNames("x.items", twice).value_or(Refusal{});
    EXPECT_EQ(repeated.input, "x.items[a]");
    EXPECT_EQ(repeated.message, "x.items[a] is named twice");
    const std::array<std::string_view, 2> cased{"a", "A"}; // names are case-sensitive
    EXPECT_FALSE(CheckNames("x.items", cased).has_value());
}

// A name up to k_maxNameBytes is fine; a longer one is refused by its length, never quoted.
TEST(InputChecksTest, ANameHasAtMost100Bytes)
{
    EXPECT_FALSE(CheckNameLength("x.items", 0, "name", std::string(k_maxNameBytes, 'n')).has_value());
    const Refusal refusal =
        CheckNameLength("x.items", 2, "rail", std::string(k_maxNameBytes + 1, 'n')).value_or(Refusal{});
    EXPECT_EQ(refusal.code, RefusalCode::k_InvalidInput);
    EXPECT_EQ(refusal.input, "x.items");
    EXPECT_EQ(refusal.message, "x.items: item 3's rail is 101 bytes long: it takes at most 100");
}

// The refusal CheckRanges gives `value` in `range` ("" when it is in range).
std::string RangeRefusal(const double value, const Range range, const std::string_view hint = {})
{
    const std::optional<CitedNumber> number = Ours(value);
    const std::array slots{InputSlot{"x.value", "u", &number, InputUse::k_Required, range, hint}};
    const std::optional<Refusal> refusal = CheckRanges(slots);
    return refusal.has_value() ? refusal->message + " / " + refusal->hint : std::string();
}

TEST(InputChecksTest, EachRangeRefusesWhatIsOutsideIt)
{
    EXPECT_EQ(RangeRefusal(-1e9, Range::k_Any), "");
    EXPECT_EQ(RangeRefusal(0.0, Range::k_AboveZero),
              "x.value is 0 u: it must be above 0 / check it against its source and its unit");
    EXPECT_EQ(RangeRefusal(1e-9, Range::k_AboveZero), "");
    EXPECT_EQ(RangeRefusal(0.0, Range::k_ZeroOrMore), "");
    EXPECT_TRUE(
        RangeRefusal(-0.1, Range::k_ZeroOrMore).starts_with("x.value is -0.1 u: it must be 0 or more"));
    EXPECT_EQ(RangeRefusal(100.0, Range::k_Percent), "");
    EXPECT_FALSE(RangeRefusal(100.1, Range::k_Percent).empty());
    EXPECT_FALSE(RangeRefusal(0.0, Range::k_Percent).empty());
    EXPECT_EQ(RangeRefusal(-273.15, Range::k_NotBelowAbsoluteZero), "");
    EXPECT_FALSE(RangeRefusal(-273.2, Range::k_NotBelowAbsoluteZero).empty());
    EXPECT_EQ(RangeRefusal(0.0, Range::k_AboveZero, "its own hint"),
              "x.value is 0 u: it must be above 0 / its own hint");
}

} // namespace
