#include "perfboard/core/Contracts.hpp"

#include <cstdio>
#include <cstdlib>

namespace perfboard::core {

void ContractFailed(const char* kind, const char* condition, const char* message,
                    const std::source_location where) noexcept
{
    // fprintf, not iostream: it doesn't allocate and is safe to call while things are broken.
    // Its return value is ignored on purpose: we are about to abort anyway.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): fixed format string, checked by -Wformat.
    static_cast<void>(std::fprintf(stderr, "perfboard: %s failed: %s\n  message: %s\n  at: %s:%u (%s)\n",
                                   kind, condition, message, where.file_name(),
                                   static_cast<unsigned>(where.line()), where.function_name()));
    static_cast<void>(std::fflush(stderr));
    std::abort();
}

} // namespace perfboard::core
