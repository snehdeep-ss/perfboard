#include "perfboard/calc/RegulatorHeat.hpp"

#include "perfboard/calc/InputChecks.hpp"
#include "perfboard/calc/MethodSources.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::calc {

namespace {

constexpr std::string_view k_name = "regulator_heat";
constexpr double k_mwPerW = 1000.0;

// The request's inputs in proto field order, the order the checks read them.
constexpr std::size_t k_inputVoltage = 0;
constexpr std::size_t k_outputVoltage = 1;
constexpr std::size_t k_outputCurrent = 2;
constexpr std::size_t k_groundCurrent = 3;
constexpr std::size_t k_efficiency = 4;
constexpr std::size_t k_outsideLoss = 5;
constexpr std::size_t k_thetaJa = 6;
constexpr std::size_t k_ambient = 7;
constexpr std::size_t k_maxJunction = 8;
constexpr std::size_t k_slotCount = 9;
using Slots = std::array<InputSlot, k_slotCount>;

Slots MakeSlots(const RegulatorHeatRequest& request)
{
    const bool isLinear = request.kind == RegulatorKind::k_Linear;
    const bool isSwitching = request.kind == RegulatorKind::k_Switching;
    const InputUse linearOnly = isLinear ? InputUse::k_Optional : InputUse::k_Unused;
    // A switcher's Vin is in none of its formulas but is required all the same: its efficiency is read at
    // this Vin, and the reply's inputs let a critic check that it was.
    return {
        InputSlot{"regulator_heat.input_voltage_v", "V", &request.inputVoltageV, InputUse::k_Required,
                  Range::k_AboveZero},
        InputSlot{"regulator_heat.output_voltage_v", "V", &request.outputVoltageV, InputUse::k_Required,
                  Range::k_AboveZero},
        InputSlot{"regulator_heat.output_current_ma", "mA", &request.outputCurrentMa, InputUse::k_Required,
                  Range::k_AboveZero},
        InputSlot{"regulator_heat.ground_current_ma", "mA", &request.groundCurrentMa, linearOnly,
                  Range::k_ZeroOrMore},
        InputSlot{"regulator_heat.efficiency_percent", "%", &request.efficiencyPercent,
                  isSwitching ? InputUse::k_Required : InputUse::k_Unused, Range::k_Percent,
                  "read it from the datasheet's efficiency curve at this load and input voltage"},
        InputSlot{"regulator_heat.outside_loss_mw", "mW", &request.outsideLossMw,
                  isSwitching ? InputUse::k_Optional : InputUse::k_Unused, Range::k_ZeroOrMore},
        InputSlot{"regulator_heat.theta_ja_c_per_w", "°C/W", &request.thetaJaCPerW, InputUse::k_Required,
                  Range::k_AboveZero},
        InputSlot{"regulator_heat.ambient_c", "°C", &request.ambientC, InputUse::k_Required,
                  Range::k_NotBelowAbsoluteZero},
        InputSlot{"regulator_heat.max_junction_c", "°C", &request.maxJunctionC, InputUse::k_Required},
    };
}

double ValueAt(const Slots& slots, const std::size_t at)
{
    return GivenValue(*slots.at(at).number);
}

// The inputs against each other (after each is in its range).
std::optional<Refusal> CheckAgainstEachOther(const RegulatorHeatRequest& request, const Slots& slots)
{
    const double inputV = ValueAt(slots, k_inputVoltage);
    if (request.kind == RegulatorKind::k_Linear && ValueAt(slots, k_outputVoltage) > inputV) {
        return RefuseValue(
            slots.at(k_outputVoltage),
            std::format("a linear regulator's output can't be above its input, {} V", inputV),
            "a step-up needs a switching regulator: set kind to switching, with its efficiency");
    }
    const double ambientC = ValueAt(slots, k_ambient);
    if (ValueAt(slots, k_maxJunction) <= ambientC) {
        return RefuseValue(slots.at(k_maxJunction),
                           std::format("it must be above the ambient, {} °C", ambientC),
                           "no loss at all keeps this junction cool enough: check both temperatures");
    }
    return std::nullopt;
}

// θJA and the two temperatures.
struct Thermal
{
    double thetaJaCPerW = 0.0;
    double ambientC = 0.0;
    double maxJunctionC = 0.0;
};

// Where each thermal step's equation comes from, for one kind of regulator.
struct ThermalSources
{
    MethodSource junction;
    MethodSource maxAmbient;
    MethodSource maxThetaJa;
};

// The junction, the margin and the two limits from the chip's loss, with their steps.
void AddThermal(const double chipLossMw, const Thermal& thermal, const ThermalSources& sources,
                RegulatorHeatResult& result, std::vector<CalcStep>& steps)
{
    const double riseC = chipLossMw / k_mwPerW * thermal.thetaJaCPerW;
    result.junctionC = thermal.ambientC + riseC;
    result.marginC = thermal.maxJunctionC - result.junctionC;
    result.maxAmbientC = thermal.maxJunctionC - riseC;
    result.maxThetaJaCPerW = chipLossMw > 0.0
                                 ? (thermal.maxJunctionC - thermal.ambientC) / (chipLossMw / k_mwPerW)
                                 : std::numeric_limits<double>::infinity();
    steps.push_back(CalcStep{"junction_c", "Ta + chip loss × θJA (the loss in W)", result.junctionC, "°C",
                             ToSource(sources.junction)});
    steps.push_back(CalcStep{"margin_c", "Tj,max − Tj", result.marginC, "°C", ToSource(sources.junction)});
    steps.push_back(CalcStep{"max_ambient_c", "Tj,max − chip loss × θJA", result.maxAmbientC, "°C",
                             ToSource(sources.maxAmbient)});
    steps.push_back(CalcStep{"max_theta_ja_c_per_w", "(Tj,max − Ta) / chip loss", result.maxThetaJaCPerW,
                             "°C/W", ToSource(sources.maxThetaJa)});
}

Thermal ThermalOf(const Slots& slots)
{
    return Thermal{ValueAt(slots, k_thetaJa), ValueAt(slots, k_ambient), ValueAt(slots, k_maxJunction)};
}

// The heat budget: the chip loss that brings the junction to its maximum, in mW.
double BudgetMw(const Thermal& thermal) noexcept
{
    return (thermal.maxJunctionC - thermal.ambientC) / thermal.thetaJaCPerW * k_mwPerW;
}

void CalculateLinear(const RegulatorHeatRequest& request, const Slots& slots,
                     Calculation<RegulatorHeatResult>& calculation)
{
    const double inputV = ValueAt(slots, k_inputVoltage);
    const double outputV = ValueAt(slots, k_outputVoltage);
    const double outputMa = ValueAt(slots, k_outputCurrent);
    const double groundMa = ValueAt(slots, k_groundCurrent);
    const bool hasGround = request.groundCurrentMa.has_value();
    const double dropV = inputV - outputV;
    RegulatorHeatResult& result = calculation.result;
    std::vector<CalcStep>& steps = calculation.report.steps;
    result.lossMw = dropV * outputMa + groundMa * inputV;
    result.chipLossMw = result.lossMw;
    steps.push_back(CalcStep{
        "loss_mw", hasGround ? "(Vin − Vout) × Iout + I_GND × Vin" : "(Vin − Vout) × Iout (I_GND left out)",
        result.lossMw, "mW", ToSource(k_sbva027Dissipation)});
    steps.push_back(CalcStep{"chip_loss_mw", "loss: a linear regulator's whole loss is in the chip",
                             result.chipLossMw, "mW", ToSource(k_sbva027Dissipation)});
    const Thermal thermal = ThermalOf(slots);
    AddThermal(result.chipLossMw, thermal, {k_sbva027Junction, k_sbva027Junction, k_sbva027Junction}, result,
               steps);

    const double budgetMw = BudgetMw(thermal);
    result.maxDropV = (budgetMw - groundMa * outputV) / (outputMa + groundMa);
    steps.push_back(CalcStep{
        "max_drop_v",
        hasGround ? "((Tj,max − Ta) / θJA − I_GND × Vout) / (Iout + I_GND)" : "(Tj,max − Ta) / (θJA × Iout)",
        *result.maxDropV, "V", ToSource(hasGround ? k_sbva027Procedure : k_sbva027SafeArea)});
    if (dropV > 0.0) {
        result.maxOutputCurrentMa = (budgetMw - groundMa * inputV) / dropV;
        steps.push_back(CalcStep{"max_output_current_ma",
                                 hasGround ? "((Tj,max − Ta) / θJA − I_GND × Vin) / (Vin − Vout)"
                                           : "(Tj,max − Ta) / (θJA × (Vin − Vout))",
                                 *result.maxOutputCurrentMa, "mA",
                                 ToSource(hasGround ? k_sbva027Procedure : k_sbva027SafeArea)});
    }
    calculation.report.methodSources = {ToSource(k_sbva027Procedure)};
}

// The switching case; a refusal if the outside loss is above the whole loss.
std::optional<Refusal> CalculateSwitching(const RegulatorHeatRequest& request, const Slots& slots,
                                          Calculation<RegulatorHeatResult>& calculation)
{
    const double outputMw = ValueAt(slots, k_outputVoltage) * ValueAt(slots, k_outputCurrent);
    const double lossMw = outputMw * (100.0 / ValueAt(slots, k_efficiency) - 1.0);
    if (!std::isfinite(lossMw)) {
        return RefuseTooLarge(k_name);
    }
    const double outsideMw = ValueAt(slots, k_outsideLoss);
    if (outsideMw > lossMw) {
        return RefuseValue(slots.at(k_outsideLoss),
                           std::format("it can't be above the whole loss, {} mW", lossMw),
                           "check the efficiency and whether it already leaves the inductor out");
    }
    RegulatorHeatResult& result = calculation.result;
    std::vector<CalcStep>& steps = calculation.report.steps;
    result.lossMw = lossMw;
    result.chipLossMw = lossMw - outsideMw;
    steps.push_back(
        CalcStep{"output_power_mw", "Vout × Iout", outputMw, "mW", ToSource(k_lm26420Efficiency)});
    steps.push_back(CalcStep{"loss_mw", "Pout × (100 / η − 1), from η = 100 × Pout / (Pout + loss)",
                             result.lossMw, "mW", ToSource(k_lm26420Efficiency)});
    steps.push_back(
        CalcStep{"chip_loss_mw",
                 request.outsideLossMw.has_value() ? "loss − outside loss" : "loss (no outside loss given)",
                 result.chipLossMw, "mW", ToSource(k_lm26420ChipLoss)});
    AddThermal(result.chipLossMw, ThermalOf(slots),
               {k_lm26420ThetaJa, k_lm26420MaxAmbient, k_snva951MaxThetaJa}, result, steps);
    calculation.report.methodSources = {ToSource(k_lm26420Losses), ToSource(k_lm26420Thermal),
                                        ToSource(k_snva951MaxThetaJa)};
    return std::nullopt;
}

bool IsFinite(const std::optional<double> value) noexcept
{
    return !value.has_value() || std::isfinite(*value);
}

// Every result a finite number, but the largest θJA when the chip loses nothing.
bool AreResultsFinite(const RegulatorHeatResult& result) noexcept
{
    const bool isThetaOk = std::isfinite(result.maxThetaJaCPerW) || result.chipLossMw == 0.0;
    return std::isfinite(result.lossMw) && std::isfinite(result.chipLossMw) &&
           std::isfinite(result.junctionC) && std::isfinite(result.marginC) &&
           std::isfinite(result.maxAmbientC) && isThetaOk && IsFinite(result.maxDropV) &&
           IsFinite(result.maxOutputCurrentMa);
}

std::vector<std::string> Warnings(const RegulatorHeatRequest& request, const RegulatorHeatResult& result)
{
    const bool isLinear = request.kind == RegulatorKind::k_Linear;
    std::vector<std::string> warnings{
        "θJA is measured on a standard test board, which \"is not thermally representative of an end-user "
        "application board\" (TI SBVA027, p. 2); the board's copper, layers and thermal vias \"can greatly "
        "affect\" it (TI LM26420, p. 34). Use θJA for this board when you have it."};
    if (!isLinear) {
        warnings.emplace_back(
            "Datasheet efficiency is usually taken at 25 °C and is lower when hotter (TI SNVA951, "
            "p. 4), and it may include the inductor's loss (p. 3); the LM26420's loss table assumes "
            "a 25 °C junction (p. 25).");
    }
    if (!isLinear && !request.outsideLossMw.has_value()) {
        warnings.emplace_back(
            "No outside_loss_mw: the whole loss is counted as the chip's, so the junction reads "
            "high if the inductor's loss is in it (TI SNVA951 Eq. 3, p. 3: Iout² × the inductor's "
            "resistance).");
    }
    if (isLinear && !request.groundCurrentMa.has_value()) {
        warnings.emplace_back(
            "No ground_current_ma: the regulator's own current is left out, as in TI SBVA027 Eq. "
            "3; it adds I_GND × Vin (Eq. 1).");
    }
    if (isLinear && GivenValue(request.groundCurrentMa) > 0.0) {
        warnings.emplace_back(
            "ground_current_ma has no worked example in the sources yet (BACKLOG B228): its I_GND "
            "× Vin term is TI SBVA027 Eq. 1, not checked against printed numbers.");
    }
    if (result.chipLossMw == 0.0) {
        warnings.emplace_back("The chip loses nothing here, so no θJA is too large: max_theta_ja_c_per_w is "
                              "infinite.");
    }
    if (result.maxDropV.value_or(0.0) < 0.0) {
        warnings.emplace_back("max_drop_v is below 0: even with no drop, the regulator's own current alone "
                              "(I_GND × Vout) heats the junction past max_junction_c.");
    }
    if (result.maxOutputCurrentMa.value_or(0.0) < 0.0) {
        warnings.emplace_back(
            "max_output_current_ma is below 0: at this Vin the regulator's own current alone "
            "(I_GND × Vin) heats the junction past max_junction_c, so no output current is "
            "cool enough.");
    }
    if (isLinear && !result.maxOutputCurrentMa.has_value()) {
        warnings.emplace_back("Vin = Vout: the output current adds no heat, so there is no largest current "
                              "(max_output_current_ma is not set).");
    }
    warnings.emplace_back(
        "(practice) A chip with several regulators (the LM26420 has two) heats by all of their "
        "losses together: add them before using θJA.");
    return warnings;
}

Refusal RefuseKind(const RegulatorKind kind)
{
    const bool isNone = kind == RegulatorKind::k_None;
    return Refusal{
        RefusalCode::k_InvalidInput, "regulator_heat.kind",
        isNone ? "regulator_heat.kind is REGULATOR_KIND_NONE: a switch or a wire has no regulator loss"
               : "regulator_heat.kind is not set",
        "set it to REGULATOR_KIND_LINEAR or REGULATOR_KIND_SWITCHING"};
}

} // namespace

