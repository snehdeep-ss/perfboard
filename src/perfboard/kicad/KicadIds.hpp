// KicadIds: KiCad's IDs and texts as our strings, and back.
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <kiid.h>
#include <string>
#include <string_view>
#include <wx/string.h>

namespace perfboard::kicad {

// A KiCad ID as its text, as KiCad writes it in board files.
inline std::string IdText(const KIID& id)
{
    return {id.AsString().ToUTF8()};
}

// The KiCad ID an ID text names.
inline KIID IdOf(const std::string& id)
{
    return {wxString::FromUTF8(id)};
}

inline std::string ToText(const wxString& text)
{
    return text.utf8_string();
}

// Whether `id` is a KiCad ID as KiCad writes it: 8-4-4-4-12 hex digits with dashes at 8, 13, 18 and 23. Our
// own check, stricter than KIID::SniffTest (36 characters, each a hex digit or a dash), which lets through
// texts Boost's parser refuses (36 dashes, 36 hex digits, dashes in other places), and KiCad turns such a
// text into a new random ID drawn on this thread (B447).
inline bool IsWellFormedId(const std::string_view id)
{
    constexpr std::size_t k_length = 36;
    constexpr std::array<std::size_t, 4> k_dashes = {8, 13, 18, 23};
    if (id.size() != k_length) {
        return false;
    }
    for (std::size_t i = 0; i < id.size(); ++i) {
        const bool isDashPlace = std::ranges::find(k_dashes, i) != k_dashes.end();
        if (isDashPlace ? id[i] != '-' : std::isxdigit(static_cast<unsigned char>(id[i])) == 0) {
            return false;
        }
    }
    return true;
}

} // namespace perfboard::kicad
