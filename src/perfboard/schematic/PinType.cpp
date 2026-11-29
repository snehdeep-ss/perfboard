#include "perfboard/schematic/PinType.hpp"

#include <array>

namespace perfboard::schematic {

namespace {

constexpr std::array k_allPinTypes = {
    PinType::k_Input,    PinType::k_Output,        PinType::k_Bidirectional, PinType::k_TriState,
    PinType::k_Passive,  PinType::k_Free,          PinType::k_Unspecified,   PinType::k_PowerIn,
    PinType::k_PowerOut, PinType::k_OpenCollector, PinType::k_OpenEmitter,   PinType::k_NoConnect,
};

} // namespace

std::string_view ToString(const PinType type) noexcept
{
    // No `default`: a new type without a word here is a compile error (-Werror).
    switch (type) {
    case PinType::k_Input:
        return "input";
    case PinType::k_Output:
        return "output";
    case PinType::k_Bidirectional:
        return "bidirectional";
    case PinType::k_TriState:
        return "tri_state";
    case PinType::k_Passive:
        return "passive";
    case PinType::k_Free:
        return "free";
    case PinType::k_Unspecified:
        return "unspecified";
    case PinType::k_PowerIn:
        return "power_in";
    case PinType::k_PowerOut:
        return "power_out";
    case PinType::k_OpenCollector:
        return "open_collector";
    case PinType::k_OpenEmitter:
        return "open_emitter";
    case PinType::k_NoConnect:
        return "no_connect";
    }
    // Only reached if someone casts a raw number into PinType.
    return "unknown";
}

core::Result<PinType> ParsePinType(const std::string_view word) noexcept
{
    for (const PinType type : k_allPinTypes) {
        if (ToString(type) == word) {
            return core::Result<PinType>::FromValue(type);
        }
    }
    return core::Result<PinType>::FromError(core::ErrorCode::k_InvalidArgument);
}

} // namespace perfboard::schematic
