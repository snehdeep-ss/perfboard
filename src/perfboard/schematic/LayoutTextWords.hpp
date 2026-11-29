// The layout text's words (M8b-T6; split out of LayoutText.cpp at M8b2-T6a-1b's last step): a name or text
// in double quotes with \" \\ and \xHH (two lower-case hex digits) for a quote, a backslash and any byte
// below 0x20 or 0x7f; a line split back into its words; whole numbers read with nothing around them. Shared
// by LayoutText.cpp only (not part of the library's API). SchematicLayout.hpp has the text's grammar.
#pragma once

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>
#include <vector>

namespace perfboard::schematic::layout_text_detail {

// `text` in double quotes, escaped as above.
[[nodiscard]] std::string Quote(std::string_view text);

// One line split into words: quoted words with their escapes undone, others as written; or a reason.
[[nodiscard]] std::variant<std::vector<std::string>, std::string> SplitWords(std::string_view line);

template <typename TNumber>
[[nodiscard]] std::optional<TNumber> ToInteger(const std::string_view text) noexcept
{
    TNumber value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != std::errc() || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

// Reads whole numbers from words[first..first+count-1]; nullopt when one is not an integer.
template <std::size_t TCount>
std::optional<std::array<std::int64_t, TCount>> ReadNumbers(const std::vector<std::string>& words,
                                                            const std::size_t first)
{
    std::array<std::int64_t, TCount> numbers{};
    for (std::size_t index = 0; index < TCount; ++index) {
        const std::optional<std::int64_t> number = ToInteger<std::int64_t>(words.at(first + index));
        if (!number) {
            return std::nullopt;
        }
        numbers.at(index) = *number;
    }
    return numbers;
}

} // namespace perfboard::schematic::layout_text_detail
