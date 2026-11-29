// Validate: is a design consistent with itself? Each problem names the items, so a person can fix it. This is
// only the design's own consistency; the rules of the schematic ops come with the op planner (M8b-T5).

#pragma once

#include "perfboard/schematic/Design.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

enum class DesignProblemCode : std::uint8_t {
    k_DuplicateRefdes,    // two parts with one refdes
    k_UnknownPart,        // a net pin or a no-connect pin names a part that does not exist
    k_UnknownPin,         // ... names a pin its part does not have
    k_PinOnTwoNets,       // one pin on two or more nets
    k_NoConnectOnNet,     // a pin marked no-connect that is also on a net
    k_UnknownSheet,       // a part on a sheet the design does not have
    k_EmptyNetName,       // a net with no name
    k_DuplicateNetName,   // two nets with one name
    k_DuplicatePinNumber, // one part with two pins of one number (stacked pins: not supported in M8b-1)
    k_EmptyNet,           // a net with no pin
    k_DuplicateSheetName, // two sheets with one name
    k_UnknownParentSheet, // a sheet whose parent the design does not have
};

// A short, stable name, e.g. "duplicate_refdes". Part of the API: never change one, only add.
[[nodiscard]] std::string_view ToString(DesignProblemCode code) noexcept;

struct DesignProblem
{
    DesignProblemCode code = DesignProblemCode::k_DuplicateRefdes;
    std::string text; // plain English naming the items: "pin R1.1 is on 2 nets: GND, VCC"

    auto operator<=>(const DesignProblem&) const = default;
};

// Every problem of the design, sorted by code, then text. Empty: the design is consistent.
[[nodiscard]] std::vector<DesignProblem> Validate(const Design& design);

} // namespace perfboard::schematic