CalcOutcome<RegulatorHeatResult> CalculateRegulatorHeat(const RegulatorHeatRequest& request)
{
    const Slots slots = MakeSlots(request);
    if (std::optional<Refusal> refusal = CheckSources(slots)) {
        return std::move(*refusal);
    }
    if (request.kind != RegulatorKind::k_Linear && request.kind != RegulatorKind::k_Switching) {
        return RefuseKind(request.kind);
    }
    if (std::optional<Refusal> refusal = CheckGiven(slots)) {
        return std::move(*refusal);
    }
    if (std::optional<Refusal> refusal = CheckRanges(slots)) {
        return std::move(*refusal);
    }
    if (std::optional<Refusal> refusal = CheckAgainstEachOther(request, slots)) {
        return std::move(*refusal);
    }
    Calculation<RegulatorHeatResult> calculation;
    if (request.kind == RegulatorKind::k_Linear) {
        CalculateLinear(request, slots, calculation);
    } else if (std::optional<Refusal> refusal = CalculateSwitching(request, slots, calculation)) {
        return std::move(*refusal);
    }
    if (!AreResultsFinite(calculation.result)) {
        return RefuseTooLarge(k_name);
    }
    calculation.report.methodVersion = k_regulatorHeatVersion;
    calculation.report.inputs = EchoInputs(slots);
    calculation.report.warnings = Warnings(request, calculation.result);
    return calculation;
}

} // namespace perfboard::calc
