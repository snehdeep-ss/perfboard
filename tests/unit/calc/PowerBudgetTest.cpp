// calc PowerBudget (SK-T5): TI LM26420's Table 3 reproduced as a one-rail budget, a two-mode rail tree worked
// by hand, the working and warnings, and the refusals in the contract's order (docs/design/calculators.md).

#include "perfboard/calc/PowerBudget.hpp"

#include "CalcTestSupport.hpp"

#include <algorithm>
#include <cstddef>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using perfboard::calc::CalculatePowerBudget;
using perfboard::calc::CitedNumber;
using perfboard::calc::k_maxModes;
using perfboard::calc::PowerBudgetRequest;
using perfboard::calc::RefusalCode;
using perfboard::calc::RegulatorKind;
using perfboard::calc::test_support::AnswerOf;
using perfboard::calc::test_support::Cited;
using perfboard::calc::test_support::ExpectEveryOutputHasItsWorking;
using perfboard::calc::test_support::Ours;
using perfboard::calc::test_support::RefusalOf;
using perfboard::calc::test_support::RefusedInput;
using perfboard::calc::test_support::RefusedMessage;
using perfboard::calc::test_support::WhyRefused;

using Request = PowerBudgetRequest;
constexpr double k_tight = 1e-9; // the same sums, done in another order
constexpr double k_msPerHour = 3.6e6;

Request::ModeValue In(std::string mode, const double value)
{
    return Request::ModeValue{std::move(mode), Ours(value)};
}

Request::Rail Rail(std::string name, std::string fedBy, const double voltageV, const RegulatorKind regulator)
{
    return Request::Rail{std::move(name), std::move(fedBy), Ours(voltageV), regulator, {}, {}};
}

Request::Load Load(std::string name, std::string rail, std::vector<Request::ModeValue> currentMa)
{
    return Request::Load{std::move(name), std::move(rail), std::move(currentMa)};
}

// TI LM26420 (SNVS579L) Table 3, p. 25: 5 V in, 1.2 V out at 2 A, η 86.2 % (P_LOSS 384 mW).
Request Lm26420Table3()
{
    const std::string title = "TI LM26420 (SNVS579L)";
    Request request;
    request.batteryVoltageV = Cited(5.0, title, "Table 3, p. 25");
    request.modes = {Request::Mode{"on", Ours(1000.0)}};
    Request::Rail rail = Rail("1V2", "", 1.2, RegulatorKind::k_Switching);
    rail.voltageV = Cited(1.2, title, "Table 3, p. 25");
    rail.efficiencyPercent = {Request::ModeValue{"on", Cited(86.2, title, "Table 3, p. 25")}};
    request.rails = {rail};
    request.loads = {Load("load", "1V2", {Request::ModeValue{"on", Cited(2000.0, title, "Table 3, p. 25")}})};
    return request;
}

// A 3.7 V cell feeds a 3V3 switcher (90 % active, 60 % asleep); 3V3 feeds a 1V8 linear regulator (its own
// current 0.05 and 0.001 mA) and, through a switch, a sensor rail. Active 1 h a day, asleep 23 h.
Request Tree()
{
    Request request;
    request.batteryVoltageV = Ours(3.7);
    request.modes = {Request::Mode{"active", Ours(1.0 * k_msPerHour)},
                     Request::Mode{"sleep", Ours(23.0 * k_msPerHour)}};
    Request::Rail main = Rail("3V3", "", 3.3, RegulatorKind::k_Switching);
    main.efficiencyPercent = {In("active", 90.0), In("sleep", 60.0)};
    Request::Rail core = Rail("1V8", "3V3", 1.8, RegulatorKind::k_Linear);
    core.groundCurrentMa = {In("active", 0.05), In("sleep", 0.001)};
    request.rails = {main, core, Rail("SENSOR", "3V3", 3.3, RegulatorKind::k_None)};
    request.loads = {Load("mcu", "1V8", {In("active", 10.0), In("sleep", 0.002)}),
                     Load("radio", "3V3", {In("active", 20.0), In("sleep", 0.0)}),
                     Load("sensor", "SENSOR", {In("active", 1.0), In("sleep", 0.01)})};
    return request;
}

