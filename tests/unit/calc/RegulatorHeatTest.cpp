// calc RegulatorHeat (SK-T4): the worked examples of TI SBVA027 (linear), the LM26420 datasheet and TI
// SNVA951 (switching) reproduced to their printed precision; the working, sources and warnings; the refusals
// in the contract's order (docs/design/calculators.md).

#include "perfboard/calc/RegulatorHeat.hpp"

#include "CalcTestSupport.hpp"
#include "perfboard/calc/MethodSources.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <string_view>

namespace {

using perfboard::calc::CalcReport;
using perfboard::calc::CalcStep;
using perfboard::calc::CalculateRegulatorHeat;
using perfboard::calc::k_sbva027Procedure;
using perfboard::calc::k_snva951MaxThetaJa;
using perfboard::calc::RefusalCode;
using perfboard::calc::RegulatorHeatRequest;
using perfboard::calc::RegulatorKind;
using perfboard::calc::ToSource;
using perfboard::calc::test_support::AnswerOf;
using perfboard::calc::test_support::Cited;
using perfboard::calc::test_support::ExpectEveryOutputHasItsWorking;
using perfboard::calc::test_support::Ours;
using perfboard::calc::test_support::RefusalOf;
using perfboard::calc::test_support::WhyRefused;

constexpr double k_tight = 1e-9; // the same sums, done in another order

// The TPS73401's two packages in TI SBVA027 (§2, p. 2): θJA 200 °C/W (TSOT23-5) or 65 °C/W (SON-6), high-K
// board.
enum class Package : std::uint8_t { k_Tsot23, k_Son6 };

// TI SBVA027 §2, p. 2–3: the TPS73401 at 250 mA, 85 °C ambient, 125 °C junction at most.
RegulatorHeatRequest Sbva027(const double inputV, const double outputV, const Package package)
{
    const double thetaJa = package == Package::k_Tsot23 ? 200.0 : 65.0;
    RegulatorHeatRequest request;
    request.kind = RegulatorKind::k_Linear;
    request.inputVoltageV = Ours(inputV);
    request.outputVoltageV = Ours(outputV);
    request.outputCurrentMa = Cited(250.0, "TI SBVA027", "§2, p. 2");
    request.thetaJaCPerW = Cited(thetaJa, "TI SBVA027", "§2, p. 2");
    request.ambientC = Cited(85.0, "TI SBVA027", "Figure 3, p. 3");
    request.maxJunctionC = Cited(125.0, "TI SBVA027", "§2, p. 2");
    return request;
}

// TI LM26420 (SNVS579L) Table 3, p. 25: 5 V to 1.2 V at 2 A, η 86.2 %, 80 mW in the inductor; §10.3.2, p. 35:
// 42.8 °C/W, 125 °C junction at most. The 25 °C ambient is ours.
RegulatorHeatRequest Lm26420()
{
    RegulatorHeatRequest request;
    request.kind = RegulatorKind::k_Switching;
    request.inputVoltageV = Cited(5.0, "TI LM26420 (SNVS579L)", "Table 3, p. 25");
    request.outputVoltageV = Cited(1.2, "TI LM26420 (SNVS579L)", "Table 3, p. 25");
    request.outputCurrentMa = Cited(2000.0, "TI LM26420 (SNVS579L)", "Table 3, p. 25");
    request.efficiencyPercent = Cited(86.2, "TI LM26420 (SNVS579L)", "Table 3, p. 25");
    request.outsideLossMw = Cited(80.0, "TI LM26420 (SNVS579L)", "Table 3, p. 25");
    request.thetaJaCPerW = Cited(42.8, "TI LM26420 (SNVS579L)", "§10.3.2, p. 35");
    request.ambientC = Ours(25.0);
    request.maxJunctionC = Cited(125.0, "TI LM26420 (SNVS579L)", "Eq. 44, p. 35");
    return request;
}

const CalcStep* StepNamed(const CalcReport& report, const std::string_view name)
{
    const auto found = std::ranges::find(report.steps, name, &CalcStep::name);
    return found == report.steps.end() ? nullptr : &*found;
}

bool HasWarningWith(const CalcReport& report, const std::string_view words)
{
    return std::ranges::any_of(report.warnings, [words](const std::string& warning) {
        return warning.find(words) != std::string::npos;
    });
}

// SBVA027 p. 3: in the TSOT23-5 at full current "the designer must either lower the voltage drop across the
// regulator to less than 0.8 V": (125 − 85) / (200 × 0.25) = 0.8 V. 4.1 V to 3.3 V is that drop exactly.
TEST(RegulatorHeatTest, TiSbva027Page3DropLimit)
{
    const auto outcome = CalculateRegulatorHeat(Sbva027(4.1, 3.3, Package::k_Tsot23));
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    const auto& result = answer->result;
    EXPECT_NEAR(result.lossMw, 200.0, k_tight);
    EXPECT_NEAR(result.chipLossMw, 200.0, k_tight);
    EXPECT_NEAR(result.junctionC, 125.0, k_tight);
    EXPECT_NEAR(result.marginC, 0.0, k_tight);
    EXPECT_NEAR(result.maxAmbientC, 85.0, k_tight);
    EXPECT_NEAR(result.maxThetaJaCPerW, 200.0, k_tight);
    ASSERT_TRUE(result.maxDropV.has_value());
    EXPECT_NEAR(result.maxDropV.value_or(0.0), 0.8, k_tight);
    ASSERT_TRUE(result.maxOutputCurrentMa.has_value());
    EXPECT_NEAR(result.maxOutputCurrentMa.value_or(0.0), 250.0, k_tight);

    const auto& report = answer->report;
    EXPECT_EQ(report.methodVersion, "regulator_heat/1");
    ASSERT_EQ(report.methodSources.size(), 1U);
    EXPECT_EQ(report.methodSources[0], ToSource(k_sbva027Procedure));
    const CalcStep* drop = StepNamed(report, "max_drop_v");
    ASSERT_NE(drop, nullptr);
    EXPECT_EQ(drop->formula, "(Tj,max − Ta) / (θJA × Iout)");
    EXPECT_EQ(drop->source.locator, "§2, Eq. 3, p. 2–3");
    EXPECT_EQ(report.inputs.size(), 6U);
    ExpectEveryOutputHasItsWorking(report,
                                   {"loss_mw", "chip_loss_mw", "junction_c", "margin_c", "max_ambient_c",
                                    "max_theta_ja_c_per_w", "max_drop_v", "max_output_current_ma"});
    EXPECT_TRUE(HasWarningWith(report, "No ground_current_ma"));
    EXPECT_TRUE(HasWarningWith(report, "not thermally representative"));
    EXPECT_FALSE(HasWarningWith(report, "efficiency"));
}

// SBVA027 p. 3, 5.0 V to 3.3 V: "if the load current of the TSOT23 package goes above 115 mA (point A on the
// graph)" it is too hot. Equation 3 gives 40 / (200 × 1.7) = 117.6 mA; the note read 115 off its Figure 3.
TEST(RegulatorHeatTest, TiSbva027Page3CurrentLimitAt1V7)
{
    const auto outcome = CalculateRegulatorHeat(Sbva027(5.0, 3.3, Package::k_Tsot23));
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    const double maxMa = answer->result.maxOutputCurrentMa.value_or(0.0);
    EXPECT_NEAR(maxMa, 40.0 / (200.0 * 1.7) * 1000.0, k_tight);
    EXPECT_NEAR(maxMa, 117.6, 0.05);
    EXPECT_GT(maxMa, 115.0);                // the graph's reading
    EXPECT_LT(answer->result.marginC, 0.0); // so 250 mA is too hot
}

// SBVA027 p. 3: "The SON-6 package (point B on the graph) remains in the safe operating range, so this
// package can supply the full-load current": 85 + 0.425 W × 65 °C/W = 112.6 °C.
TEST(RegulatorHeatTest, TiSbva027Page3Son6CarriesTheFullCurrent)
{
    const auto outcome = CalculateRegulatorHeat(Sbva027(5.0, 3.3, Package::k_Son6));
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_NEAR(answer->result.lossMw, 425.0, k_tight);
    EXPECT_NEAR(answer->result.junctionC, 112.625, k_tight);
    EXPECT_GT(answer->result.marginC, 0.0);
}

// LM26420 Table 3, p. 25: P_LOSS 384 mW, P_INTERNAL 304 mW; Eq. 44, p. 35: "125°C – (42.8°C/W × 304 mW) =
// 112.0°C".
TEST(RegulatorHeatTest, TiLm26420Page25Table3AndPage35Equation44)
{
    const auto outcome = CalculateRegulatorHeat(Lm26420());
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    const auto& result = answer->result;
    EXPECT_NEAR(result.lossMw, 384.0, 0.5); // printed to the mW
    EXPECT_NEAR(result.lossMw, 2400.0 * (100.0 / 86.2 - 1.0), k_tight);
    EXPECT_NEAR(result.chipLossMw, 304.0, 0.5);
    EXPECT_NEAR(result.maxAmbientC, 112.0, 0.05);
    EXPECT_NEAR(result.junctionC, 38.0, 0.05);
    EXPECT_NEAR(result.marginC, 87.0, 0.05);
    EXPECT_NEAR(result.maxThetaJaCPerW, 328.7, 0.05);
    EXPECT_FALSE(result.maxDropV.has_value());
    EXPECT_FALSE(result.maxOutputCurrentMa.has_value());

    const auto& report = answer->report;
    ASSERT_EQ(report.methodSources.size(), 3U);
    EXPECT_EQ(report.methodSources[0].title, "TI LM26420 (SNVS579L)");
    const CalcStep* maxAmbient = StepNamed(report, "max_ambient_c");
    ASSERT_NE(maxAmbient, nullptr);
    EXPECT_EQ(maxAmbient->source.locator, "§10.3.2, Eq. 43–44, p. 35");
    const CalcStep* maxTheta = StepNamed(report, "max_theta_ja_c_per_w");
    ASSERT_NE(maxTheta, nullptr);
    EXPECT_EQ(maxTheta->source, ToSource(k_snva951MaxThetaJa));
    EXPECT_NE(StepNamed(report, "output_power_mw"), nullptr);
    EXPECT_EQ(report.inputs.size(), 8U);
    ExpectEveryOutputHasItsWorking(report, {"loss_mw", "chip_loss_mw", "junction_c", "margin_c",
                                            "max_ambient_c", "max_theta_ja_c_per_w"});
    EXPECT_TRUE(HasWarningWith(report, "25 °C"));
    EXPECT_FALSE(HasWarningWith(report, "No outside_loss_mw"));
}

// LM26420 §10.3.2, p. 35: it shuts down at 165 °C in a 152 °C oven, so
// "R_θJA = (165°C – 152°C) / 304 mW = 42.8°C/W". Eq. 36 is the largest θJA that keeps a 165 °C junction at a
// 152 °C ambient.
TEST(RegulatorHeatTest, TiLm26420Page35ThermalShutdown)
{
    RegulatorHeatRequest request = Lm26420();
    request.ambientC = Cited(152.0, "TI LM26420 (SNVS579L)", "§10.3.2, p. 35");
    request.maxJunctionC = Cited(165.0, "TI LM26420 (SNVS579L)", "§10.3.2, p. 35");
    const auto outcome = CalculateRegulatorHeat(request);
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_NEAR(answer->result.maxThetaJaCPerW, 42.8, 0.1); // the datasheet divides by the rounded 304 mW
}

// SNVA951 §9, p. 17–19 (LMR33630, 24 V to 3.3 V at 3 A, 85 %, 85 °C to 125 °C): "The power dissipation is
// calculated to be about 1.7 W"; Table 9-2: "Inductor Loss ≈ 0.13 W", θJA at most "≈ 25°C/W". (Its 1.57 W
// converter loss is 0.13 W off the rounded 1.7 W; from 1.747 W it is 1.617 W, and 40 / 1.617 = 24.7 °C/W.)
TEST(RegulatorHeatTest, TiSnva951Pages17To19)
{
    RegulatorHeatRequest request;
    request.kind = RegulatorKind::k_Switching;
    request.inputVoltageV = Cited(24.0, "TI SNVA951", "Table 9-1, p. 17");
    request.outputVoltageV = Cited(3.3, "TI SNVA951", "Table 9-1, p. 17");
    request.outputCurrentMa = Cited(3000.0, "TI SNVA951", "Table 9-1, p. 17");
    request.efficiencyPercent = Cited(85.0, "TI SNVA951", "§9, p. 17");
    request.outsideLossMw = Cited(130.0, "TI SNVA951", "Table 9-2, p. 19");
    request.thetaJaCPerW = Cited(24.0, "TI SNVA951", "§9, p. 17"); // "use 24°C/W to be conservative"
    request.ambientC = Cited(85.0, "TI SNVA951", "Table 9-1, p. 17");
    request.maxJunctionC = Cited(125.0, "TI SNVA951", "Table 9-1, p. 17");
    const auto outcome = CalculateRegulatorHeat(request);
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_NEAR(answer->result.lossMw, 1700.0, 50.0); // "about 1.7 W"
    EXPECT_NEAR(answer->result.lossMw, 9900.0 * (100.0 / 85.0 - 1.0), k_tight);
    EXPECT_NEAR(answer->result.chipLossMw, answer->result.lossMw - 130.0, k_tight);
    EXPECT_NEAR(answer->result.maxThetaJaCPerW, 25.0, 0.5); // "about 25°C/W"
    EXPECT_GT(answer->result.marginC, 0.0);                 // 24 °C/W is below the limit
}

TEST(RegulatorHeatTest, EqualInputsGiveEqualReports)
{
    EXPECT_EQ(CalculateRegulatorHeat(Lm26420()), CalculateRegulatorHeat(Lm26420()));
    EXPECT_EQ(CalculateRegulatorHeat(Sbva027(5.0, 3.3, Package::k_Son6)),
              CalculateRegulatorHeat(Sbva027(5.0, 3.3, Package::k_Son6)));
}

// The regulator's own current: SBVA027 Eq. 1's I_GND × Vin, with no worked example yet (B228). The limits are
// those of Eq. 1 and 2 together: at the largest drop the junction is at its maximum.
TEST(RegulatorHeatTest, AGroundCurrentIsCountedAndSaidToBeUnchecked)
{
    RegulatorHeatRequest request = Sbva027(5.0, 3.3, Package::k_Son6);
    request.groundCurrentMa = Ours(1.5);
    const auto outcome = CalculateRegulatorHeat(request);
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_NEAR(answer->result.lossMw, 1.7 * 250.0 + 1.5 * 5.0, k_tight);
    EXPECT_TRUE(HasWarningWith(answer->report, "B228"));
    EXPECT_FALSE(HasWarningWith(answer->report, "No ground_current_ma"));

    const double maxDropV = answer->result.maxDropV.value_or(0.0);
    RegulatorHeatRequest atLimit = request;
    atLimit.inputVoltageV = Ours(3.3 + maxDropV);
    const auto limitOutcome = CalculateRegulatorHeat(atLimit);
    ASSERT_NE(AnswerOf(limitOutcome), nullptr) << WhyRefused(limitOutcome);
    EXPECT_NEAR(AnswerOf(limitOutcome)->result.junctionC, 125.0, 1e-6);

    const double maxMa = answer->result.maxOutputCurrentMa.value_or(0.0);
    RegulatorHeatRequest atCurrent = request;
    atCurrent.outputCurrentMa = Ours(maxMa);
    const auto currentOutcome = CalculateRegulatorHeat(atCurrent);
    ASSERT_NE(AnswerOf(currentOutcome), nullptr) << WhyRefused(currentOutcome);
    EXPECT_NEAR(AnswerOf(currentOutcome)->result.junctionC, 125.0, 1e-6);
}

// When the regulator's own current alone overheats it, both linear limits are below 0, and the answer says
// so.
TEST(RegulatorHeatTest, LimitsBelowZeroAreSaidToMeanNone)
{
    RegulatorHeatRequest request = Sbva027(5.0, 3.3, Package::k_Tsot23);
    request.outputCurrentMa = Ours(10.0);
    request.groundCurrentMa = Ours(100.0); // 330 mW at Vout alone, over the 200 mW budget
    const auto outcome = CalculateRegulatorHeat(request);
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_LT(answer->result.maxDropV.value_or(0.0), 0.0);
    EXPECT_LT(answer->result.maxOutputCurrentMa.value_or(0.0), 0.0);
    EXPECT_TRUE(HasWarningWith(answer->report, "max_drop_v is below 0"));
    EXPECT_TRUE(HasWarningWith(answer->report, "max_output_current_ma is below 0"));
}

// Vin = Vout is allowed: no loss, so no θJA is too large and no current is the largest.
TEST(RegulatorHeatTest, NoDropMeansNoLimitFromTheCurrent)
{
    const auto outcome = CalculateRegulatorHeat(Sbva027(3.3, 3.3, Package::k_Tsot23));
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_EQ(answer->result.lossMw, 0.0);
    EXPECT_EQ(answer->result.junctionC, 85.0);
    EXPECT_TRUE(std::isinf(answer->result.maxThetaJaCPerW));
    EXPECT_FALSE(answer->result.maxOutputCurrentMa.has_value());
    EXPECT_NEAR(answer->result.maxDropV.value_or(0.0), 0.8, k_tight);
    EXPECT_TRUE(HasWarningWith(answer->report, "infinite"));
    EXPECT_TRUE(HasWarningWith(answer->report, "Vin = Vout"));
    EXPECT_EQ(StepNamed(answer->report, "max_output_current_ma"), nullptr);
}

TEST(RegulatorHeatTest, NoOutsideLossCountsTheWholeLossAsTheChips)
{
    RegulatorHeatRequest request = Lm26420();
    request.outsideLossMw.reset();
    const auto outcome = CalculateRegulatorHeat(request);
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_EQ(answer->result.chipLossMw, answer->result.lossMw);
    EXPECT_TRUE(HasWarningWith(answer->report, "No outside_loss_mw"));
}

// Refused with INVALID_INPUT, naming `input`.
void ExpectInvalid(const RegulatorHeatRequest& request, const std::string_view input)
{
    const auto outcome = CalculateRegulatorHeat(request);
    const auto* refusal = RefusalOf(outcome);
    ASSERT_NE(refusal, nullptr) << "expected a refusal for " << input;
    EXPECT_EQ(refusal->code, RefusalCode::k_InvalidInput) << refusal->message;
    EXPECT_EQ(refusal->input, input) << refusal->message;
}

TEST(RegulatorHeatTest, WrongKindsAndOutOfRangeInputsAreRefused)
{
    RegulatorHeatRequest request = Sbva027(5.0, 3.3, Package::k_Son6);
    request.kind = RegulatorKind::k_Unspecified;
    ExpectInvalid(request, "regulator_heat.kind");
    request.kind = RegulatorKind::k_None;
    ExpectInvalid(request, "regulator_heat.kind");

    ExpectInvalid(Sbva027(3.3, 5.0, Package::k_Son6), "regulator_heat.output_voltage_v"); // a linear step-up
    request = Sbva027(5.0, 3.3, Package::k_Son6);
    request.thetaJaCPerW = Ours(0.0);
    ExpectInvalid(request, "regulator_heat.theta_ja_c_per_w");
    ExpectInvalid(Sbva027(0.0, 3.3, Package::k_Son6), "regulator_heat.input_voltage_v");

    request = Sbva027(5.0, 3.3, Package::k_Son6);
    request.outputCurrentMa = Ours(0.0);
    ExpectInvalid(request, "regulator_heat.output_current_ma");
    request = Sbva027(5.0, 3.3, Package::k_Son6);
    request.groundCurrentMa = Ours(-0.1);
    ExpectInvalid(request, "regulator_heat.ground_current_ma");
    request = Sbva027(5.0, 3.3, Package::k_Son6);
    request.ambientC = Ours(-300.0);
    ExpectInvalid(request, "regulator_heat.ambient_c");
    request = Sbva027(5.0, 3.3, Package::k_Son6);
    request.maxJunctionC = Ours(85.0);
    ExpectInvalid(request, "regulator_heat.max_junction_c");
    request = Sbva027(5.0, 3.3, Package::k_Son6);
    request.efficiencyPercent = Ours(90.0); // a switcher's input on a linear regulator
    ExpectInvalid(request, "regulator_heat.efficiency_percent");

    request = Lm26420();
    request.efficiencyPercent = Ours(0.0);
    ExpectInvalid(request, "regulator_heat.efficiency_percent");
    request.efficiencyPercent = Ours(100.1);
    ExpectInvalid(request, "regulator_heat.efficiency_percent");
    request = Lm26420();
    request.efficiencyPercent.reset();
    ExpectInvalid(request, "regulator_heat.efficiency_percent");
    request = Lm26420();
    request.outsideLossMw = Ours(400.0); // more than the 384 mW lost
    ExpectInvalid(request, "regulator_heat.outside_loss_mw");
    request = Lm26420();
    request.groundCurrentMa = Ours(8.4);
    ExpectInvalid(request, "regulator_heat.ground_current_ma");
    request = Lm26420();
    request.outputVoltageV = Ours(12.0); // a step-up is fine for a switcher
    EXPECT_NE(AnswerOf(CalculateRegulatorHeat(request)), nullptr);
}

// Every given input's source is checked first, even an input the case doesn't use and with the kind unset.
TEST(RegulatorHeatTest, AMissingSourceIsRefusedFirst)
{
    RegulatorHeatRequest request = Sbva027(3.3, 5.0, Package::k_Tsot23);
    request.thetaJaCPerW = Ours(0.0);
    request.kind = RegulatorKind::k_Unspecified;
    perfboard::calc::CitedNumber efficiency = Ours(90.0);
    efficiency.source.kind = "forum";
    request.efficiencyPercent = efficiency;
    const auto outcome = CalculateRegulatorHeat(request);
    const auto* refusal = RefusalOf(outcome);
    ASSERT_NE(refusal, nullptr);
    EXPECT_EQ(refusal->code, RefusalCode::k_SourceMissing);
    EXPECT_EQ(refusal->input, "regulator_heat.efficiency_percent");
    EXPECT_NE(refusal->message.find("\"forum\""), std::string::npos) << refusal->message;
}

} // namespace
