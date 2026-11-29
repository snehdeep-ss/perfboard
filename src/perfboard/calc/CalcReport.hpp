// CalcReport (SK, ADR-0018): what every calculation answers besides its numbers, the working step by step,
// the inputs as read, the method's sources and the warnings, and the refusal it gives instead when an input
// is wrong. The checks that make the refusals are in InputChecks.hpp. Plain C++: no KiCad. Not a hot path
// (Zone B): a calculation allocates its strings.

#pragma once

#include "perfboard/calc/Cited.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::calc {

// Why a calculation was refused (the API's ErrorInfo codes, in the order the checks run).
enum class RefusalCode : std::uint8_t {
    k_NotImplemented,  // NOT_IMPLEMENTED: a kind with no calculator
    k_UnsupportedCase, // UNSUPPORTED_CASE: a case with no sourced method yet
    k_SourceMissing,   // SOURCE_MISSING: an input whose source lacks a kind, a title or a locator
    k_InvalidInput,    // INVALID_INPUT: a missing, unused, non-finite or out-of-range input
    k_UnknownName,     // UNKNOWN_NAME: a name the request doesn't define
    k_RailLoop,        // RAIL_LOOP: a rail fed, directly or not, by itself
};

// The API's code: "SOURCE_MISSING", ...
[[nodiscard]] std::string_view CodeName(RefusalCode code) noexcept;

struct Refusal
{
    RefusalCode code = RefusalCode::k_InvalidInput;
    // Its path in the request ("crystal_load.stray_capacitance_pf"), or the calculation's name.
    std::string input;
    std::string message; // what is wrong, naming the input
    std::string hint;    // what to do about it

    bool operator==(const Refusal&) const = default;
};

// An input as the reply echoes it (proto CalcInput).
struct CalcInput
{
    std::string name; // its path in the request
    double value = 0.0;
    std::string unit;
    Source source;

    bool operator==(const CalcInput&) const = default;
};

// One step of the working (proto CalcStep): what it gives (a result's field name, or a step on the way such
// as output_power_mw), the formula as text, its value and unit, and the equation's source.
struct CalcStep
{
    std::string name;
    std::string formula;
    double value = 0.0;
    std::string unit;
    Source source;

    bool operator==(const CalcStep&) const = default;
};

struct CalcReport
{
    std::string methodVersion; // "crystal_load/1": a changed method gets a new number
    // The documents the method comes from; the first is the reply's `method`.
    std::vector<Source> methodSources;
    std::vector<CalcStep> steps;   // in order
    std::vector<CalcInput> inputs; // every input given, in request order
    // What the sources warn about, and what the answer leaves out.
    std::vector<std::string> warnings;

    bool operator==(const CalcReport&) const = default;
};

template <typename TResult> struct Calculation
{
    TResult result;
    CalcReport report;

    bool operator==(const Calculation&) const = default;
};

// What a calculator returns: its answer, or why it gives none.
template <typename TResult> using CalcOutcome = std::variant<Calculation<TResult>, Refusal>;

} // namespace perfboard::calc
