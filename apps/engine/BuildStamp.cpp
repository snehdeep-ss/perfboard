// BuildStamp.cpp: see BuildStamp.hpp.

#include "BuildStamp.hpp"

#include "GeneratedBuildStamp.hpp"

namespace perfboard::engine_app {

const char* BuildEngineCommit() noexcept
{
    return k_generatedEngineCommit;
}

const char* BuildKicadCommit() noexcept
{
    return k_generatedKicadCommit;
}

const char* BuildVersion() noexcept
{
    return k_generatedVersion;
}

const char* BuildSourceAddress() noexcept
{
    return k_generatedSourceAddress;
}

} // namespace perfboard::engine_app
