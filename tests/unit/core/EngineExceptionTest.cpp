// Tests for EngineException (perfboard/core/EngineException.hpp).

#include "perfboard/core/EngineException.hpp"

#include "perfboard/core/ErrorCode.hpp"

#include <exception>
#include <gtest/gtest.h>
#include <string>
#include <type_traits>

namespace {

using perfboard::core::EngineException;
using perfboard::core::ErrorCode;

// Callers may catch it as a plain std::exception (main does, as a last resort).
static_assert(std::is_base_of_v<std::exception, EngineException>);

TEST(EngineExceptionTest, CarriesCodeAndMessage)
{
    try {
        throw EngineException(ErrorCode::k_NotFound, "board not found: a.kicad_pcb");
    } catch (const EngineException& error) {
        EXPECT_EQ(error.GetCode(), ErrorCode::k_NotFound);
        EXPECT_EQ(std::string(error.what()), "board not found: a.kicad_pcb");
        return;
    }
    FAIL() << "EngineException was not caught as itself";
}

} // namespace
