#include "perfboard/calc/AverageCurrent.hpp"

#include "perfboard/calc/InputChecks.hpp"
#include "perfboard/calc/MethodSources.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <utility>

namespace perfboard::calc {

namespace {

constexpr std::string_view k_name = "average_current";

std::vector<InputSlot> MakeSlots(const AverageCurrentRequest& request)
{
    std::vector<InputSlot> slots;
    for (const AverageCurrentRequest::State& state : request.states) {
        slots.push_back(InputSlot{std::format("average_current.states[{}].current_ma", state.name), "mA",
                                  &state.currentMa, InputUse::k_Required, Range::k_ZeroOrMore});
        slots.push_back(InputSlot{std::format("average_current.states[{}].duration_ms", state.name), "ms",
                                  &state.durationMs, InputUse::k_Required, Range::k_AboveZero,
                                  "leave out a state that never happens"});
    }
    return slots;
}

// The request's size, before anything else (InputChecks): how many states, and how long their names are.
std::optional<Refusal> CheckSize(const AverageCurrentRequest& request)
{
    if (std::optional<Refusal> refusal =
            CheckCount("average_current.states", request.states.size(), k_maxStates)) {
        return refusal;
    }
    for (std::size_t i = 0; i < request.states.size(); ++i) {
        if (std::optional<Refusal> refusal =
                CheckNameLength("average_current.states", i, "name", request.states[i].name)) {
            return refusal;
        }
    }
    return std::nullopt;
}

} // namespace

CalcOutcome<AverageCurrentResult> CalculateAverageCurrent(const AverageCurrentRequest& request)
{
    if (std::optional<Refusal> refusal = CheckSize(request)) {
        return std::move(*refusal);
    }
    const std::vector<InputSlot> slots = MakeSlots(request);
    if (std::optional<Refusal> refusal = CheckSources(slots)) {
        return std::move(*refusal);
    }
    if (std::optional<Refusal> refusal = CheckNames("average_current.states", NamesOf(request.states))) {
        return std::move(*refusal);
    }
    if (std::optional<Refusal> refusal = CheckGiven(slots)) {
        return std::move(*refusal);
    }
    if (std::optional<Refusal> refusal = CheckRanges(slots)) {
        return std::move(*refusal);
    }

    double chargeMaMs = 0.0; // Σ current × duration
    Calculation<AverageCurrentResult> calculation;
    AverageCurrentResult& result = calculation.result;
    for (const AverageCurrentRequest::State& state : request.states) {
        const double currentMa = GivenValue(state.currentMa);
        const double durationMs = GivenValue(state.durationMs);
        chargeMaMs += currentMa * durationMs;
        result.cycleMs += durationMs;
        result.peakMa = std::max(result.peakMa, currentMa);
    }
    result.averageMa = chargeMaMs / result.cycleMs;
    if (!std::isfinite(result.averageMa) || !std::isfinite(result.cycleMs)) {
        return RefuseTooLarge(k_name);
    }
    CalcReport& report = calculation.report;
    report.methodVersion = k_averageCurrentVersion;
    report.methodSources = {ToSource(k_swra478AverageCurrent)};
    report.steps = {
        CalcStep{"cycle_ms", "Σ duration", result.cycleMs, "ms", Arithmetic(k_averageCurrentVersion)},
        CalcStep{"average_ma", "Σ (current × duration) / Σ duration", result.averageMa, "mA",
                 ToSource(k_swra478Averaging)},
        CalcStep{"peak_ma", "the largest state's current", result.peakMa, "mA",
                 Arithmetic(k_averageCurrentVersion)},
    };
    report.inputs = EchoInputs(slots);
    report.warnings = {
        "A measured average can differ from this: the same connection measured about 10.2 µA against 9.74 µA "
        "calculated (TI SWRA478D, p. 21 and Eq. 4).",
        "\"Measurements should be performed on hardware in a controlled environment and under the target "
        "application scenario\" (TI SWRA478D, p. 3).",
    };
    return calculation;
}

} // namespace perfboard::calc
