// KicadText (B837): KiCad keeps some characters of a name escaped inside its files and its model: a net
// named "Net-(U4-RXD2/RMIISEL)" is kept as "Net-(U4-RXD2{slash}RMIISEL)" (the "/" would read as a sheet
// path). People read the name unescaped: KiCad's own screens and kicad-cli show it so (UnescapeString,
// KiCad's common/string_utils.cpp). This is the same rule, in plain C++ for the code above the KiCad layer:
// the engine takes a net name a user gives in either form (api::BoardNetName).
//
// No KiCad: core depends on nothing but the C++ standard library. The adapter shows names to users with a
// Python copy of the same rule (adapters/mcp/src/perfboard_mcp/kicadnames.py); both follow KiCad's at our
// pin.

#pragma once

#include <string>
#include <string_view>

namespace perfboard::core {

// `text` as KiCad's UnescapeString gives it: each of KiCad's tokens ("{slash}", "{backslash}", "{colon}",
// "{dblquote}", "{quote}", "{lt}", "{gt}", "{bar}", "{comma}", "{space}", "{dollar}", "{tab}", "{return}",
// "{brace}") becomes its character; any other "{...}" stays, its inside unescaped; a "{" right after "$",
// "~", "^" or "_" opens KiCad's own markup ("${VAR}", "~{overbar}"), which stays; a "{" never closed stays.
// Works on UTF-8 bytes: every character KiCad looks at is ASCII, and no byte of a longer UTF-8 character is
// one. KiCad's function calls itself once per brace level; this one walks the levels with a stack of its own
// (B848), so any nesting gives the same result in time that grows with the text's length only.
[[nodiscard]] std::string UnescapeKicadText(std::string_view text);

} // namespace perfboard::core
