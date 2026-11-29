// KicadSchText: KiCad's texts and paths as ours, and back, for the schematic half.
//
// The board half has the same helpers (kicad/KicadErrorText.hpp, kicad/KicadIds.hpp); the two halves never
// meet in one program (ADR-0030), so this library keeps its own few lines.
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <filesystem>
#include <ki_exception.h>
#include <string>
#include <wx/string.h>

namespace perfboard::kicad_sch {

// The message of a KiCad IO_ERROR. Never IO_ERROR::what(): it points into a string that is already gone
// (third_party/kicad/common/exceptions.cpp), so its text is garbage.
[[nodiscard]] inline std::string ErrorText(const IO_ERROR& error)
{
    return error.What().utf8_string();
}

[[nodiscard]] inline std::string ToText(const wxString& text)
{
    return text.utf8_string();
}

[[nodiscard]] inline wxString ToWx(const std::filesystem::path& path)
{
    return wxString::FromUTF8(path.string());
}

} // namespace perfboard::kicad_sch
