#include "perfboard/calc/CalcReport.hpp"

namespace perfboard::calc {

std::string_view CodeName(const RefusalCode code) noexcept
{
    // No `default`: a new code without a name here is a compile warning (-Werror).
    switch (code) {
    case RefusalCode::k_NotImplemented:
        return "NOT_IMPLEMENTED";
    case RefusalCode::k_UnsupportedCase:
        return "UNSUPPORTED_CASE";
    case RefusalCode::k_SourceMissing:
        return "SOURCE_MISSING";
    case RefusalCode::k_InvalidInput:
        return "INVALID_INPUT";
    case RefusalCode::k_UnknownName:
        return "UNKNOWN_NAME";
    case RefusalCode::k_RailLoop:
        return "RAIL_LOOP";
    }
    return "INTERNAL"; // only if someone casts a raw number into RefusalCode
}

} // namespace perfboard::calc
