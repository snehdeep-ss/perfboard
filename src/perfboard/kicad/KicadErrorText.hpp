// KicadErrorText: the safe way to get the message out of a KiCad IO_ERROR.
//
// KiCad's IO_ERROR::what() returns a pointer into a temporary string that is already destroyed,
// so its text is garbage (third_party/kicad/common/exceptions.cpp). Always use this instead.
// That is also why perfboard_kicad turns every IO_ERROR into a core::EngineException before it
// leaves the library: code outside must be able to trust what().
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <ki_exception.h>
#include <string>

namespace perfboard::kicad {

[[nodiscard]] inline std::string KicadErrorText(const IO_ERROR& error)
{
    return error.What().utf8_string();
}

} // namespace perfboard::kicad
