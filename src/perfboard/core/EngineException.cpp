#include "perfboard/core/EngineException.hpp"

#include "perfboard/core/Contracts.hpp"

namespace perfboard::core {

EngineException::EngineException(const ErrorCode code, const std::string& message)
    : std::runtime_error(message), m_code(code)
{
    PB_PRECONDITION(code != ErrorCode::k_Ok, "EngineException needs a real error, not k_Ok");
}

// Defined here, not in the header, so the class's hidden type data is emitted in one place.
EngineException::~EngineException() = default;

} // namespace perfboard::core
