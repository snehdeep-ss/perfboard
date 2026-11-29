// calc CrystalLoad (SK-T4): ST AN2867's worked example reproduced, its working and sources, and the refusals
// in the contract's order (docs/design/calculators.md).

#include "perfboard/calc/CrystalLoad.hpp"

#include "CalcTestSupport.hpp"
#include "perfboard/calc/MethodSources.hpp"

#include <gtest/gtest.h>
#include <limits>
#include <string>

namespace {

using perfboard::calc::CalculateCrystalLoad;
using perfboard::calc::CrystalLoadRequest;
using perfboard::calc::k_an2867LoadCapacitance;
using perfboard::calc::RefusalCode;
using perfboard::calc::ToSource;
using perfboard::calc::test_support::AnswerOf;
using perfboard::calc::test_support::Cited;
using perfboard::calc::test_support::ExpectEveryOutputHasItsWorking;
using perfboard::calc::test_support::Ours;
using perfboard::calc::test_support::RefusalOf;
using perfboard::calc::test_support::RefusedInput;
using perfboard::calc::test_support::RefusedMessage;
using perfboard::calc::test_support::WhyRefused;

CrystalLoadRequest Request(const double loadPf, const double strayPf)
{
    return CrystalLoadRequest{Cited(loadPf, "crystal datasheet", "p. 2, CL"),
                              Cited(strayPf, "STMicroelectronics AN2867 Rev 25", "§3.3, p. 13")};
}

// AN2867 Rev 25 §3.3, p. 13: "with CL = 15 pF and Cs = 5 pF", 10 pF in series, "hence CL1 = CL2 = 20 pF".
TEST(CrystalLoadTest, StAn2867Rev25Page13)
{
    const auto outcome = CalculateCrystalLoad(Request(15.0, 5.0));
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_DOUBLE_EQ(answer->result.eachCapacitorPf, 20.0);

    const auto& report = answer->report;
    EXPECT_EQ(report.methodVersion, "crystal_load/1");
    ASSERT_EQ(report.methodSources.size(), 1U);
    EXPECT_EQ(report.methodSources[0], ToSource(k_an2867LoadCapacitance));
    EXPECT_EQ(report.methodSources[0].title, "STMicroelectronics AN2867 Rev 25");
    ASSERT_EQ(report.steps.size(), 1U);
    EXPECT_EQ(report.steps[0].name, "each_capacitor_pf");
    EXPECT_DOUBLE_EQ(report.steps[0].value, 20.0);
    EXPECT_EQ(report.steps[0].unit, "pF");
    EXPECT_EQ(report.steps[0].source, ToSource(k_an2867LoadCapacitance));
    EXPECT_NE(report.steps[0].formula.find("2 × (CL − Cs)"), std::string::npos) << report.steps[0].formula;

    ASSERT_EQ(report.inputs.size(), 2U);
    EXPECT_EQ(report.inputs[0].name, "crystal_load.load_capacitance_pf");
    EXPECT_DOUBLE_EQ(report.inputs[0].value, 15.0);
    EXPECT_EQ(report.inputs[0].unit, "pF");
    EXPECT_EQ(report.inputs[0].source.title, "crystal datasheet");
    EXPECT_EQ(report.inputs[1].name, "crystal_load.stray_capacitance_pf");
    EXPECT_EQ(report.inputs[1].source.locator, "§3.3, p. 13");

    ExpectEveryOutputHasItsWorking(report, {"each_capacitor_pf"});
    ASSERT_EQ(report.warnings.size(), 3U);
    EXPECT_NE(report.warnings[0].find("p. 11"), std::string::npos) << report.warnings[0];
    EXPECT_NE(report.warnings[0].find("p. 28"), std::string::npos) << report.warnings[0];
}

TEST(CrystalLoadTest, EqualInputsGiveEqualReports)
{
    EXPECT_EQ(CalculateCrystalLoad(Request(12.5, 3.0)), CalculateCrystalLoad(Request(12.5, 3.0)));
    EXPECT_NE(CalculateCrystalLoad(Request(12.5, 3.0)), CalculateCrystalLoad(Request(12.5, 4.0)));
}

TEST(CrystalLoadTest, StrayNotBelowTheLoadIsRefused)
{
    const auto outcome = CalculateCrystalLoad(Request(15.0, 15.0));
    const auto* refusal = RefusalOf(outcome);
    ASSERT_NE(refusal, nullptr);
    EXPECT_EQ(refusal->code, RefusalCode::k_InvalidInput);
    EXPECT_EQ(refusal->input, "crystal_load.stray_capacitance_pf");
    EXPECT_EQ(refusal->message,
              "crystal_load.stray_capacitance_pf is 15 pF: it must be below the load capacitance, 15 pF");
}

TEST(CrystalLoadTest, OutOfRangeValuesAreRefused)
{
    EXPECT_EQ(RefusedInput(CalculateCrystalLoad(Request(0.0, 0.0))), "crystal_load.load_capacitance_pf");
    EXPECT_EQ(RefusedInput(CalculateCrystalLoad(Request(15.0, -1.0))), "crystal_load.stray_capacitance_pf");
    EXPECT_EQ(RefusedMessage(CalculateCrystalLoad(Request(std::numeric_limits<double>::quiet_NaN(), 5.0))),
              "crystal_load.load_capacitance_pf is not a finite number");
    // 2 × (CL − Cs) is too large for a double.
    EXPECT_EQ(RefusedInput(CalculateCrystalLoad(Request(std::numeric_limits<double>::max(), 0.0))),
              "crystal_load");
}

TEST(CrystalLoadTest, AMissingInputIsRefused)
{
    CrystalLoadRequest request = Request(15.0, 5.0);
    request.strayCapacitancePf.reset();
    const auto outcome = CalculateCrystalLoad(request);
    const auto* refusal = RefusalOf(outcome);
    ASSERT_NE(refusal, nullptr);
    EXPECT_EQ(refusal->code, RefusalCode::k_InvalidInput);
    EXPECT_EQ(refusal->message, "crystal_load.stray_capacitance_pf is missing");
}

// SOURCE_MISSING comes before every INVALID_INPUT check, whatever the order of the fields.
TEST(CrystalLoadTest, AMissingSourceIsRefusedBeforeABadValue)
{
    CrystalLoadRequest request = Request(-1.0, 99.0);
    perfboard::calc::CitedNumber stray = Ours(99.0);
    stray.source.locator = " ";
    request.strayCapacitancePf = stray;
    const auto outcome = CalculateCrystalLoad(request);
    const auto* refusal = RefusalOf(outcome);
    ASSERT_NE(refusal, nullptr);
    EXPECT_EQ(refusal->code, RefusalCode::k_SourceMissing);
    EXPECT_EQ(refusal->input, "crystal_load.stray_capacitance_pf");
}

} // namespace
