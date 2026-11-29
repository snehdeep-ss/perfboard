#include "perfboard/api/RootPaths.hpp"

#include <algorithm>
#include <system_error>

namespace perfboard::api {

PathInRoot ResolveInRoot(const std::string& requested, const std::filesystem::path& root)
{
    std::error_code failed;
    const std::filesystem::path given(requested);
    const std::filesystem::path path =
        std::filesystem::canonical(given.is_absolute() ? given : root / given, failed);
    if (failed) {
        return {{}, PathInRoot::Problem::k_NotFound};
    }
    const auto [rootEnd, pathAt] = std::ranges::mismatch(root, path);
    if (rootEnd != root.end()) {
        return {{}, PathInRoot::Problem::k_OutsideRoot};
    }
    return {path, PathInRoot::Problem::k_None};
}

} // namespace perfboard::api
