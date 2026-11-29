// BuildStamp.hpp: the commits this build was made from, for the journal's header; and (L1-T10) perfboard's
// version label and the source address, which the root CMakeLists.txt holds, for `--version` and every
// SessionInfo.
//
// Read at every build, not when CMake configures, so a later commit can't leave an old value (B244). Only
// BuildStamp.cpp reads the generated header, so a new commit costs one tiny compile and a relink. Informative
// only: replay checks the board's fingerprint and the item-ID seed.

#pragma once

namespace perfboard::engine_app {

[[nodiscard]] const char* BuildEngineCommit() noexcept;
[[nodiscard]] const char* BuildKicadCommit() noexcept;
[[nodiscard]] const char* BuildVersion() noexcept;       // "0.1.0"
[[nodiscard]] const char* BuildSourceAddress() noexcept; // "not published yet" until it is decided

} // namespace perfboard::engine_app