bool HasWarningWith(const perfboard::calc::CalcReport& report, const std::string_view words)
{
    return std::ranges::any_of(report.warnings, [words](const std::string& warning) {
        return warning.find(words) != std::string::npos;
    });
}

// LM26420 Table 3: 2.4 W out, 384 mW lost; so the 5 V input carries 2.784 W, 556.8 mA.
TEST(PowerBudgetTest, TiLm26420Page25Table3)
{
    const auto outcome = CalculatePowerBudget(Lm26420Table3());
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    const auto& result = answer->result;
    ASSERT_EQ(result.railModes.size(), 1U);
    EXPECT_EQ(result.railModes.at(0).rail, "1V2");
    EXPECT_EQ(result.railModes.at(0).mode, "on");
    EXPECT_NEAR(result.railModes.at(0).currentMa, 2000.0, k_tight);
    EXPECT_NEAR(result.railModes.at(0).powerMw, 2400.0, k_tight);
    EXPECT_NEAR(result.railModes.at(0).regulatorLossMw, 384.0, 0.5); // printed to the mW
    ASSERT_EQ(result.battery.size(), 1U);
    EXPECT_NEAR(result.battery.at(0).powerMw, 2400.0 * 100.0 / 86.2, k_tight);
    EXPECT_NEAR(result.battery.at(0).currentMa, 2400.0 * 100.0 / 86.2 / 5.0, k_tight);
    EXPECT_NEAR(result.batteryAverageMa, 556.8, 0.05);
    EXPECT_NEAR(result.batteryPeakMa, result.batteryAverageMa, k_tight);

    const auto& report = answer->report;
    EXPECT_EQ(report.methodVersion, "power_budget/1");
    ExpectEveryOutputHasItsWorking(report, {"rail_modes[1V2][on].current_ma", "rail_modes[1V2][on].power_mw",
                                            "rail_modes[1V2][on].regulator_loss_mw",
                                            "rail_modes[1V2][on].input_current_ma", "battery[on].current_ma",
                                            "battery[on].power_mw", "battery_average_ma", "battery_peak_ma"});
    EXPECT_EQ(report.inputs.size(), 5U);
    EXPECT_EQ(report.inputs.at(3).name, "power_budget.rails[1V2].efficiency_percent[on]");
    EXPECT_TRUE(HasWarningWith(report, "Efficiency vs Load"));
}

