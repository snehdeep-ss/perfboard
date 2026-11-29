// PowerBudget (SK-T5): what each rail carries in each mode, through its regulator, back to the battery. A
// rail's output current is its loads' currents plus what the rails it feeds draw; its input is that through
// its regulator: none, the same current; linear, plus its own current (TI SBVA027 Eq. 1); switching, input
// power = output power × 100 / η (TI LM26420 Eq. 17–18). The battery's average weights each mode by its
// duration (TI SWRA478D's averaging, Eq. 1 and 3). Plain C++: no KiCad.

#pragma once

#include "perfboard/calc/CalcReport.hpp"
#include "perfboard/calc/Cited.hpp"
#include "perfboard/calc/RegulatorKind.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::calc {

inline constexpr std::string_view k_powerBudgetVersion = "power_budget/1";
// Caps that keep a reply small (a step per rail, mode and quantity); a real board needs far fewer.
inline constexpr std::size_t k_maxModes = 32;
inline constexpr std::size_t k_maxRails = 64;
inline constexpr std::size_t k_maxLoads = 256;

// proto PowerBudgetRequest.
struct PowerBudgetRequest
{
    struct Mode
    {
        std::string name;
        std::optional<CitedNumber> durationMs; // e.g. a day of modes, each mode's hours as ms
    };
    struct ModeValue
    {
        std::string mode;
        std::optional<CitedNumber> value;
    };
    struct Rail
    {
        std::string name;
        std::string fedBy;                   // another rail's name; empty: the battery
        std::optional<CitedNumber> voltageV; // a rail with no regulator: its feed's voltage
        RegulatorKind regulator = RegulatorKind::k_Unspecified;
        std::vector<ModeValue> groundCurrentMa;   // linear: one per mode, or none (left out, and said so)
        std::vector<ModeValue> efficiencyPercent; // switching: one per mode, at that mode's load
    };
    struct Load
    {
        std::string name;
        std::string rail;
        std::vector<ModeValue> currentMa; // one per mode
    };

    std::optional<CitedNumber> batteryVoltageV;
    std::vector<Mode> modes;
    std::vector<Rail> rails;
    std::vector<Load> loads;
};

// proto PowerBudgetResult.
struct PowerBudgetResult
{
    struct RailMode
    {
        std::string rail;
        std::string mode;
        double currentMa = 0.0; // the rail's output: its loads and the rails it feeds
        double powerMw = 0.0;
        double regulatorLossMw = 0.0;

        bool operator==(const RailMode&) const = default;
    };
    struct BatteryMode
    {
        std::string mode;
        double currentMa = 0.0;
        double powerMw = 0.0;

        bool operator==(const BatteryMode&) const = default;
    };

    std::vector<RailMode> railModes; // rails in the request's order, modes in theirs
    std::vector<BatteryMode> battery;
    double batteryAverageMa = 0.0; // over the modes' durations: battery_life's input
    double batteryPeakMa = 0.0;    // the largest mode's

    bool operator==(const PowerBudgetResult&) const = default;
};

// The budget, with the working and the sources' warnings. Refused beyond InputChecks, in this order: first
// of all, as the request's size, INVALID_INPUT for no modes, rails or loads, more than the caps, a list of
// values by mode longer than k_maxModes, or a name or reference over k_maxNameBytes; then, after the sources,
// INVALID_INPUT for an item with no name or a name used twice; a rail's regulator not set; a load with no
// rail; a value missing for a mode (a load's current, a switcher's efficiency, a linear rail's own current
// when it gives any) or given twice; a rail with no regulator whose voltage isn't its feed's, or a linear
// rail above its feed. UNKNOWN_NAME for a rail's feed, a load's rail or a mode that the request doesn't
// define. RAIL_LOOP for a rail fed, directly or not, by itself.
[[nodiscard]] CalcOutcome<PowerBudgetResult> CalculatePowerBudget(const PowerBudgetRequest& request);

} // namespace perfboard::calc
