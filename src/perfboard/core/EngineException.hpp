// EngineException: the one exception type our own code throws (docs/CODING_STANDARD.md §3.2).
//
// Only setup code throws (Zone B: loading boards, calling KiCad). Fast code never throws; it
// returns ErrorCode or Result<T>. At the process edge (main, later gRPC) every exception is
// caught and turned into an error code plus message, so the caller never sees a crash.

#pragma once

#include "perfboard/core/ErrorCode.hpp"

#include <stdexcept>
#include <string>

namespace perfboard::core {

class EngineException : public std::runtime_error
{
public:
    // `code` must be a real error, not k_Ok. `message` says what went wrong, in plain words.
    EngineException(ErrorCode code, const std::string& message);

    EngineException(const EngineException&) = default;
    EngineException(EngineException&&) noexcept = default;
    EngineException& operator=(const EngineException&) = default;
    EngineException& operator=(EngineException&&) noexcept = default;
    ~EngineException() override;

    [[nodiscard]] ErrorCode GetCode() const noexcept { return m_code; }

private:
    ErrorCode m_code;
};

} // namespace perfboard::core
