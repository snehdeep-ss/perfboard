// BuildStamp.cpp: see BuildStamp.hpp.

#include "BuildStamp.hpp"

#include "GeneratedBuildStamp.hpp"

namespace perfboard::schematic_app {

// The generated header is cmake/WriteBuildStamp.cmake's, shared with the engine program: its constants are in
// the engine's namespace.
const char* BuildEngineCommit() noexcept
{
    return engine_app::k_generatedEngineCommit;
}

const char* BuildKicadCommit() noexcept
{
    return engine_app::k_generatedKicadCommit;
}

} // namespace perfboard::schematic_app
