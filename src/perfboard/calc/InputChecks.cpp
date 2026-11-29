#include "perfboard/calc/InputChecks.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <utility>

namespace perfboard::calc {

namespace {

constexpr std::string_view k_sourceHint =
    R"(cite where the number comes from, e.g. {"kind": "datasheet", "title": "<part> datasheet", "locator": )"
    R"("p. 5, Table 2"}; a what-if is kind "user", said so in its quote)";

bool IsKnownKind(const std::string_view kind)
{
    return std::ranges::find(k_sourceKinds, kind) != k_sourceKinds.end();
}

std::string KindList()
{
    std::string list;
    for (const std::string_view kind : k_sourceKinds) {
        list += list.empty() ? "" : ", ";
        list += kind;
    }
    return list;
}

// What is wrong with a source, or nothing.
std::optional<std::string> SourceProblem(const Source& source)
{
    if (IsBlank(source.kind)) {
        return "no source kind";
    }
    if (!IsKnownKind(source.kind)) {
        return std::format("source kind \"{}\", not one of {}", source.kind, KindList());
    }
    if (IsBlank(source.title)) {
        return "no source title";
    }
    if (IsBlank(source.locator)) {
        return "no source locator (a page, section, table or spec field)";
    }
    return std::nullopt;
}

constexpr std::string_view k_checkHint = "check it against its source and its unit";

// The slot's own hint, or `fallback`.
std::string HintOf(const InputSlot& slot, const std::string_view fallback)
{
    return std::string(slot.hint.empty() ? fallback : slot.hint);
}

// The refusal for a value out of `range`, or nothing.
std::optional<Refusal> CheckRange(const InputSlot& slot)
{
    const double value = GivenValue(*slot.number);
    switch (slot.range) {
    case Range::k_Any:
        break;
    case Range::k_AboveZero:
        if (value <= 0.0) {
            return RefuseValue(slot, "it must be above 0", HintOf(slot, k_checkHint));
        }
        break;
    case Range::k_ZeroOrMore:
        if (value < 0.0) {
            return RefuseValue(slot, "it must be 0 or more", HintOf(slot, k_checkHint));
        }
        break;
    case Range::k_Percent:
        if (value <= 0.0 || value > 100.0) {
            return RefuseValue(slot, "it must be above 0 and at most 100",
                               HintOf(slot,
                                      "a per cent: read an efficiency from the datasheet's curve at this "
                                      "load"));
        }
        break;
    case Range::k_NotBelowAbsoluteZero:
        if (value < -273.15) {
            return RefuseValue(slot, "it must be at least absolute zero, -273.15 °C",
                               HintOf(slot, k_checkHint));
        }
        break;
    }
    return std::nullopt;
}

} // namespace

bool IsBlank(const std::string_view text)
{
    constexpr std::string_view k_noBreakSpace = "\xC2\xA0";
    constexpr std::string_view k_spaces = " \t\n\r\v\f";
    std::string_view rest = text;
    while (!rest.empty()) {
        if (rest.starts_with(k_noBreakSpace)) {
            rest.remove_prefix(k_noBreakSpace.size());
        } else if (k_spaces.find(rest.front()) != std::string_view::npos) {
            rest.remove_prefix(1);
        } else {
            return false;
        }
    }
    return true;
}

std::optional<Refusal> CheckSources(const std::span<const InputSlot> slots)
{
    for (const InputSlot& slot : slots) {
        if (!slot.number->has_value()) {
            continue;
        }
        if (std::optional<std::string> problem = SourceProblem(slot.number->value_or(CitedNumber{}).source)) {
            return Refusal{RefusalCode::k_SourceMissing, slot.name,
                           std::format("{}: {}", slot.name, *problem), std::string(k_sourceHint)};
        }
    }
    return std::nullopt;
}

std::optional<Refusal> CheckCount(const std::string_view list, const std::size_t count,
                                  const std::size_t most)
{
    if (count == 0 || count > most) {
        return RefuseInput(std::string(list),
                           std::format("{} has {} items: it takes 1 to {}", list, count, most),
                           std::format("give at least one, and at most {}", most));
    }
    return std::nullopt;
}

std::optional<Refusal> CheckNameLength(const std::string_view list, const std::size_t item,
                                       const std::string_view field, const std::string_view name)
{
    if (name.size() <= k_maxNameBytes) {
        return std::nullopt;
    }
    return RefuseInput(std::string(list),
                       std::format("{}: item {}'s {} is {} bytes long: it takes at most {}", list, item + 1,
                                   field, name.size(), k_maxNameBytes),
                       "use a short name: replies repeat it in the paths of the inputs and steps");
}

std::optional<Refusal> CheckNames(const std::string_view list, const std::span<const std::string_view> names)
{
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (IsBlank(names[i])) {
            return RefuseInput(std::string(list), std::format("{}: item {} has no name", list, i + 1),
                               "give every item a name of its own: other inputs refer to it by name");
        }
        if (std::find(names.begin(), names.begin() + static_cast<std::ptrdiff_t>(i), names[i]) !=
            names.begin() + static_cast<std::ptrdiff_t>(i)) {
            return RefuseInput(std::format("{}[{}]", list, names[i]),
                               std::format("{}[{}] is named twice", list, names[i]),
                               "give every item a name of its own: other inputs refer to it by name");
        }
    }
    return std::nullopt;
}

