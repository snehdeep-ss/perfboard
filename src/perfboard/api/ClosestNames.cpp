#include "perfboard/api/ClosestNames.hpp"

#include "perfboard/core/KicadText.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <format>
#include <numeric>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace perfboard::api {

namespace {

char Lower(const char letter)
{
    return static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
}

// Levenshtein's distance with one row kept, case ignored.
std::size_t EditDistance(const std::string_view a, const std::string_view b)
{
    std::vector<std::size_t> row(b.size() + 1);
    std::iota(row.begin(), row.end(), std::size_t{0});
    for (std::size_t i = 1; i <= a.size(); ++i) {
        std::size_t diagonal = row[0];
        row[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t above = row[j];
            const std::size_t change = diagonal + (Lower(a[i - 1]) == Lower(b[j - 1]) ? 0 : 1);
            row[j] = std::min({above + 1, row[j - 1] + 1, change});
            diagonal = above;
        }
    }
    return row[b.size()];
}

} // namespace

std::vector<std::string> ClosestNames(const std::string_view name, const std::span<const std::string> names,
                                      const std::size_t count)
{
    std::vector<std::pair<std::size_t, const std::string*>> scored;
    for (const std::string& candidate : names) {
        if (!candidate.empty()) {
            scored.emplace_back(EditDistance(name, candidate), &candidate);
        }
    }
    const auto nearer = [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first < b.first : *a.second < *b.second;
    };
    const std::size_t kept = std::min(count, scored.size());
    std::partial_sort(scored.begin(), scored.begin() + static_cast<std::ptrdiff_t>(kept), scored.end(),
                      nearer);
    std::vector<std::string> closest;
    for (std::size_t i = 0; i < kept; ++i) {
        closest.push_back(*scored[i].second);
    }
    return closest;
}

std::string JoinNames(const std::vector<std::string>& names)
{
    std::string joined;
    for (const std::string& name : names) {
        joined += (joined.empty() ? "" : ", ") + name;
    }
    return joined;
}

std::string BoardNetName(const std::span<const std::string> boardNames, const std::string& given)
{
    const std::vector<std::string> readingAs = NetsReadingAs(boardNames, given);
    return readingAs.size() == 1 ? readingAs.front() : given;
}

std::vector<std::string> NetsReadingAs(const std::span<const std::string> boardNames,
                                       const std::string& given)
{
    std::vector<std::string> readingAs;
    if (std::ranges::find(boardNames, given) != boardNames.end()) {
        return readingAs;
    }
    for (const std::string& name : boardNames) {
        // One with nothing escaped reads as itself, so it was compared above.
        if (name.find('{') != std::string::npos && core::UnescapeKicadText(name) == given) {
            readingAs.push_back(name);
        }
    }
    return readingAs;
}

std::vector<std::string> ReadAlikeNetNames(const std::span<const std::string> boardNames)
{
    std::vector<std::string> shown;
    shown.reserve(boardNames.size());
    std::unordered_map<std::string_view, std::size_t> readers; // how many nets read as each text
    for (const std::string& name : boardNames) {
        shown.push_back(core::UnescapeKicadText(name));
    }
    for (const std::string& text : shown) {
        ++readers[text];
    }
    const std::unordered_set<std::string_view> kicadForms(boardNames.begin(), boardNames.end());
    std::vector<std::string> readAlike;
    for (std::size_t i = 0; i < boardNames.size(); ++i) {
        const bool isShownAsAnother = shown[i] != boardNames[i] && kicadForms.contains(shown[i]);
        if (readers.at(shown[i]) > 1 || isShownAsAnother) {
            readAlike.push_back(boardNames[i]);
        }
    }
    return readAlike;
}

std::string UnknownNetHint(const std::string_view given, const std::span<const std::string> boardNames,
                           const std::size_t count)
{
    return "a net is named as KiCad shows it or as the board file keeps it; the closest: " +
           JoinNames(ClosestNames(given, boardNames, count));
}

std::string AmbiguousNetMessage(const std::string_view given, const std::vector<std::string>& nets)
{
    const std::string howMany = nets.size() == 2 ? std::string("two") : std::to_string(nets.size());
    return std::format("{} nets read the same, '{}': {} (as KiCad keeps them)", howMany, given,
                       JoinNames(nets));
}

} // namespace perfboard::api
