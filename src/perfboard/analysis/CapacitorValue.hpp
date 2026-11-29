// CapacitorValue (D1-T9): a capacitor's capacitance from its value text, as engineers and libraries write it.
//
// "100nF", "0.1uF", "4u7" (the unit as the decimal mark), "4,7uF", "10µF 25V", "10 uF", "22u/16V", "1p5",
// "1F"; and value texts that carry the footprint too, read token by token ("CC1206_100NF_50V_10%_X7R",
// "C_22u_25V_0805"). A bare number ("100") says nothing: pF or µF? Plain C++: no KiCad.

#pragma once

#include <optional>
#include <string_view>

namespace perfboard::analysis {

inline constexpr double k_bulkFarads = 10e-6; // 10 µF: a bulk capacitor, not meant to sit at a pin

// The capacitance in farads, or nothing if the text holds none.
[[nodiscard]] std::optional<double> CapacitanceFarads(std::string_view value);

// At least k_bulkFarads ("10uF" counts, whatever the rounding).
[[nodiscard]] bool IsBulk(double farads) noexcept;

} // namespace perfboard::analysis
