// InputChecks (SK-T4): the checks every calculator makes on its inputs before it calculates, in the
// contract's order (docs/design/calculators.md, "Refusals"): the request's size first of all (a list's
// length, a name's: INVALID_INPUT, SK-T7), since every other check costs in proportion to it; then a source
// with no kind, title or locator (SOURCE_MISSING); then a list's names, a missing, unused or non-finite
// input, and each input's range (INVALID_INPUT); then each calculator's own checks of its inputs against each
// other. Plain C++: no KiCad.

#pragma once

#include "perfboard/calc/CalcReport.hpp"
#include "perfboard/calc/Cited.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::calc {

// Whether a case of a calculation needs an input, may take it, or has no use for it.
enum class InputUse : std::uint8_t { k_Required, k_Optional, k_Unused };

// The range an input must be in on its own.
enum class Range : std::uint8_t {
    k_Any,
    k_AboveZero,
    k_ZeroOrMore,
    k_Percent,              // above 0 and at most 100
    k_NotBelowAbsoluteZero, // a temperature in °C, at least -273.15
};

// One input as a calculator reads it.
struct InputSlot
{
    std::string name;      // its path in the request ("regulator_heat.ambient_c")
    std::string_view unit; // "°C"
    // The request's field (never null); empty when the request leaves it out.
    const std::optional<CitedNumber>* number = nullptr;
    InputUse use = InputUse::k_Required;
    Range range = Range::k_Any;
    // What to do when it is out of range; empty: a general hint. The "{}" lets a slot leave it out under
    // GCC's -Wmissing-field-initializers, as in kernel/SessionTypes.hpp.
    std::string_view hint{}; // NOLINT(readability-redundant-member-init)
};

// Only spaces, tabs, line breaks and no-break spaces (U+00A0 in UTF-8), or nothing.
[[nodiscard]] bool IsBlank(std::string_view text);

// The names of `items` (each with a `name`), for CheckNames.
template <typename TItem> [[nodiscard]] std::vector<std::string_view> NamesOf(const std::vector<TItem>& items)
{
    std::vector<std::string_view> names;
    names.reserve(items.size());
    for (const TItem& item : items) {
        names.emplace_back(item.name);
    }
    return names;
}

// Check 3, SOURCE_MISSING: the first given input, in slot order, whose source has a blank kind, title or
// locator, or a kind not in k_sourceKinds. Every given input is checked, needed or not.
[[nodiscard]] std::optional<Refusal> CheckSources(std::span<const InputSlot> slots);

// The longest name a list item, or a reference to one, may have: a reply repeats names in its paths, so a
// long name would cost in proportion to everything that names it.
inline constexpr std::size_t k_maxNameBytes = 100;

// INVALID_INPUT for a list's size: none, or more than `most`. Like CheckNameLength, a check of the request's
// size: a calculator makes these before any other, even CheckSources, since every other check costs in
// proportion to the request's size.
[[nodiscard]] std::optional<Refusal> CheckCount(std::string_view list, std::size_t count, std::size_t most);

// INVALID_INPUT for a name, or a reference to one, longer than k_maxNameBytes: the `item`th (from 0) of
// `list`, its field `field` ("name", "rail", "mode"). The message gives the length, not the name.
[[nodiscard]] std::optional<Refusal> CheckNameLength(std::string_view list, std::size_t item,
                                                     std::string_view field, std::string_view name);

// Check 4, INVALID_INPUT, for a list: the first item with no name, or the first name used twice. `list` is
// the list's path ("power_budget.modes").
[[nodiscard]] std::optional<Refusal> CheckNames(std::string_view list,
                                                std::span<const std::string_view> names);

// Check 4, INVALID_INPUT: the first required input not given, then the first given input this case has no use
// for, then the first value that is not a finite number, each in slot order.
[[nodiscard]] std::optional<Refusal> CheckGiven(std::span<const InputSlot> slots);

// Check 4, INVALID_INPUT, after CheckGiven: the first given input out of its range, in slot order.
[[nodiscard]] std::optional<Refusal> CheckRanges(std::span<const InputSlot> slots);

// The value of an input, or 0 when it isn't given (read only after CheckGiven).
[[nodiscard]] double GivenValue(const std::optional<CitedNumber>& number) noexcept;

// INVALID_INPUT naming `input` (a path in the request).
[[nodiscard]] Refusal RefuseInput(std::string input, std::string message, std::string hint);

// INVALID_INPUT for one input's value: "<name> is <value> <unit>: <rule>".
[[nodiscard]] Refusal RefuseValue(const InputSlot& slot, std::string_view rule, std::string hint);

// INVALID_INPUT for a result too large for a double (an input far out of range), naming the calculation.
[[nodiscard]] Refusal RefuseTooLarge(std::string_view calculation);

// The reply's `inputs`: every given input, in slot order.
[[nodiscard]] std::vector<CalcInput> EchoInputs(std::span<const InputSlot> slots);

} // namespace perfboard::calc
