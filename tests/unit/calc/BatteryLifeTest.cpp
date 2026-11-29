// calc BatteryLife (SK-T5): TI SWRA478D's worked examples reproduced (Eq. 6 and the spreadsheet on p. 24),
// average currents from average_current and power_budget runs, cited by the run, the warnings, and the
// refusals.

#include "perfboard/calc/BatteryLife.hpp"

#include "CalcTestSupport.hpp"
#include "perfboard/calc/AverageCurrent.hpp"
#include "perfboard/calc/PowerBudget.hpp"

#include <cmath>
#include <gtest/gtest.h>
#include <string>

namespace {

using perfboard::calc::AverageCurrentRequest;
using perfboard::calc::BatteryLifeRequest;
using perfboard::calc::BatteryLifeResult;
using perfboard::calc::CalculateAverageCurrent;
using perfboard::calc::CalculateBatteryLife;
using perfboard::calc::CalculatePowerBudget;
using perfboard::calc::CitedNumber;
using perfboard::calc::k_powerBudgetVersion;
using perfboard::calc::PowerBudgetRequest;
using perfboard::calc::RefusalCode;
using perfboard::calc::RegulatorKind;
using perfboard::calc::Source;
using perfboard::calc::test_support::AnswerOf;
using perfboard::calc::test_support::Cited;
using perfboard::calc::test_support::ExpectEveryOutputHasItsWorking;
using perfboard::calc::test_support::Ours;
using perfboard::calc::test_support::RefusalOf;
using perfboard::calc::test_support::RefusedInput;
using perfboard::calc::test_support::WhyRefused;

// SWRA478D p. 24: "230 mAh (a common capacity value for a CR2032 coin cell battery)".
BatteryLifeRequest Cr2032(const double averageMa)
{
    return BatteryLifeRequest{Cited(230.0, "TI SWRA478D", "§6.3.3, Eq. 6, p. 24"),
                              Cited(averageMa, "TI SWRA478D", "spreadsheet, p. 24")};
}

BatteryLifeResult LifeOf(const BatteryLifeRequest& request)
{
    const auto outcome = CalculateBatteryLife(request);
    const auto* answer = AnswerOf(outcome);
    EXPECT_NE(answer, nullptr) << WhyRefused(outcome);
    return answer == nullptr ? BatteryLifeResult{} : answer->result;
}

// SWRA478D Eq. 6, p. 24: "230 mAh / 9.74 µA ≈ 23613 hrs ≈ 984 days" (230 / 0.00974 = 23613.96, printed cut).
TEST(BatteryLifeTest, TiSwra478dEquation6Page24)
{
    const auto outcome = CalculateBatteryLife(Cr2032(0.00974));
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_EQ(std::floor(answer->result.lifeH), 23613.0);
    EXPECT_EQ(std::round(answer->result.lifeDays), 984.0);
    EXPECT_NEAR(answer->result.lifeYears, answer->result.lifeDays / 365.0, 1e-12);

    const auto& report = answer->report;
    EXPECT_EQ(report.methodVersion, "battery_life/1");
    ExpectEveryOutputHasItsWorking(report, {"life_h", "life_days", "life_years"});
    ASSERT_EQ(report.methodSources.size(), 2U);
    EXPECT_EQ(report.methodSources.at(1).title, "TI SWRA349");
    ASSERT_EQ(report.warnings.size(), 3U);
    EXPECT_NE(report.warnings.at(0).find("B229"), std::string::npos) << report.warnings.at(0);
    EXPECT_NE(report.warnings.at(1).find("steady state current"), std::string::npos) << report.warnings.at(1);
}

// SWRA478D p. 24's spreadsheet, rounded as it prints: the connection's 0.009741 mA, "23612 Hours", "984
// Days"; advertising's 0.175630742 mA, "1310 Hours", "55 Days"; the day's average, "30 609 Hours", "1 275
// Days", "3,49 Years", from an average_current run over the day's three modes (AverageCurrentTest's quirks).
TEST(BatteryLifeTest, TiSwra478dPage24Spreadsheet)
{
    const BatteryLifeResult connected = LifeOf(Cr2032(0.009741));
    EXPECT_EQ(std::round(connected.lifeH), 23612.0);
    EXPECT_EQ(std::round(connected.lifeDays), 984.0);
    const BatteryLifeResult advertising = LifeOf(Cr2032(0.175630742));
    EXPECT_EQ(std::round(advertising.lifeH), 1310.0);
    EXPECT_EQ(std::round(advertising.lifeDays), 55.0);

    const auto mode = [](const std::string& name, const double currentMa, const double hours) {
        return AverageCurrentRequest::State{name, Cited(currentMa, "TI SWRA478D", "spreadsheet, p. 24"),
                                            Cited(hours * 3.6e6, "TI SWRA478D", "spreadsheet, p. 24")};
    };
    AverageCurrentRequest day;
    day.states = {mode("Connected", 0.175630742, 1.0), mode("Advertising", 0.009741, 0.25),
                  mode("Shutdown", 0.0001, 22.75)};
    const auto dayOutcome = CalculateAverageCurrent(day);
    const auto* dayAnswer = AnswerOf(dayOutcome);
    ASSERT_NE(dayAnswer, nullptr) << WhyRefused(dayOutcome);
    BatteryLifeRequest request = Cr2032(0.0);
    request.averageCurrentMa = CitedNumber{dayAnswer->result.averageMa,
                                           Source{"calc", "average_current/1", "sha256:(its calc_id)", {}}};
    const BatteryLifeResult life = LifeOf(request);
    EXPECT_EQ(std::round(life.lifeH), 30609.0);
    EXPECT_EQ(std::round(life.lifeDays), 1275.0);
    EXPECT_NEAR(life.lifeYears, 3.49, 0.005);
}

// A power budget's battery_average_ma feeds battery life, cited by its run (kind "calc", title its method
// version, locator its calc_id, which the API makes: SK-T7), and the reply echoes that source. LM26420 Table
// 3 as a one-rail budget draws 556.8 mA.
TEST(BatteryLifeTest, APowerBudgetRunFeedsBatteryLife)
{
    PowerBudgetRequest budget;
    budget.batteryVoltageV = Ours(5.0);
    budget.modes = {PowerBudgetRequest::Mode{"on", Ours(1000.0)}};
    budget.rails = {
        PowerBudgetRequest::Rail{"1V2", "", Ours(1.2), RegulatorKind::k_Switching, {}, {{"on", Ours(86.2)}}}};
    budget.loads = {PowerBudgetRequest::Load{"load", "1V2", {{"on", Ours(2000.0)}}}};
    const auto budgetOutcome = CalculatePowerBudget(budget);
    const auto* budgetAnswer = AnswerOf(budgetOutcome);
    ASSERT_NE(budgetAnswer, nullptr) << WhyRefused(budgetOutcome);

    const double averageMa = budgetAnswer->result.batteryAverageMa;
    BatteryLifeRequest request = Cr2032(0.0);
    request.averageCurrentMa =
        CitedNumber{averageMa, Source{"calc", std::string(k_powerBudgetVersion), "sha256:(its calc_id)", {}}};
    const auto outcome = CalculateBatteryLife(request);
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_NEAR(averageMa, 556.8, 0.05);
    EXPECT_NEAR(answer->result.lifeH, 230.0 / averageMa, 1e-12);
    ASSERT_EQ(answer->report.inputs.size(), 2U);
    EXPECT_EQ(answer->report.inputs.at(1).source.kind, "calc");
    EXPECT_EQ(answer->report.inputs.at(1).source.title, "power_budget/1");
}

TEST(BatteryLifeTest, EqualInputsGiveEqualReports)
{
    EXPECT_EQ(CalculateBatteryLife(Cr2032(0.00974)), CalculateBatteryLife(Cr2032(0.00974)));
}

TEST(BatteryLifeTest, BadInputsAreRefused)
{
    EXPECT_EQ(RefusedInput(CalculateBatteryLife(Cr2032(0.0))), "battery_life.average_current_ma");
    BatteryLifeRequest noCapacity = Cr2032(1.0);
    noCapacity.capacityMah = Ours(0.0);
    EXPECT_EQ(RefusedInput(CalculateBatteryLife(noCapacity)), "battery_life.capacity_mah");
    noCapacity.capacityMah.reset();
    EXPECT_EQ(RefusedInput(CalculateBatteryLife(noCapacity)), "battery_life.capacity_mah");

    BatteryLifeRequest unsourced = Cr2032(0.0);
    CitedNumber capacity = Ours(230.0);
    capacity.source.kind = "datasheet?";
    unsourced.capacityMah = capacity;
    const auto outcome = CalculateBatteryLife(unsourced);
    const auto* refusal = RefusalOf(outcome);
    ASSERT_NE(refusal, nullptr);
    EXPECT_EQ(refusal->code, RefusalCode::k_SourceMissing);
}

} // namespace
