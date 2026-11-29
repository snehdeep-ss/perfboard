// The caller's side of the re-layout op after a step-by-step SHEET_FULL (M8b2-T8, point 5 of the
// task: the measuring mode): the page a refusal names, in the op's form, as a caller reads it from the
// message. Used by the KiCad-free measuring mode (StepDrawingPropertyTest) and the worker's (kicad_sch's
// RelayoutCureTest). No KiCad, no other test code.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace perfboard::schematic::test_support {

// The sheet a step-by-step SHEET_FULL names ("... on the page of sheet "power" ...", "the page of sheet ""
// has no free place ..."), as the re-layout op names it: the root page "/", a sheet by its name. nullopt when
// the message names no page.
inline std::optional<std::string> SheetOfRefusal(const std::string_view message)
{
    constexpr std::string_view k_marker = "page of sheet \"";
    const std::size_t start = message.find(k_marker);
    if (start == std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t from = start + k_marker.size();
    const std::size_t end = message.find('"', from);
    if (end == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view sheet = message.substr(from, end - from);
    return sheet.empty() ? std::string("/") : std::string(sheet);
}

} // namespace perfboard::schematic::test_support
