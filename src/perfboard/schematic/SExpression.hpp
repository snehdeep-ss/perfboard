// SExpression: a small reader for the s-expression text KiCad writes (its netlist, M8b-T2): lists in
// parentheses, strings in double quotes with backslash escapes, and bare atoms (words and numbers). Our own,
// so this library needs neither KiCad nor a third-party parser. It reads; it does not write.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

struct SNode
{
    enum class Kind : std::uint8_t {
        k_Atom,   // a bare word: comp, 42
        k_String, // a quoted string, escapes already undone
        k_List,   // ( ... )
    };

    Kind kind = Kind::k_List;
    std::string text;            // an atom's or a string's text; empty for a list
    std::vector<SNode> children; // a list's items, in order
    std::int32_t line = 0;       // where it starts in the text, from 1

    [[nodiscard]] bool IsList() const noexcept { return kind == Kind::k_List; }

    // A list's first item when it is an atom ("comp" for (comp (ref "R1"))); empty otherwise.
    [[nodiscard]] std::string_view GetHead() const noexcept;
};

// The deepest nesting ParseSExpression accepts. KiCad's netlist is about 6 deep; the limit keeps a broken or
// hostile text from using up the stack when the tree is freed.
inline constexpr std::int32_t k_maxSExpressionDepth = 100;

// Reads one list that makes up the whole text (blank space around it allowed). Escapes in a string: \" \\ \n
// \r \t. Throws core::EngineException (k_InvalidArgument) on a bad text, naming the line and what was
// expected: an unclosed list or string, a ')' with nothing open, an unknown escape, text outside the list,
// nesting deeper than k_maxSExpressionDepth, or no list at all.
[[nodiscard]] SNode ParseSExpression(std::string_view text);

} // namespace perfboard::schematic
