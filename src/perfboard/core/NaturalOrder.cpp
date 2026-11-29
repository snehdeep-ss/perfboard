#include "perfboard/core/NaturalOrder.hpp"

#include <cstddef>

namespace perfboard::core {

namespace {

bool IsDigit(const char c)
{
    return c >= '0' && c <= '9'; // not std::isdigit: that depends on the locale
}

// The order of two digit runs as numbers: leading zeros skipped, then the longer run is bigger.
int CompareNumbers(std::string_view a, std::string_view b)
{
    const auto skipZeros = [](std::string_view run) {
        const std::size_t first = run.find_first_not_of('0');
        return first == std::string_view::npos ? std::string_view() : run.substr(first);
    };
    a = skipZeros(a);
    b = skipZeros(b);
    if (a.size() != b.size()) {
        return a.size() < b.size() ? -1 : 1;
    }
    const int order = a.compare(b);
    if (order == 0) {
        return 0;
    }
    return order < 0 ? -1 : 1;
}

std::string_view DigitRun(const std::string_view text, const std::size_t from)
{
    std::size_t end = from;
    while (end < text.size() && IsDigit(text[end])) {
        ++end;
    }
    return text.substr(from, end - from);
}

} // namespace

bool NaturalLess(const std::string_view a, const std::string_view b) noexcept
{
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < a.size() && j < b.size()) {
        if (IsDigit(a[i]) && IsDigit(b[j])) {
            const std::string_view runA = DigitRun(a, i);
            const std::string_view runB = DigitRun(b, j);
            if (const int order = CompareNumbers(runA, runB); order != 0) {
                return order < 0;
            }
            i += runA.size();
            j += runB.size();
        } else if (a[i] != b[j]) {
            return static_cast<unsigned char>(a[i]) < static_cast<unsigned char>(b[j]);
        } else {
            ++i;
            ++j;
        }
    }
    if (i < a.size() || j < b.size()) {
        return i == a.size() && j < b.size(); // the shorter one first
    }
    return a < b; // same apart from leading zeros: by text
}

} // namespace perfboard::core
