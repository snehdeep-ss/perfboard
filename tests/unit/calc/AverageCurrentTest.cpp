// calc AverageCurrent (SK-T5): TI SWRA478D's worked examples reproduced (Eq. 4 and the spreadsheet on p. 24,
// its connection, advertising and per-day tables), the working and sources, and the refusals.

#include "perfboard/calc/AverageCurrent.hpp"

#include "CalcTestSupport.hpp"

#include <array>
#include <gtest/gtest.h>
#include <string>
#include <string_view>

namespace {

using perfboard::calc::AverageCurrentRequest;
using perfboard::calc::CalculateAverageCurrent;
using perfboard::calc::k_maxNameBytes;
using perfboard::calc::k_maxStates;
using perfboard::calc::RefusalCode;
using perfboard::calc::test_support::AnswerOf;
using perfboard::calc::test_support::Cited;
using perfboard::calc::test_support::ExpectEveryOutputHasItsWorking;
using perfboard::calc::test_support::Ours;
using perfboard::calc::test_support::RefusalOf;
using perfboard::calc::test_support::RefusedInput;
using perfboard::calc::test_support::RefusedMessage;
using perfboard::calc::test_support::WhyRefused;

constexpr double k_tight = 1e-12; // the same sums, done in another order
constexpr double k_msPerUs = 1e-3;
constexpr double k_msPerHour = 3.6e6;

// One row of the spreadsheet: a state, its time in µs and current in mA, as printed.
struct Row
{
    std::string_view name;
    double us;
    double ma;
};

// SWRA478D p. 24, "Activity 2: Connected as slave": a connection event, its eight states.
constexpr std::array k_connection{
    Row{"Re-charge", 83, 3.13},
    Row{"Wake Up & Pre-processing", 931, 3.31},
    Row{"Preparation for Recieve", 261, 3.56},
    Row{"Recieve (RX)", 236, 6.43},
    Row{"RX to TX transition", 141, 5.27},
    Row{"Transmit (TX)", 95, 7.1},
    Row{"Post-Processing (RF)", 394, 3.49},
    Row{"Device goes to Standby", 284, 0.696},
};

// SWRA478D p. 24, "Activity 1: Advertising": an advertising event, its sixteen states (the three channels'
// rows numbered, since a state's name must be its own).
constexpr std::array k_advertising{
    Row{"Re-Charge", 83, 1.6},
    Row{"Wake Up & Pre-Processing", 898, 3.39},
    Row{"Radio Preparation", 220, 3.77},
    Row{"Transmit (TX) 1", 202, 7.19},
    Row{"TX to RX transition 1", 111, 4.43},
    Row{"Recieve (RX) 1", 184, 6.34},
    Row{"RX to TX transition 1", 370, 3.40},
    Row{"Transmit (TX) 2", 202, 7.09},
    Row{"TX to RX transition 2", 111, 4.54},
    Row{"Recieve (RX) 2", 184, 6.39},
    Row{"RX to TX transition 2", 370, 3.36},
    Row{"Transmit (TX) 3", 202, 6.87},
    Row{"TX to RX transition 3", 111, 4.45},
    Row{"Recieve (RX) 3", 184, 6.42},
    Row{"Post-Processing", 409, 3.5},
    Row{"Going to Standby", 230, 0.85},
};

AverageCurrentRequest::State State(const std::string_view name, const double currentMa,
                                   const double durationMs)
{
    return AverageCurrentRequest::State{std::string(name),
                                        Cited(currentMa, "TI SWRA478D", "spreadsheet, p. 24"),
                                        Cited(durationMs, "TI SWRA478D", "spreadsheet, p. 24")};
}

// An event's states, and with `standbyMa` the rest of `intervalMs` in standby.
template <std::size_t TCount>
AverageCurrentRequest Event(const std::array<Row, TCount>& rows, const double standbyMa = 0.0,
                            const double intervalMs = 0.0)
{
    AverageCurrentRequest request;
    double eventMs = 0.0;
    for (const Row& row : rows) {
        request.states.push_back(State(row.name, row.ma, row.us * k_msPerUs));
        eventMs += row.us * k_msPerUs;
    }
    if (intervalMs > 0.0) {
        request.states.push_back(State("Standby", standbyMa, intervalMs - eventMs));
    }
    return request;
}

double AverageOf(const AverageCurrentRequest& request)
{
    const auto outcome = CalculateAverageCurrent(request);
    const auto* answer = AnswerOf(outcome);
    EXPECT_NE(answer, nullptr) << WhyRefused(outcome);
    return answer == nullptr ? -1.0 : answer->result.averageMa;
}

// SWRA478D Eq. 4, p. 24: "((1 s − 2.425 ms) × 0.965 µA + (2.425 ms × 3.619 mA)) / 1 s = 9.74 µA".
TEST(AverageCurrentTest, TiSwra478dEquation4Page24)
{
    AverageCurrentRequest request;
    request.states.push_back(State("connection event", 3.619, 2.425));
    request.states.push_back(State("standby", 0.000965, 1000.0 - 2.425));
    const auto outcome = CalculateAverageCurrent(request);
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_NEAR(answer->result.averageMa * 1000.0, 9.74, 0.005); // printed in µA, to 0.01
    EXPECT_DOUBLE_EQ(answer->result.peakMa, 3.619);
    EXPECT_NEAR(answer->result.cycleMs, 1000.0, k_tight);

    const auto& report = answer->report;
    EXPECT_EQ(report.methodVersion, "average_current/1");
    EXPECT_EQ(report.methodSources.at(0).title, "TI SWRA478D");
    ExpectEveryOutputHasItsWorking(report, {"average_ma", "peak_ma", "cycle_ms"});
    ASSERT_EQ(report.inputs.size(), 4U);
    EXPECT_EQ(report.inputs.at(0).name, "average_current.states[connection event].current_ma");
    EXPECT_EQ(report.inputs.at(3).name, "average_current.states[standby].duration_ms");
    ASSERT_EQ(report.warnings.size(), 2U);
    EXPECT_NE(report.warnings.at(0).find("10.2 µA"), std::string::npos) << report.warnings.at(0);
}

// SWRA478D p. 24, Activity 2: 2425 µs, "Average Current draw during connection event [mA] 3,619931546";
// with 0.965 µA standby over the 1000 ms interval, "Average current draw accounting for sleep [mA] 0,009741".
TEST(AverageCurrentTest, TiSwra478dPage24ConnectionSpreadsheet)
{
    const auto outcome = CalculateAverageCurrent(Event(k_connection));
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_NEAR(answer->result.averageMa, 3.619931546, 5e-10);
    EXPECT_NEAR(answer->result.cycleMs, 2.425, k_tight);
    EXPECT_DOUBLE_EQ(answer->result.peakMa, 7.1);
    EXPECT_NEAR(AverageOf(Event(k_connection, 0.000965, 1000.0)), 0.009741, 5e-7);
}

// SWRA478D p. 24, Activity 1: 4071 µs, "Average Current draw during advertising event [mA] 4,27908"; with
// 1.49 µA standby over the 100 ms interval, "Average current draw accounting for sleep [mA] 0,175630742".
TEST(AverageCurrentTest, TiSwra478dPage24AdvertisingSpreadsheet)
{
    EXPECT_NEAR(AverageOf(Event(k_advertising)), 4.27908, 5e-6);
    EXPECT_NEAR(AverageOf(Event(k_advertising, 0.00149, 100.0)), 0.175630742, 5e-10);
}

// SWRA478D p. 24, "Combined activities", per day: "Average current 0,00751 mA". As printed, with its two
// quirks (docs/research/calc-sources/README.md): its "Connected" row carries the advertising average (0.176
// mA) and "Advertising" the connection's (0.010 mA), and "Shutdown 23 h 22,75" is 22.75 hours. The averages
// are the spreadsheet's full ones (its rounded 0.176 and 0.010 give 0.00753).
TEST(AverageCurrentTest, TiSwra478dPage24CombinedDay)
{
    AverageCurrentRequest day;
    day.states.push_back(State("Connected", 0.175630742, 1.0 * k_msPerHour));
    day.states.push_back(State("Advertising", 0.009741, 0.25 * k_msPerHour));
    day.states.push_back(State("Shutdown", 0.0001, 22.75 * k_msPerHour));
    const auto outcome = CalculateAverageCurrent(day);
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_NEAR(answer->result.averageMa, 0.00751, 5e-6);
    EXPECT_NEAR(answer->result.cycleMs, 24.0 * k_msPerHour, 1e-6);
}

TEST(AverageCurrentTest, EqualInputsGiveEqualReports)
{
    EXPECT_EQ(CalculateAverageCurrent(Event(k_connection, 0.000965, 1000.0)),
              CalculateAverageCurrent(Event(k_connection, 0.000965, 1000.0)));
}

TEST(AverageCurrentTest, BadStatesAreRefused)
{
    EXPECT_EQ(RefusedInput(CalculateAverageCurrent(AverageCurrentRequest{})), "average_current.states");

    AverageCurrentRequest tooMany;
    for (std::size_t i = 0; i <= k_maxStates; ++i) {
        tooMany.states.push_back(State(std::to_string(i), 1.0, 1.0));
    }
    EXPECT_EQ(RefusedInput(CalculateAverageCurrent(tooMany)), "average_current.states");

    AverageCurrentRequest twice;
    twice.states = {State("on", 1.0, 1.0), State("on", 2.0, 1.0)};
    EXPECT_EQ(RefusedMessage(CalculateAverageCurrent(twice)), "average_current.states[on] is named twice");
    AverageCurrentRequest unnamed;
    unnamed.states = {State("on", 1.0, 1.0), State("", 2.0, 1.0)};
    EXPECT_EQ(RefusedMessage(CalculateAverageCurrent(unnamed)), "average_current.states: item 2 has no name");

    AverageCurrentRequest zero;
    zero.states = {State("on", 1.0, 0.0)};
    EXPECT_EQ(RefusedInput(CalculateAverageCurrent(zero)), "average_current.states[on].duration_ms");
    AverageCurrentRequest negative;
    negative.states = {State("on", -1.0, 1.0)};
    EXPECT_EQ(RefusedInput(CalculateAverageCurrent(negative)), "average_current.states[on].current_ma");
    AverageCurrentRequest missing;
    missing.states = {State("on", 1.0, 1.0)};
    missing.states.at(0).durationMs.reset();
    EXPECT_EQ(RefusedMessage(CalculateAverageCurrent(missing)),
              "average_current.states[on].duration_ms is missing");
}

// The request's size before anything else, even the sources: a name over k_maxNameBytes is refused by its
// length.
TEST(AverageCurrentTest, ALongNameIsRefusedFirst)
{
    AverageCurrentRequest request;
    request.states = {State("on", 1.0, 1.0), State(std::string(k_maxNameBytes + 1, 'n'), 1.0, 1.0)};
    perfboard::calc::CitedNumber unsourced = Ours(1.0);
    unsourced.source.kind.clear();
    request.states.at(0).currentMa = unsourced;
    EXPECT_EQ(RefusedMessage(CalculateAverageCurrent(request)),
              "average_current.states: item 2's name is 101 bytes long: it takes at most 100");
}

// SOURCE_MISSING before the names and values are checked.
TEST(AverageCurrentTest, AMissingSourceIsRefusedFirst)
{
    AverageCurrentRequest request;
    request.states = {State("on", -1.0, 0.0), State("on", 1.0, 1.0)};
    request.states.at(1).currentMa = Ours(1.0);
    perfboard::calc::CitedNumber unsourced = Ours(1.0);
    unsourced.source.title.clear();
    request.states.at(1).durationMs = unsourced;
    const auto outcome = CalculateAverageCurrent(request);
    const auto* refusal = RefusalOf(outcome);
    ASSERT_NE(refusal, nullptr);
    EXPECT_EQ(refusal->code, RefusalCode::k_SourceMissing);
    EXPECT_EQ(refusal->input, "average_current.states[on].duration_ms");
}

} // namespace