// The tree, worked by hand. Active: 1V8 carries 10 mA and draws 10.05 mA from 3V3, losing (3.3 − 1.8) × 10 +
// 0.05 × 3.3 = 15.165 mW; SENSOR 1 mA; 3V3 carries 20 + 10.05 + 1 = 31.05 mA, 102.465 mW, loses 102.465 ×
// (100/90 − 1) = 11.385 mW and draws (102.465 + 11.385) / 3.7 mA. Asleep: 1V8 0.002 mA in, 0.003 out of 3V3;
// 3V3 carries 0.013 mA, 0.0429 mW, loses 0.0429 × (100/60 − 1) and draws (0.0429 + 0.0286) / 3.7 mA.
TEST(PowerBudgetTest, ARailTreeInTwoModes)
{
    const auto outcome = CalculatePowerBudget(Tree());
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    const auto& rails = answer->result.railModes;
    ASSERT_EQ(rails.size(), 6U); // rails in request order, modes in theirs
    EXPECT_EQ(rails.at(0).rail, "3V3");
    EXPECT_EQ(rails.at(1).mode, "sleep");
    EXPECT_EQ(rails.at(2).rail, "1V8");
    EXPECT_NEAR(rails.at(0).currentMa, 31.05, k_tight);
    EXPECT_NEAR(rails.at(0).powerMw, 102.465, k_tight);
    EXPECT_NEAR(rails.at(0).regulatorLossMw, 11.385, k_tight);
    EXPECT_NEAR(rails.at(1).currentMa, 0.013, k_tight);
    EXPECT_NEAR(rails.at(1).regulatorLossMw, 0.0286, k_tight);
    EXPECT_NEAR(rails.at(2).currentMa, 10.0, k_tight);
    EXPECT_NEAR(rails.at(2).regulatorLossMw, 15.165, k_tight);
    EXPECT_NEAR(rails.at(3).regulatorLossMw, 1.5 * 0.002 + 0.001 * 3.3, k_tight);
    EXPECT_NEAR(rails.at(4).currentMa, 1.0, k_tight);
    EXPECT_EQ(rails.at(4).regulatorLossMw, 0.0);

    const double activeMa = (102.465 + 11.385) / 3.7;
    const double sleepMa = (0.0429 + 0.0286) / 3.7;
    const auto& battery = answer->result.battery;
    ASSERT_EQ(battery.size(), 2U);
    EXPECT_NEAR(battery.at(0).currentMa, activeMa, k_tight);
    EXPECT_NEAR(battery.at(1).currentMa, sleepMa, k_tight);
    EXPECT_NEAR(battery.at(0).powerMw, 3.7 * activeMa, k_tight);
    EXPECT_NEAR(answer->result.batteryAverageMa, (activeMa * 1.0 + sleepMa * 23.0) / 24.0, k_tight);
    EXPECT_NEAR(answer->result.batteryPeakMa, activeMa, k_tight);

    const auto& report = answer->report;
    EXPECT_EQ(report.steps.size(), 3U * 2U * 4U + 2U * 2U + 2U);
    ExpectEveryOutputHasItsWorking(report,
                                   {"rail_modes[SENSOR][sleep].input_current_ma",
                                    "rail_modes[1V8][active].regulator_loss_mw", "battery[sleep].power_mw"});
    ASSERT_EQ(report.methodSources.size(), 4U); // SWRA478D, SBVA027, LM26420 twice
    EXPECT_TRUE(HasWarningWith(report, "B228"));
    EXPECT_FALSE(HasWarningWith(report, "no ground_current_ma"));
}

TEST(PowerBudgetTest, ALinearRailWithoutItsOwnCurrentSaysSo)
{
    Request request = Tree();
    request.rails.at(1).groundCurrentMa.clear();
    const auto outcome = CalculatePowerBudget(request);
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_NEAR(answer->result.railModes.at(2).regulatorLossMw, 15.0, k_tight);
    EXPECT_TRUE(HasWarningWith(answer->report, "1V8: no ground_current_ma"));
    EXPECT_FALSE(HasWarningWith(answer->report, "B228"));
}

TEST(PowerBudgetTest, EqualInputsGiveEqualReports)
{
    EXPECT_EQ(CalculatePowerBudget(Tree()), CalculatePowerBudget(Tree()));
}

// INVALID_INPUT for `request`, naming `input`.
void ExpectInvalid(const Request& request, const std::string_view input)
{
    const auto outcome = CalculatePowerBudget(request);
    const auto* refusal = RefusalOf(outcome);
    ASSERT_NE(refusal, nullptr) << "expected a refusal for " << input;
    EXPECT_EQ(refusal->code, RefusalCode::k_InvalidInput) << refusal->message;
    EXPECT_EQ(refusal->input, input) << refusal->message;
}

