// BuildStamp.hpp: the commits the schematic worker was built from, for its journal's header (M8b-T7), as
// apps/engine/BuildStamp.hpp does for the board's.
//
// Read at every build, not when CMake configures (cmake/WriteBuildStamp.cmake), so a later commit can't leave
// an old value. Only BuildStamp.cpp reads the generated header. Informative only: a replay checks the
// journal's facts, not the commits.

#pragma once

namespace perfboard::schematic_app {

[[nodiscard]] const char* BuildEngineCommit() noexcept;
[[nodiscard]] const char* BuildKicadCommit() noexcept;

} // namespace perfboard::schematic_app
