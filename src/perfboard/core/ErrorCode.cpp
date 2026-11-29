#include "perfboard/core/ErrorCode.hpp"

namespace perfboard::core {

std::string_view ToString(const ErrorCode code) noexcept
{
    // No `default`: a new enum value without a name here is a compile warning (-Werror).
    switch (code) {
    case ErrorCode::k_Ok:
        return "ok";
    case ErrorCode::k_InvalidArgument:
        return "invalid_argument";
    case ErrorCode::k_NotFound:
        return "not_found";
    case ErrorCode::k_OutOfRange:
        return "out_of_range";
    case ErrorCode::k_Conflict:
        return "conflict";
    case ErrorCode::k_BudgetExceeded:
        return "budget_exceeded";
    case ErrorCode::k_IoError:
        return "io_error";
    case ErrorCode::k_Internal:
        return "internal";
    }
    // Only reached if someone casts a raw number into ErrorCode.
    return "unknown";
}

} // namespace perfboard::core