TEST(PowerBudgetTest, BadListsAndValuesAreRefused)
{
    Request request = Tree();
    request.modes.at(1).durationMs.reset(); // a mode with no duration
    ExpectInvalid(request, "power_budget.modes[sleep].duration_ms");
    request = Tree();
    request.modes.at(1).durationMs = Ours(0.0);
    ExpectInvalid(request, "power_budget.modes[sleep].duration_ms");
    request = Tree();
    request.loads.at(2).rail.clear(); // a load with no rail
    ExpectInvalid(request, "power_budget.loads[sensor].rail");
    request = Tree();
    request.rails.at(2).name = "1V8";
    ExpectInvalid(request, "power_budget.rails[1V8]");
    request = Tree();
    request.rails.at(0).regulator = RegulatorKind::k_Unspecified;
    ExpectInvalid(request, "power_budget.rails[3V3].regulator");
    request = Tree();
    request.rails.at(0).efficiencyPercent.pop_back(); // no efficiency for a mode
    ExpectInvalid(request, "power_budget.rails[3V3].efficiency_percent[sleep]");
    request = Tree();
    request.rails.at(0).efficiencyPercent.push_back(In("sleep", 70.0));
    EXPECT_EQ(RefusedMessage(CalculatePowerBudget(request)),
              "power_budget.rails[3V3].efficiency_percent[sleep] is given 2 times");
    request = Tree();
    request.rails.at(1).groundCurrentMa.pop_back(); // some modes but not all
    ExpectInvalid(request, "power_budget.rails[1V8].ground_current_ma[sleep]");
    request = Tree();
    request.loads.at(0).currentMa.pop_back();
    ExpectInvalid(request, "power_budget.loads[mcu].current_ma[sleep]");
    request = Tree();
    request.rails.at(2).voltageV = Ours(3.0); // a switch can't change the voltage
    ExpectInvalid(request, "power_budget.rails[SENSOR].voltage_v");
    request = Tree();
    request.rails.at(1).voltageV = Ours(5.0); // a linear regulator above its feed
    ExpectInvalid(request, "power_budget.rails[1V8].voltage_v");
    request = Tree();
    request.rails.at(1).efficiencyPercent = {In("active", 50.0)}; // a switcher's input on a linear rail
    ExpectInvalid(request, "power_budget.rails[1V8].efficiency_percent");
    request = Tree();
    request.rails.at(0).groundCurrentMa = {Request::ModeValue{"active", std::nullopt}}; // even with no value
    ExpectInvalid(request, "power_budget.rails[3V3].ground_current_ma");
    request = Tree();
    request.rails.at(0).regulator =
        static_cast<RegulatorKind>(7); // not a kind at all (a proto enum's future value)
    ExpectInvalid(request, "power_budget.rails[3V3].regulator");
    request = Tree();
    request.loads.at(2).rail = " ";
    ExpectInvalid(request, "power_budget.loads[sensor].rail");
    request = Tree();
    request.rails.at(0).efficiencyPercent.at(1).value = Ours(100.5);
    ExpectInvalid(request, "power_budget.rails[3V3].efficiency_percent[sleep]");
    request = Tree();
    request.loads.clear();
    ExpectInvalid(request, "power_budget.loads");
    request = Tree();
    for (std::size_t i = request.modes.size(); i <= k_maxModes; ++i) {
        request.modes.push_back(Request::Mode{std::to_string(i), Ours(1.0)});
    }
    ExpectInvalid(request, "power_budget.modes");
}

// The sizes are checked before the names, so a list far over its cap is refused at once, whatever it holds.
TEST(PowerBudgetTest, AListOverItsCapIsRefusedBeforeItsNames)
{
    Request request = Tree();
    for (int i = 0; i < 1000; ++i) {
        request.loads.push_back(Load("same", "3V3", {In("active", 1.0), In("sleep", 0.0)}));
    }
    const auto outcome = CalculatePowerBudget(request);
    const auto* refusal = RefusalOf(outcome);
    ASSERT_NE(refusal, nullptr);
    EXPECT_EQ(refusal->input, "power_budget.loads");
    EXPECT_EQ(refusal->message, "power_budget.loads has 1003 items: it takes 1 to 256");
}

