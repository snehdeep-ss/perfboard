#include "perfboard/core/KicadText.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::core {

namespace {

// KiCad's tokens and the character each stands for (UnescapeString at our pin).
constexpr std::array<std::pair<std::string_view, char>, 14> k_tokens{{
    {"dblquote", '"'},
    {"quote", '\''},
    {"lt", '<'},
    {"gt", '>'},
    {"backslash", '\\'},
    {"slash", '/'},
    {"bar", '|'},
    {"comma", ','},
    {"colon", ':'},
    {"space", ' '},
    {"dollar", '$'},
    {"tab", '\t'},
    {"return", '\n'},
    {"brace", '{'},
}};

std::optional<char> TokenCharacter(const std::string_view token)
{
    for (const auto& [name, character] : k_tokens) {
        if (name == token) {
            return character;
        }
    }
    return std::nullopt;
}

// Whether a "{" after `before` opens KiCad's own markup ("${VAR}", "~{overbar}", "^{super}", "_{sub}").
bool IsMarkup(const char before)
{
    return before == '$' || before == '~' || before == '^' || before == '_';
}

// One "{...}" being unescaped, or the whole text: how far the walk has come in it, where it ends in the text,
// the last character it met (a "{" right after markup stays), and whether a "}" closes it.
struct Level
{
    std::size_t next = 0;
    std::size_t end = 0;
    char previous = 0;
    bool isClosed = false;
};

// For each "{" of `text`, where its matching "}" is (braces inside it nest, as KiCad reads them); the text's
// size for a "{" never closed and for every other character.
std::vector<std::size_t> ClosingBraces(const std::string_view text)
{
    std::vector<std::size_t> closing(text.size(), text.size());
    std::vector<std::size_t> open;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '{') {
            open.push_back(i);
        } else if (text[i] == '}' && !open.empty()) {
            closing[open.back()] = i;
            open.pop_back();
        }
    }
    return closing;
}

} // namespace

std::string UnescapeKicadText(const std::string_view text)
{
    // The shortest token, "{x}", has three characters; a text with no "{" has none.
    if (text.size() <= 2 || text.find('{') == std::string_view::npos) {
        return std::string(text);
    }
    // B848: one walk with its own stack of brace levels, not a call per level, so no nesting can overflow the
    // call stack, and each character is looked at a fixed number of times.
    const std::vector<std::size_t> closing = ClosingBraces(text);
    std::string out;
    out.reserve(text.size());
    std::vector<Level> levels(1);
    levels.back().end = text.size();
    while (!levels.empty()) {
        Level& level = levels.back();
        if (level.next >= level.end) {
            if (level.isClosed) {
                out += '}';
            }
            levels.pop_back();
            continue;
        }
        const char current = text[level.next];
        if (current != '{') {
            out += current;
            level.previous = current;
            ++level.next;
            continue;
        }
        const std::size_t from = level.next + 1;
        const std::size_t close = closing[level.next];
        const bool isClosed = close < text.size();
        const char previous = level.previous;
        level.next = isClosed ? close + 1 : level.end;
        level.previous = '}';
        const std::optional<char> character =
            isClosed ? TokenCharacter(text.substr(from, close - from)) : std::nullopt;
        if (character && !IsMarkup(previous)) {
            out += *character;
            continue;
        }
        out += '{'; // an unknown token or a "{" never closed stays, its inside unescaped
        Level inside;
        inside.next = from;
        inside.end = isClosed ? close : level.end;
        inside.isClosed = isClosed;
        levels.push_back(inside);
    }
    return out;
}

} // namespace perfboard::core
