// ErrorCode: the small, fixed list of ways an engine call can fail.
//
// Fast code (Zone A, see docs/CODING_STANDARD.md §3.1) returns an ErrorCode or a Result<T>
// instead of throwing. The enum is [[nodiscard]], so the compiler warns when a caller
// ignores one.

#pragma once

#include <cstdint>
#include <string_view>

namespace perfboard::core {

enum class [[nodiscard]] ErrorCode : std::uint8_t {
    k_Ok = 0,          // no error
    k_InvalidArgument, // the caller passed a value that makes no sense (e.g. a negative width)
    k_NotFound,        // the thing asked for doesn't exist (a part, a net, a layer)
    k_OutOfRange,      // a value is outside the allowed range (e.g. off the board)
    k_Conflict,        // the request clashes with the current state (e.g. a name already used)
    k_BudgetExceeded,  // the job ran out of its time or step budget
    k_IoError,         // a file couldn't be read or written (e.g. no permission)
    k_Internal,        // a bug or an unexpected state inside the engine
};

// A short, stable name for logs and API errors, e.g. "not_found".
// The names are part of the API contract: don't change them, only add new ones.
[[nodiscard]] std::string_view ToString(ErrorCode code) noexcept;

} // namespace perfboard::core
