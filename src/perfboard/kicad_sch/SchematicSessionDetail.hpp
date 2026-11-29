// License: GPL-3.0-or-later (links KiCad).
//
// What the session's files share (SchematicSession.cpp, SchematicSessionReplay.cpp; split by meaning, BACKLOG
// B884, M8b2-T7). Not API.

#pragma once

#include "perfboard/schematic/SchematicPlanner.hpp"

#include <cstdint>
#include <string>

namespace perfboard::kicad_sch::session_detail {

// REPLAY_DIFFERS naming the revision, with the replay's hint.
[[nodiscard]] schematic::SchErrorInfo Differs(std::uint64_t revision, const std::string& what);
// READ_ONLY_PROJECT: an opened project takes no change.
[[nodiscard]] schematic::SchErrorInfo ReadOnlyRefusal();

} // namespace perfboard::kicad_sch::session_detail
