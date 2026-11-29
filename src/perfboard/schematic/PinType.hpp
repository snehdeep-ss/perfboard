// PinType: a pin's electrical type, as KiCad's schematic knows it (input, output, power input, ...). ERC uses
// it to say which pins may meet; the netlist writes it on every pin.

#pragma once

#include "perfboard/core/Result.hpp"

#include <cstdint>
#include <string_view>

namespace perfboard::schematic {

// KiCad's twelve ELECTRICAL_PINTYPE values in KiCad's order (common/pin_type.h, KiCad 137344c0).
enum class PinType : std::uint8_t {
    k_Input,
    k_Output,
    k_Bidirectional,
    k_TriState,
    k_Passive,
    k_Free, // "not internally connected": may be joined to anything
    k_Unspecified,
    k_PowerIn,
    k_PowerOut,
    k_OpenCollector,
    k_OpenEmitter,
    k_NoConnect, // the pin must be left open
};

// The word KiCad's netlist writes for the type, e.g. "power_in", "tri_state". These are KiCad's canonical
// names (GetCanonicalElectricalTypeName in common/pin_type.h, which netlist_exporter_xml.cpp writes as `type`
// and `pintype`), so they are fixed by KiCad's file format.
[[nodiscard]] std::string_view ToString(PinType type) noexcept;

// The type a word of ToString names; k_InvalidArgument for any other word (case matters, as in KiCad).
[[nodiscard]] core::Result<PinType> ParsePinType(std::string_view word) noexcept;

} // namespace perfboard::schematic
