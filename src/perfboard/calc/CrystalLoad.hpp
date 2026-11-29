// CrystalLoad (SK-T4): the two equal capacitors that give a crystal its load (ST AN2867 Rev 25 §3.3,
// p. 12–13): CL = CL1·CL2/(CL1 + CL2) + Cs, so with CL1 = CL2 each is 2 × (CL − Cs). Plain C++: no KiCad.

#pragma once

#include "perfboard/calc/CalcReport.hpp"
#include "perfboard/calc/Cited.hpp"

#include <optional>
#include <string_view>

namespace perfboard::calc {

inline constexpr std::string_view k_crystalLoadVersion = "crystal_load/1";

// proto CrystalLoadRequest.
struct CrystalLoadRequest
{
    std::optional<CitedNumber> loadCapacitancePf;  // CL, from the crystal's datasheet
    std::optional<CitedNumber> strayCapacitancePf; // Cs: the microcontroller's pins' plus the board's
};

// proto CrystalLoadResult.
struct CrystalLoadResult
{
    double eachCapacitorPf = 0.0;

    bool operator==(const CrystalLoadResult&) const = default;
};

// The capacitors, with the working and AN2867's warnings. Refused (INVALID_INPUT) beyond CalcReport's checks:
// CL not above 0, Cs below 0, Cs not below CL.
[[nodiscard]] CalcOutcome<CrystalLoadResult> CalculateCrystalLoad(const CrystalLoadRequest& request);

} // namespace perfboard::calc
