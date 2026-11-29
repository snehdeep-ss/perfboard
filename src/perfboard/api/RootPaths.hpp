// RootPaths: a path a caller sent, made canonical and checked against the engine's board root (M3-T5,
// M8b-T8). A remote caller must not make the engine read any file, so a board's path and a schematic
// project's path go through the same check: a relative path is taken inside the root, symlinks are resolved,
// and the result must lie inside the root. Each caller then checks the kind of file and gives its own codes.
//
// Known and accepted while the API is local only (BACKLOG B18): a path outside the root that doesn't exist is
// "not found", one that exists "outside the root", so a caller can learn whether a file exists; and a folder
// could be swapped for a symlink between this check and the load.
//
// No KiCad, no gRPC.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace perfboard::api {

struct PathInRoot
{
    enum class Problem : std::uint8_t {
        k_None,        // `path` is canonical and inside the root
        k_NotFound,    // nothing there
        k_OutsideRoot, // it exists, outside the root
    };
    std::filesystem::path path; // canonical; empty unless k_None
    Problem problem = Problem::k_None;
};

// `requested` resolved against the canonical `root` (see the top).
[[nodiscard]] PathInRoot ResolveInRoot(const std::string& requested, const std::filesystem::path& root);

} // namespace perfboard::api
