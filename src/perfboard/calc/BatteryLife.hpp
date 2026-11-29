// BatteryLife (SK-T5): how long a battery lasts (TI SWRA478D §6.3.3, Eq. 5): capacity / average current. The
// average current is usually a power_budget or average_current run, cited by its calc_id (source kind
// "calc"). Self-discharge is not in it yet (BACKLOG B229). Plain C++: no KiCad.

#pragma once

#include "perfboard/calc/CalcReport.hpp"
#include "perfboard/calc/Cited.hpp"

#include <optional>
#include <string_view>

namespace perfboard::calc {

inline constexpr std::string_view k_batteryLifeVersion = "battery_life/1";

// proto BatteryLifeRequest.
struct BatteryLifeRequest
{
    std::optional<CitedNumber> capacityMah;      // at the load and temperature the cell will see
    std::optional<CitedNumber> averageCurrentMa; // e.g. a power_budget or average_current run
};

// proto BatteryLifeResult.
struct BatteryLifeResult
{
    double lifeH = 0.0;
    double lifeDays = 0.0;
    double lifeYears = 0.0; // of 365 days

    bool operator==(const BatteryLifeResult&) const = default;
};

// The life in hours, days and years, with the working and the sources' warnings (SWRA349's on capacity,
// pulses and the cold; self-discharge left out). Refused (INVALID_INPUT) beyond InputChecks: a capacity or
// current not above 0.
[[nodiscard]] CalcOutcome<BatteryLifeResult> CalculateBatteryLife(const BatteryLifeRequest& request);

} // namespace perfboard::calc
