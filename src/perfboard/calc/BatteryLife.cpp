#include "perfboard/calc/BatteryLife.hpp"

#include "perfboard/calc/InputChecks.hpp"
#include "perfboard/calc/MethodSources.hpp"

#include <array>
#include <cmath>
#include <utility>

namespace perfboard::calc {

namespace {

constexpr std::string_view k_name = "battery_life";
constexpr double k_hoursPerDay = 24.0;
constexpr double k_daysPerYear = 365.0;

} // namespace

CalcOutcome<BatteryLifeResult> CalculateBatteryLife(const BatteryLifeRequest& request)
{
    const std::array slots{
        InputSlot{"battery_life.capacity_mah", "mAh", &request.capacityMah, InputUse::k_Required,
                  Range::k_AboveZero},
        InputSlot{"battery_life.average_current_ma", "mA", &request.averageCurrentMa, InputUse::k_Required,
                  Range::k_AboveZero},
    };
    if (std::optional<Refusal> refusal = CheckSources(slots)) {
        return std::move(*refusal);
    }
    if (std::optional<Refusal> refusal = CheckGiven(slots)) {
        return std::move(*refusal);
    }
    if (std::optional<Refusal> refusal = CheckRanges(slots)) {
        return std::move(*refusal);
    }

    Calculation<BatteryLifeResult> calculation;
    BatteryLifeResult& result = calculation.result;
    result.lifeH = GivenValue(request.capacityMah) / GivenValue(request.averageCurrentMa);
    result.lifeDays = result.lifeH / k_hoursPerDay;
    result.lifeYears = result.lifeDays / k_daysPerYear;
    if (!std::isfinite(result.lifeH)) {
        return RefuseTooLarge(k_name);
    }
    CalcReport& report = calculation.report;
    report.methodVersion = k_batteryLifeVersion;
    report.methodSources = {ToSource(k_swra478BatteryLife), ToSource(k_swra349)};
    report.steps = {
        CalcStep{"life_h", "capacity / average current", result.lifeH, "h", ToSource(k_swra478BatteryLife)},
        CalcStep{"life_days", "life_h / 24", result.lifeDays, "days", Arithmetic(k_batteryLifeVersion)},
        CalcStep{"life_years", "life_days / 365", result.lifeYears, "years",
                 Arithmetic(k_batteryLifeVersion)},
    };
    report.inputs = EchoInputs(slots);
    report.warnings = {
        "Self-discharge is not in this answer (BACKLOG B229): take the cell's loss over the life off "
        "capacity_mah yourself, cited.",
        "The rated capacity \"is typically given for a low, steady state current\" (TI SWRA349, p. 4); "
        "under 15 mA and 30 mA pulses some vendors' coin cells gave only \"app. 50% of rated capacity\" "
        "(p. 4). Cite the capacity at this load, and at the coldest temperature it will see, from the "
        "datasheet's figure.",
        "This life is the capacity over the average current only. A cell's internal resistance rises as it "
        "is used (TI SWRA349, p. 6) and in the cold (p. 9), so a peak current it can no longer give can end "
        "the life sooner.",
    };
    return calculation;
}

} // namespace perfboard::calc
