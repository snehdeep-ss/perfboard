#include "perfboard/core/Base64.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace perfboard::core {

namespace {

constexpr std::string_view k_alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
constexpr std::uint8_t k_notInAlphabet = 0xFF;

// The value of each character, k_notInAlphabet for the rest.
constexpr std::array<std::uint8_t, 256> MakeValues()
{
    std::array<std::uint8_t, 256> values{};
    values.fill(k_notInAlphabet);
    for (std::size_t i = 0; i < k_alphabet.size(); ++i) {
        values.at(static_cast<unsigned char>(k_alphabet[i])) = static_cast<std::uint8_t>(i);
    }
    return values;
}

constexpr std::array<std::uint8_t, 256> k_values = MakeValues();

} // namespace

std::string EncodeBase64(const std::string_view bytes)
{
    std::string text;
    text.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::size_t left = bytes.size() - i;
        std::uint32_t group = static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i])) << 16U;
        if (left > 1) {
            group |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i + 1])) << 8U;
        }
        if (left > 2) {
            group |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i + 2]));
        }
        text += k_alphabet[(group >> 18U) & 0x3FU];
        text += k_alphabet[(group >> 12U) & 0x3FU];
        text += left > 1 ? k_alphabet[(group >> 6U) & 0x3FU] : '=';
        text += left > 2 ? k_alphabet[group & 0x3FU] : '=';
    }
    return text;
}

std::optional<std::string> DecodeBase64(const std::string_view text)
{
    if (text.size() % 4 != 0) {
        return std::nullopt;
    }
    std::string bytes;
    bytes.reserve(text.size() / 4 * 3);
    for (std::size_t i = 0; i < text.size(); i += 4) {
        const bool isLast = i + 4 == text.size();
        const std::size_t padding = (text[i + 3] == '=' ? 1U : 0U) + (text[i + 2] == '=' ? 1U : 0U);
        if (padding > 0 && (!isLast || (padding == 1 && text[i + 2] == '='))) {
            return std::nullopt; // '=' only at the very end, and "x=y=" is no group
        }
        std::uint32_t group = 0;
        for (std::size_t k = 0; k < 4 - padding; ++k) {
            const std::uint8_t value = k_values.at(static_cast<unsigned char>(text[i + k]));
            if (value == k_notInAlphabet) {
                return std::nullopt;
            }
            group |= static_cast<std::uint32_t>(value) << (18U - 6U * static_cast<std::uint32_t>(k));
        }
        if ((padding == 1 && (group & 0xFFU) != 0) || (padding == 2 && (group & 0xFFFFU) != 0)) {
            return std::nullopt; // bits left over: not the text EncodeBase64 makes
        }
        bytes += static_cast<char>((group >> 16U) & 0xFFU);
        if (padding < 2) {
            bytes += static_cast<char>((group >> 8U) & 0xFFU);
        }
        if (padding < 1) {
            bytes += static_cast<char>(group & 0xFFU);
        }
    }
    return bytes;
}

} // namespace perfboard::core