// The request's size before anything else, even the sources (SK-T7): a name or a reference over
// k_maxNameBytes, or a list of values longer than one per mode. Each name is repeated in many paths, so a
// long one would cost in proportion to everything that names it.
TEST(PowerBudgetTest, ARequestOverItsSizeIsRefusedFirst)
{
    const std::string huge(std::size_t{1} << 20U, 'n');
    Request longRail = Tree();
    CitedNumber unsourced = Ours(3.7);
    unsourced.source.locator.clear();
    longRail.batteryVoltageV = unsourced;
    longRail.rails.at(1).name = huge;
    EXPECT_EQ(RefusedMessage(CalculatePowerBudget(longRail)),
              "power_budget.rails: item 2's name is 1048576 bytes long: it takes at most 100");
    Request longFeed = Tree();
    longFeed.rails.at(2).fedBy = huge;
    EXPECT_EQ(RefusedInput(CalculatePowerBudget(longFeed)), "power_budget.rails");
    Request longMode = Tree();
    longMode.loads.at(0).currentMa.at(1).mode = huge;
    EXPECT_EQ(
        RefusedMessage(CalculatePowerBudget(longMode)),
        "power_budget.loads[mcu].current_ma: item 2's mode is 1048576 bytes long: it takes at most 100");

    Request tooManyValues = Tree();
    for (std::size_t i = 0; i < k_maxModes; ++i) {
        tooManyValues.rails.at(0).efficiencyPercent.push_back(In("active", 90.0));
    }
    EXPECT_EQ(RefusedMessage(CalculatePowerBudget(tooManyValues)),
              "power_budget.rails[3V3].efficiency_percent has 34 items: it takes at most 32, one per mode");
}

// TI SWRA478D p. 24, "Combined activities" as a budget: the spreadsheet's 3 V supply straight to the radio,
// in its three modes of a day ("Average current 0,00751 mA"; the table's quirks as in AverageCurrentTest).
TEST(PowerBudgetTest, TiSwra478dPage24CombinedDay)
{
    Request request;
    request.batteryVoltageV = Cited(3.0, "TI SWRA478D", "spreadsheet, p. 24");
    request.modes = {Request::Mode{"Connected", Ours(1.0 * k_msPerHour)},
                     Request::Mode{"Advertising", Ours(0.25 * k_msPerHour)},
                     Request::Mode{"Shutdown", Ours(22.75 * k_msPerHour)}};
    request.rails = {Rail("3V", "", 3.0, RegulatorKind::k_None)};
    request.loads = {Load(
        "CC2650", "3V", {In("Connected", 0.175630742), In("Advertising", 0.009741), In("Shutdown", 0.0001)})};
    const auto outcome = CalculatePowerBudget(request);
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_NEAR(answer->result.batteryAverageMa, 0.00751, 5e-6);
    EXPECT_NEAR(answer->result.batteryPeakMa, 0.175630742, k_tight);
}

TEST(PowerBudgetTest, AnIdleSwitcherAndTheBatteryVoltageAreWarnedAbout)
{
    Request request = Tree();
    request.rails.at(1).groundCurrentMa.at(1).value = Ours(0.0);
    for (Request::Load& load : request.loads) {
        load.currentMa.at(1).value = Ours(0.0); // nothing on in sleep
    }
    const auto outcome = CalculatePowerBudget(request);
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_EQ(answer->result.battery.at(1).currentMa, 0.0);
    EXPECT_TRUE(HasWarningWith(answer->report, "3V3 in sleep: a switcher carrying 0 mA"));
    EXPECT_TRUE(HasWarningWith(answer->report, "B232"));
    EXPECT_TRUE(HasWarningWith(answer->report, "3V3: (practice) battery_voltage_v is one voltage"));

    const auto busyOutcome = CalculatePowerBudget(Lm26420Table3()); // its one switcher always carries current
    const auto* busy = AnswerOf(busyOutcome);
    ASSERT_NE(busy, nullptr) << WhyRefused(busyOutcome);
    EXPECT_FALSE(HasWarningWith(busy->report, "carrying 0 mA"));
}

