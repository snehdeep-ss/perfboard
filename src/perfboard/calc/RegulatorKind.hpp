// RegulatorKind (SK): how a regulator makes its output from its input (proto RegulatorKind). Regulator heat
// takes linear or switching; a power budget's rail (SK-T5) also none.

#pragma once

#include <cstdint>

namespace perfboard::calc {

enum class RegulatorKind : std::uint8_t {
    k_Unspecified, // not set
    k_None,        // a switch or a wire: input current = output current, the same voltage
    k_Linear,      // input current = output current + its own (ground-pin) current
    k_Switching,   // input power = output power / efficiency
};

} // namespace perfboard::calc
