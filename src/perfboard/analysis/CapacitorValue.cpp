#include "perfboard/analysis/CapacitorValue.hpp"

#include <cmath>
#include <cstdint>
#include <utility>

namespace perfboard::analysis {

namespace {

// "µ" as KiCad writes values (UTF-8): the micro sign, and the Greek letter mu some libraries use.
constexpr std::string_view k_microSign = "\xC2\xB5";
constexpr std::string_view k_mu = "\xCE\xBC";
constexpr int k_maxDigits = 15; // more is not a value

bool IsDigit(const char c)
{
    return c >= '0' && c <= '9';
}

// The digits at `i` (moving it past them): their value and how many.
struct Digits
{
    std::int64_t value = 0;
    int count = 0;
    bool isTooLong = false;
};

Digits ReadDigits(const std::string_view text, std::size_t& i)
{
    Digits digits;
    for (; i < text.size() && IsDigit(text[i]); ++i) {
        if (digits.count == k_maxDigits) {
            digits.isTooLong = true;
            continue;
        }
        digits.value = digits.value * 10 + (text[i] - '0');
        ++digits.count;
    }
    return digits;
}

// Digits after a decimal mark as a fraction: "47" is 0.47.
double Fraction(const Digits& digits)
{
    return static_cast<double>(digits.value) / std::pow(10.0, digits.count);
}

// The unit prefix `rest` starts with, and its length in bytes (µ is 2 in UTF-8); nothing for none.
std::optional<std::pair<double, std::size_t>> UnitPrefix(const std::string_view rest)
{
    if (rest.starts_with(k_microSign)) {
        return std::pair(1e-6, k_microSign.size());
    }
    if (rest.starts_with(k_mu)) {
        return std::pair(1e-6, k_mu.size());
    }
    if (rest.empty()) {
        return std::nullopt;
    }
    switch (rest.front()) {
    case 'p':
    case 'P':
        return std::pair(1e-12, std::size_t{1});
    case 'n':
    case 'N':
        return std::pair(1e-9, std::size_t{1});
    case 'u':
    case 'U':
        return std::pair(1e-6, std::size_t{1});
    case 'm': // milli (an "M" could be mega: left out)
        return std::pair(1e-3, std::size_t{1});
    default:
        return std::nullopt;
    }
}

// One token: a number, an optional space, then a unit prefix (or F).
std::optional<double> ReadToken(const std::string_view value)
{
    std::size_t i = 0;
    const Digits whole = ReadDigits(value, i);
    if (whole.count == 0 || whole.isTooLong) {
        return std::nullopt;
    }
    Digits fraction;
    if (i < value.size() && (value[i] == '.' || value[i] == ',')) {
        ++i;
        fraction = ReadDigits(value, i);
    }
    if (i < value.size() && value[i] == ' ') {
        ++i; // "10 uF"
    }
    const std::string_view rest = value.substr(i);
    const std::optional<std::pair<double, std::size_t>> prefix = UnitPrefix(rest);
    if (!prefix) {
        if (rest.starts_with("F")) {
            return static_cast<double>(whole.value) + Fraction(fraction);
        }
        return std::nullopt; // a bare number: pF or µF? Don't guess.
    }
    i += prefix->second;
    if (fraction.count == 0) {
        fraction = ReadDigits(value, i); // "4u7": the prefix is the decimal mark
    }
    return (static_cast<double>(whole.value) + Fraction(fraction)) * prefix->first;
}

bool IsSeparator(const char c)
{
    return c == '_' || c == ' ' || c == '/' || c == '-';
}

} // namespace

std::optional<double> CapacitanceFarads(const std::string_view value)
{
    if (const std::optional<double> farads = ReadToken(value)) {
        return farads;
    }
    // Footprint-style texts: the first token that reads ("CC1206_100NF_50V": "1206" is a bare number).
    std::size_t start = 0;
    while (start < value.size()) {
        std::size_t end = start;
        while (end < value.size() && !IsSeparator(value[end])) {
            ++end;
        }
        if (end > start) {
            if (const std::optional<double> farads = ReadToken(value.substr(start, end - start))) {
                return farads;
            }
        }
        start = end + 1;
    }
    return std::nullopt;
}

bool IsBulk(const double farads) noexcept
{
    return farads >= k_bulkFarads * (1.0 - 1e-9);
}

} // namespace perfboard::analysis
