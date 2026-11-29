// The layout text's words (M8b-T6; split out of LayoutText.cpp at M8b2-T6a-1b's last step): a word quoted
// with its escapes, and a line split back into words. See LayoutTextWords.hpp.

#include "perfboard/schematic/LayoutTextWords.hpp"

#include <algorithm>
#include <utility>

namespace perfboard::schematic::layout_text_detail {

namespace {

constexpr std::string_view k_hexDigits = "0123456789abcdef";
constexpr unsigned char k_firstPrintable = 0x20;
constexpr unsigned char k_delete = 0x7f;
constexpr std::size_t k_hexBase = 16;

// One escape in a quoted word, `at` just after its backslash: its byte added to `word`, `at` moved past it; a
// reason when it is not \" \\ or \xHH.
std::optional<std::string> ReadEscape(const std::string_view line, std::size_t& at, std::string& word)
{
    if (at < line.size() && (line[at] == '"' || line[at] == '\\')) {
        word += line[at++];
        return std::nullopt;
    }
    if (at + 3 > line.size() || line[at] != 'x') {
        return std::string("an unknown escape in a quoted word");
    }
    const std::size_t high = k_hexDigits.find(line[at + 1]);
    const std::size_t low = k_hexDigits.find(line[at + 2]);
    if (high == std::string_view::npos || low == std::string_view::npos) {
        return std::string("a \\x escape needs two lower-case hex digits");
    }
    word += static_cast<char>((high * k_hexBase) + low);
    at += 3;
    return std::nullopt;
}

// One quoted word, `at` on its opening quote: its text with the escapes undone, `at` moved past its closing
// quote; a reason when it does not read.
std::variant<std::string, std::string> ReadQuoted(const std::string_view line, std::size_t& at)
{
    std::string word;
    ++at;
    while (at < line.size()) {
        const char c = line[at++];
        if (c == '"') {
            if (at < line.size() && line[at] != ' ') {
                return std::variant<std::string, std::string>(
                    std::in_place_index<1>, "a quoted word must be followed by a space or the line's end");
            }
            return std::variant<std::string, std::string>(std::in_place_index<0>, std::move(word));
        }
        if (c != '\\') {
            word += c;
        } else if (auto problem = ReadEscape(line, at, word)) {
            return std::variant<std::string, std::string>(std::in_place_index<1>, *std::move(problem));
        }
    }
    return std::variant<std::string, std::string>(std::in_place_index<1>, "a quoted word is not closed");
}

} // namespace

std::string Quote(const std::string_view text)
{
    std::string quoted = "\"";
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            quoted += '\\';
            quoted += c;
        } else if (byte < k_firstPrintable || byte == k_delete) {
            quoted += "\\x";
            quoted += k_hexDigits.at(byte / k_hexBase);
            quoted += k_hexDigits.at(byte % k_hexBase);
        } else {
            quoted += c;
        }
    }
    return quoted + "\"";
}

// One line split into words: quoted words with their escapes undone, others as written.
std::variant<std::vector<std::string>, std::string> SplitWords(const std::string_view line)
{
    std::vector<std::string> words;
    std::size_t at = 0;
    while (at < line.size()) {
        if (!words.empty()) {
            ++at; // the one space after a word (a word ends at a space or at the line's end)
        }
        if (at < line.size() && line[at] == '"') {
            auto quoted = ReadQuoted(line, at);
            if (quoted.index() == 1) {
                return std::get<1>(std::move(quoted));
            }
            words.push_back(std::get<0>(std::move(quoted)));
            continue;
        }
        const std::size_t end = std::min(line.find(' ', at), line.size());
        if (end == at) {
            return std::string("an empty word");
        }
        words.emplace_back(line.substr(at, end - at));
        at = end;
    }
    return words;
}

} // namespace perfboard::schematic::layout_text_detail
