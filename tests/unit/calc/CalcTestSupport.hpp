// Helpers for the calc unit tests: a cited number, the answer or refusal of a calculation, and a check of
// an answer's working.

#pragma once

#include "perfboard/calc/CalcReport.hpp"
#include "perfboard/calc/Cited.hpp"
#include "perfboard/calc/InputChecks.hpp"

#include <algorithm>
#include <array>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::calc::test_support {

// A number from a document: `title` and `locator` name where it is printed.
inline CitedNumber Cited(const double value, std::string title, std::string locator)
{
    return CitedNumber{value, Source{"app_note", std::move(title), std::move(locator), {}}};
}

// A number that is our own choice (a test's what-if), cited as the design doc does: kind "user".
inline CitedNumber Ours(const double value)
{
    return CitedNumber{value, Source{"user", "our choice", "tests/unit/calc", {}}};
}

// The answer, or null for a refusal.
template <typename TResult> const Calculation<TResult>* AnswerOf(const CalcOutcome<TResult>& outcome)
{
    return std::get_if<Calculation<TResult>>(&outcome);
}

// The refusal, or null for an answer.
template <typename TResult> const Refusal* RefusalOf(const CalcOutcome<TResult>& outcome)
{
    return std::get_if<Refusal>(&outcome);
}

// The refusal's message, for a failed test's output ("" for an answer).
template <typename TResult> std::string WhyRefused(const CalcOutcome<TResult>& outcome)
{
    const Refusal* refusal = RefusalOf(outcome);
    return refusal == nullptr ? std::string()
                              : std::string(CodeName(refusal->code)) + ": " + refusal->message;
}

// The input a refusal names, or "(answered)".
template <typename TResult> std::string RefusedInput(const CalcOutcome<TResult>& outcome)
{
    const Refusal* refusal = RefusalOf(outcome);
    return refusal == nullptr ? std::string("(answered)") : refusal->input;
}

// A refusal's message, or "(answered)".
template <typename TResult> std::string RefusedMessage(const CalcOutcome<TResult>& outcome)
{
    const Refusal* refusal = RefusalOf(outcome);
    return refusal == nullptr ? std::string("(answered)") : refusal->message;
}

// Every output in `names` has a step with a formula, and every step and method source would pass
// CheckSources.
inline void ExpectEveryOutputHasItsWorking(const CalcReport& report, const std::vector<std::string>& names)
{
    const auto isCited = [](const Source& source) {
        const std::optional<CitedNumber> number = CitedNumber{0.0, source};
        const std::array slots{InputSlot{"step", "", &number, InputUse::k_Required}};
        return !CheckSources(slots).has_value();
    };
    for (const std::string& name : names) {
        const auto step = std::ranges::find(report.steps, name, &CalcStep::name);
        if (step == report.steps.end()) {
            ADD_FAILURE() << name << " has no step";
            continue;
        }
        EXPECT_FALSE(step->formula.empty()) << name;
        EXPECT_FALSE(step->unit.empty()) << name;
    }
    for (const CalcStep& step : report.steps) {
        EXPECT_TRUE(isCited(step.source)) << step.name;
    }
    EXPECT_FALSE(report.methodSources.empty());
    for (const Source& source : report.methodSources) {
        EXPECT_TRUE(isCited(source)) << source.title;
    }
}

} // namespace perfboard::calc::test_support