TEST(PowerBudgetTest, UnknownNamesAreRefused)
{
    Request request = Tree();
    request.loads.at(0).rail = "1v8"; // names are case-sensitive
    const auto outcome = CalculatePowerBudget(request);
    const auto* refusal = RefusalOf(outcome);
    ASSERT_NE(refusal, nullptr);
    EXPECT_EQ(refusal->code, RefusalCode::k_UnknownName);
    EXPECT_EQ(refusal->message, "power_budget.loads[mcu].rail is \"1v8\": no rail has that name");

    request = Tree();
    request.rails.at(1).fedBy = "5V";
    EXPECT_EQ(RefusedInput(CalculatePowerBudget(request)), "power_budget.rails[1V8].fed_by");
    request = Tree();
    request.loads.at(1).currentMa.push_back(In("off", 0.0));
    EXPECT_EQ(RefusedInput(CalculatePowerBudget(request)), "power_budget.loads[radio].current_ma[off]");
}

TEST(PowerBudgetTest, RailsThatFeedEachOtherAreRefused)
{
    Request request = Tree();
    request.rails.at(0).fedBy = "3V3"; // fed by itself
    const auto outcome = CalculatePowerBudget(request);
    const auto* refusal = RefusalOf(outcome);
    ASSERT_NE(refusal, nullptr);
    EXPECT_EQ(refusal->code, RefusalCode::k_RailLoop);
    EXPECT_EQ(refusal->input, "power_budget.rails[3V3].fed_by");

    request = Tree();
    request.rails.at(0).fedBy = "SENSOR"; // 3V3 ← SENSOR ← 3V3
    request.rails.at(0).regulator = RegulatorKind::k_None;
    request.rails.at(0).efficiencyPercent.clear();
    request.batteryVoltageV = Ours(3.3);
    EXPECT_EQ(RefusedMessage(CalculatePowerBudget(request)),
              "power_budget.rails[3V3].fed_by: the rails feed each other in a loop (3V3 ← SENSOR ← 3V3)");
}

// The codes come in the contract's order: SOURCE_MISSING, INVALID_INPUT, UNKNOWN_NAME, RAIL_LOOP.
TEST(PowerBudgetTest, RefusalsComeInTheContractsOrder)
{
    Request loopAndUnknown = Tree();
    loopAndUnknown.rails.at(0).fedBy = "3V3";
    loopAndUnknown.loads.at(0).rail = "nowhere";
    const auto unknown = CalculatePowerBudget(loopAndUnknown);
    ASSERT_NE(RefusalOf(unknown), nullptr);
    EXPECT_EQ(RefusalOf(unknown)->code, RefusalCode::k_UnknownName);

    Request unknownAndInvalid = loopAndUnknown;
    unknownAndInvalid.modes.at(0).durationMs = Ours(-1.0);
    const auto invalid = CalculatePowerBudget(unknownAndInvalid);
    ASSERT_NE(RefusalOf(invalid), nullptr);
    EXPECT_EQ(RefusalOf(invalid)->code, RefusalCode::k_InvalidInput);

    Request everything = unknownAndInvalid;
    CitedNumber unsourced = Ours(20.0);
    unsourced.source.locator.clear();
    everything.loads.at(1).currentMa.at(0).value = unsourced;
    const auto missing = CalculatePowerBudget(everything);
    ASSERT_NE(RefusalOf(missing), nullptr);
    EXPECT_EQ(RefusalOf(missing)->code, RefusalCode::k_SourceMissing);
    EXPECT_EQ(RefusalOf(missing)->input, "power_budget.loads[radio].current_ma[active]");
}

} // namespace
