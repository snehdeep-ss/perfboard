// RegulatorHeat (SK-T4): a regulator's loss, its junction temperature and the limits that keep the junction
// at its maximum. Linear (TI SBVA027 §2): loss = (Vin − Vout) × Iout + I_GND × Vin, all of it in the chip.
// Switching (TI LM26420 §8.2.1.2.5, TI SNVA951): loss = Pout × (100/η − 1), and the chip's part is the loss
// less the part outside it (the inductor's). Both: junction = ambient + chip loss × θJA (θJA: how many °C the
// chip rises above the air per watt it turns into heat). Plain C++: no KiCad.

#pragma once

#include "perfboard/calc/CalcReport.hpp"
#include "perfboard/calc/Cited.hpp"
#include "perfboard/calc/RegulatorKind.hpp"

#include <optional>
#include <string_view>

namespace perfboard::calc {

inline constexpr std::string_view k_regulatorHeatVersion = "regulator_heat/1";

// proto RegulatorHeatRequest.
struct RegulatorHeatRequest
{
    RegulatorKind kind = RegulatorKind::k_Unspecified; // linear or switching
    std::optional<CitedNumber> inputVoltageV;
    std::optional<CitedNumber> outputVoltageV;
    std::optional<CitedNumber> outputCurrentMa;
    // Linear: its own current (left out: not counted, and the answer says so).
    std::optional<CitedNumber> groundCurrentMa;
    std::optional<CitedNumber> efficiencyPercent; // switching: at this load and temperature
    // Switching: the part of the loss outside the chip, the inductor's (left out: 0).
    std::optional<CitedNumber> outsideLossMw;
    std::optional<CitedNumber> thetaJaCPerW; // junction to air
    std::optional<CitedNumber> ambientC;
    std::optional<CitedNumber> maxJunctionC;
};

// proto RegulatorHeatResult.
struct RegulatorHeatResult
{
    double lossMw = 0.0;     // all the regulator's loss
    double chipLossMw = 0.0; // the part that heats the chip
    double junctionC = 0.0;
    double marginC = 0.0;     // maxJunctionC − junctionC (below 0: too hot)
    double maxAmbientC = 0.0; // the hottest ambient that keeps the junction at maxJunctionC
    // The largest θJA that keeps the junction at maxJunctionC at this ambient; infinite when the chip loses
    // nothing.
    double maxThetaJaCPerW = 0.0;
    // Linear: the largest Vin − Vout at this current (below 0: even none is cool enough).
    std::optional<double> maxDropV;
    // Linear: the largest current at this Vin − Vout (below 0: even none is cool enough); not set when
    // Vin = Vout (the current adds no heat).
    std::optional<double> maxOutputCurrentMa;

    bool operator==(const RegulatorHeatResult&) const = default;
};

// The loss, the junction and the limits, with the working and the sources' warnings. Refused (INVALID_INPUT)
// beyond CalcReport's checks: a kind not linear or switching; Vin, Vout, Iout or θJA not above 0; I_GND or
// the outside loss below 0; an efficiency not above 0 or above 100; an ambient below absolute zero, or not
// below the maximum junction; linear Vout above Vin (equal is allowed); an outside loss above the whole loss.
[[nodiscard]] CalcOutcome<RegulatorHeatResult> CalculateRegulatorHeat(const RegulatorHeatRequest& request);

} // namespace perfboard::calc
