// AverageCurrent (SK-T5): the average current over a cycle of states (TI SWRA478D §6.3.3, Eq. 1 and 3):
// Σ current × duration / Σ duration. A day of modes is a cycle too, each mode's hours as its duration in ms.
// Plain C++: no KiCad.

#pragma once

#include "perfboard/calc/CalcReport.hpp"
#include "perfboard/calc/Cited.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::calc {

inline constexpr std::string_view k_averageCurrentVersion = "average_current/1";
inline constexpr std::size_t k_maxStates = 256; // keeps a reply small; a real profile has far fewer

// proto AverageCurrentRequest.
struct AverageCurrentRequest
{
    struct State
    {
        std::string name;
        std::optional<CitedNumber> currentMa;
        std::optional<CitedNumber> durationMs;
    };
    std::vector<State> states;
};

// proto AverageCurrentResult.
struct AverageCurrentResult
{
    double averageMa = 0.0;
    double peakMa = 0.0; // the largest state's current
    double cycleMs = 0.0;

    bool operator==(const AverageCurrentResult&) const = default;
};

// The average, peak and cycle, with the working and SWRA478D's warnings. Refused (INVALID_INPUT) beyond
// InputChecks: no states or more than k_maxStates, or a name over k_maxNameBytes (first of all, as the
// request's size); a state with no name or a name used twice; a current below 0; a duration not above 0.
[[nodiscard]] CalcOutcome<AverageCurrentResult> CalculateAverageCurrent(const AverageCurrentRequest& request);

} // namespace perfboard::calc