std::optional<Refusal> CheckGiven(const std::span<const InputSlot> slots)
{
    for (const InputSlot& slot : slots) {
        if (slot.use == InputUse::k_Required && !slot.number->has_value()) {
            return RefuseInput(slot.name, std::format("{} is missing", slot.name),
                               "give it, with its value and its source");
        }
    }
    for (const InputSlot& slot : slots) {
        if (slot.use == InputUse::k_Unused && slot.number->has_value()) {
            return RefuseInput(slot.name, std::format("{} is not used in this case", slot.name),
                               "leave it out, or check the case (for example the regulator's kind)");
        }
    }
    for (const InputSlot& slot : slots) {
        if (slot.number->has_value() && !std::isfinite(GivenValue(*slot.number))) {
            return RefuseInput(slot.name, std::format("{} is not a finite number", slot.name),
                               "give a plain number in the unit its name says");
        }
    }
    return std::nullopt;
}

std::optional<Refusal> CheckRanges(const std::span<const InputSlot> slots)
{
    for (const InputSlot& slot : slots) {
        if (!slot.number->has_value()) {
            continue;
        }
        if (std::optional<Refusal> refusal = CheckRange(slot)) {
            return refusal;
        }
    }
    return std::nullopt;
}

double GivenValue(const std::optional<CitedNumber>& number) noexcept
{
    return number.has_value() ? number->value : 0.0;
}

Refusal RefuseInput(std::string input, std::string message, std::string hint)
{
    return Refusal{RefusalCode::k_InvalidInput, std::move(input), std::move(message), std::move(hint)};
}

Refusal RefuseValue(const InputSlot& slot, const std::string_view rule, std::string hint)
{
    return RefuseInput(slot.name,
                       std::format("{} is {} {}: {}", slot.name, GivenValue(*slot.number), slot.unit, rule),
                       std::move(hint));
}

Refusal RefuseTooLarge(const std::string_view calculation)
{
    return RefuseInput(std::string(calculation),
                       std::format("{}: the inputs give a result too large for a number", calculation),
                       "an input is far out of range: check each against its source and its unit");
}

std::vector<CalcInput> EchoInputs(const std::span<const InputSlot> slots)
{
    std::vector<CalcInput> inputs;
    for (const InputSlot& slot : slots) {
        if (slot.number->has_value()) {
            const CitedNumber number = slot.number->value_or(CitedNumber{});
            inputs.push_back(CalcInput{slot.name, number.value, std::string(slot.unit), number.source});
        }
    }
    return inputs;
}

} // namespace perfboard::calc
