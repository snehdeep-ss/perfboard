#include "perfboard/api/CalcMapping.hpp"

#include "perfboard/calc/AverageCurrent.hpp"
#include "perfboard/calc/BatteryLife.hpp"
#include "perfboard/calc/CrystalLoad.hpp"
#include "perfboard/calc/PowerBudget.hpp"
#include "perfboard/calc/RegulatorHeat.hpp"
#include "perfboard/calc/TrackWidth.hpp"
#include "perfboard/core/EngineException.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <google/protobuf/io/coded_stream.h>
#include <google/protobuf/io/zero_copy_stream_impl_lite.h>
#include <optional>
#include <picosha2.h>
#include <utility>
#include <vector>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;
using Calculation = pb::CalculateRequest::CalculationCase;
using Answer = std::variant<pb::CalculateResponse, CalcRefusal>;

// The typed calculations: each one's CalcKind and its field in CalculateRequest.
struct TypedKind
{
    pb::CalcKind kind;
    Calculation calculation;
    std::string_view field;
};

constexpr std::array k_typedKinds{
    TypedKind{pb::CALC_KIND_CRYSTAL_LOAD, pb::CalculateRequest::kCrystalLoad, "crystal_load"},
    TypedKind{pb::CALC_KIND_REGULATOR_HEAT, pb::CalculateRequest::kRegulatorHeat, "regulator_heat"},
    TypedKind{pb::CALC_KIND_AVERAGE_CURRENT, pb::CalculateRequest::kAverageCurrent, "average_current"},
    TypedKind{pb::CALC_KIND_POWER_BUDGET, pb::CalculateRequest::kPowerBudget, "power_budget"},
    TypedKind{pb::CALC_KIND_BATTERY_LIFE, pb::CalculateRequest::kBatteryLife, "battery_life"},
    TypedKind{pb::CALC_KIND_TRACK_WIDTH, pb::CalculateRequest::kTrackWidth, "track_width"},
};

// "crystal_load, regulator_heat, ... or track_width", for hints.
std::string TypedFields()
{
    std::string fields;
    for (const TypedKind& typed : k_typedKinds) {
        if (&typed == &k_typedKinds.back()) {
            fields += " or ";
        } else if (!fields.empty()) {
            fields += ", ";
        }
        fields += typed.field;
    }
    return fields;
}

// A kind's name in the proto, or its number when this build's enum doesn't define it.
std::string KindName(const pb::CalcKind kind)
{
    const std::string name = pb::CalcKind_Name(kind);
    return name.empty() ? std::format("{} (not a kind this engine knows)", static_cast<int>(kind)) : name;
}

const TypedKind* FindKind(const pb::CalcKind kind)
{
    const auto* found = std::ranges::find(k_typedKinds, kind, &TypedKind::kind);
    return found == k_typedKinds.end() ? nullptr : found;
}

const TypedKind* FindCalculation(const Calculation calculation)
{
    const auto* found = std::ranges::find(k_typedKinds, calculation, &TypedKind::calculation);
    return found == k_typedKinds.end() ? nullptr : found;
}

CalcRefusal Refuse(const grpc::StatusCode status, const calc::RefusalCode code, std::string input,
                   std::string message, std::string hint)
{
    CalcRefusal refusal{status, {}};
    refusal.error.set_code(std::string(calc::CodeName(code)));
    refusal.error.set_input(std::move(input));
    refusal.error.set_message(std::move(message));
    refusal.error.set_hint(std::move(hint));
    return refusal;
}

CalcRefusal ToRefusal(const calc::Refusal& in)
{
    const bool isUnbuilt =
        in.code == calc::RefusalCode::k_NotImplemented || in.code == calc::RefusalCode::k_UnsupportedCase;
    return Refuse(isUnbuilt ? grpc::StatusCode::UNIMPLEMENTED : grpc::StatusCode::INVALID_ARGUMENT, in.code,
                  in.input, in.message, in.hint);
}

// The old form: a `kind` with no typed calculation. A kind with a typed message is refused for its missing
// sources, one with none for having no calculator, via current for having no sourced method; no kind, or one
// this build doesn't know, as a request with no calculation.
CalcRefusal RefuseOldForm(const pb::CalculateRequest& request)
{
    const pb::CalcKind kind = request.kind();
    const std::string name = KindName(kind);
    if (const TypedKind* typed = FindKind(kind)) {
        const bool hasInputs = !request.inputs().empty();
        return Refuse(
            grpc::StatusCode::INVALID_ARGUMENT, calc::RefusalCode::k_SourceMissing,
            hasInputs ? "inputs" : "calculation",
            std::format("kind {} {} is the old form: its numbers carry no sources", name,
                        hasInputs ? "with a map of inputs" : "with no calculation"),
            std::format("set the calculation {} instead, every input a cited number with its source "
                        "(docs/design/calculators.md)",
                        typed->field));
    }
    switch (kind) {
    case pb::CALC_KIND_IMPEDANCE:
    case pb::CALC_KIND_VOLTAGE_DIVIDER:
    case pb::CALC_KIND_RC_FILTER:
    case pb::CALC_KIND_CLEARANCE_VOLTAGE:
        return Refuse(grpc::StatusCode::UNIMPLEMENTED, calc::RefusalCode::k_NotImplemented, "kind",
                      std::format("kind {} has no calculator yet", name),
                      "planned with the proto's other kinds: BACKLOG B217 (M8b, or when a stage skill asks)");
    case pb::CALC_KIND_VIA_CURRENT:
        return Refuse(grpc::StatusCode::UNIMPLEMENTED, calc::RefusalCode::k_UnsupportedCase, "kind",
                      std::format("kind {} has no method with a worked example from a real source yet", name),
                      "waits for one: BACKLOG B224 (with IPC-2152 itself, B221)");
    case pb::CALC_KIND_UNSPECIFIED:
        return Refuse(grpc::StatusCode::INVALID_ARGUMENT, calc::RefusalCode::k_InvalidInput, "calculation",
                      "no calculation is set", std::format("set one: {}", TypedFields()));
    default:
        break;
    }
    if (pb::CalcKind_IsValid(kind)) { // a kind the proto has but nothing here handles: a bug of ours
        return Refuse(grpc::StatusCode::UNIMPLEMENTED, calc::RefusalCode::k_NotImplemented, "kind",
                      std::format("kind {} has no calculator in this engine", name),
                      std::format("set one of the calculations: {}", TypedFields()));
    }
    return Refuse(grpc::StatusCode::INVALID_ARGUMENT, calc::RefusalCode::k_InvalidInput, "kind",
                  std::format("kind is {}", name),
                  std::format("set one of the calculations: {}", TypedFields()));
}

// The request's form when it sets a typed calculation: `kind` unset or the calculation's own, and none of the
// old form's fields.
std::optional<CalcRefusal> CheckForm(const pb::CalculateRequest& request, const TypedKind& typed)
{
    if (request.kind() != pb::CALC_KIND_UNSPECIFIED && request.kind() != typed.kind) {
        return Refuse(
            grpc::StatusCode::INVALID_ARGUMENT, calc::RefusalCode::k_InvalidInput, "kind",
            std::format("kind is {}, but the calculation is {}", KindName(request.kind()), typed.field),
            std::format("leave kind unset, or set it to {}", pb::CalcKind_Name(typed.kind)));
    }
    for (const auto& [field, isSet] : {std::pair{"inputs", !request.inputs().empty()},
                                       std::pair{"stackup_preset", !request.stackup_preset().empty()}}) {
        if (isSet) {
            return Refuse(grpc::StatusCode::INVALID_ARGUMENT, calc::RefusalCode::k_InvalidInput, field,
                          std::format("{} is the old form's: the calculation {} takes its inputs in its own "
                                      "message",
                                      field, typed.field),
                          std::format("leave {} out", field));
        }
    }
    return std::nullopt;
}

// ---- The proto to the library ----

calc::Source FromProto(const pb::Source& in)
{
    return calc::Source{in.kind(), in.title(), in.locator(), in.quote()};
}

// A cited number the request may leave out (a message field: proto3 keeps whether it is set).
std::optional<calc::CitedNumber> Given(const bool isSet, const pb::CitedNumber& in)
{
    if (!isSet) {
        return std::nullopt;
    }
    return calc::CitedNumber{in.value(), FromProto(in.source())};
}

std::optional<calc::CitedLength> Given(const bool isSet, const pb::CitedLength& in)
{
    if (!isSet) {
        return std::nullopt;
    }
    return calc::CitedLength{in.value_nm(), FromProto(in.source())};
}

calc::RegulatorKind FromProto(const pb::RegulatorKind in)
{
    switch (in) {
    case pb::REGULATOR_KIND_NONE:
        return calc::RegulatorKind::k_None;
    case pb::REGULATOR_KIND_LINEAR:
        return calc::RegulatorKind::k_Linear;
    case pb::REGULATOR_KIND_SWITCHING:
        return calc::RegulatorKind::k_Switching;
    default: // unset, or a number the enum doesn't define: the calculator refuses it as not set
        return calc::RegulatorKind::k_Unspecified;
    }
}

calc::CrystalLoadRequest FromProto(const pb::CrystalLoadRequest& in)
{
    return calc::CrystalLoadRequest{Given(in.has_load_capacitance_pf(), in.load_capacitance_pf()),
                                    Given(in.has_stray_capacitance_pf(), in.stray_capacitance_pf())};
}

calc::RegulatorHeatRequest FromProto(const pb::RegulatorHeatRequest& in)
{
    return calc::RegulatorHeatRequest{FromProto(in.kind()),
                                      Given(in.has_input_voltage_v(), in.input_voltage_v()),
                                      Given(in.has_output_voltage_v(), in.output_voltage_v()),
                                      Given(in.has_output_current_ma(), in.output_current_ma()),
                                      Given(in.has_ground_current_ma(), in.ground_current_ma()),
                                      Given(in.has_efficiency_percent(), in.efficiency_percent()),
                                      Given(in.has_outside_loss_mw(), in.outside_loss_mw()),
                                      Given(in.has_theta_ja_c_per_w(), in.theta_ja_c_per_w()),
                                      Given(in.has_ambient_c(), in.ambient_c()),
                                      Given(in.has_max_junction_c(), in.max_junction_c())};
}

calc::AverageCurrentRequest FromProto(const pb::AverageCurrentRequest& in)
{
    calc::AverageCurrentRequest out;
    out.states.reserve(static_cast<std::size_t>(in.states_size()));
    for (const pb::AverageCurrentRequest::State& state : in.states()) {
        out.states.push_back(calc::AverageCurrentRequest::State{
            state.name(), Given(state.has_current_ma(), state.current_ma()),
            Given(state.has_duration_ms(), state.duration_ms())});
    }
    return out;
}

std::vector<calc::PowerBudgetRequest::ModeValue>
FromProto(const google::protobuf::RepeatedPtrField<pb::PowerBudgetRequest::ModeValue>& in)
{
    std::vector<calc::PowerBudgetRequest::ModeValue> out;
    out.reserve(static_cast<std::size_t>(in.size()));
    for (const pb::PowerBudgetRequest::ModeValue& value : in) {
        out.push_back(
            calc::PowerBudgetRequest::ModeValue{value.mode(), Given(value.has_value(), value.value())});
    }
    return out;
}

calc::PowerBudgetRequest FromProto(const pb::PowerBudgetRequest& in)
{
    using Out = calc::PowerBudgetRequest;
    Out out;
    out.batteryVoltageV = Given(in.has_battery_voltage_v(), in.battery_voltage_v());
    out.modes.reserve(static_cast<std::size_t>(in.modes_size()));
    for (const pb::PowerBudgetRequest::Mode& mode : in.modes()) {
        out.modes.push_back(Out::Mode{mode.name(), Given(mode.has_duration_ms(), mode.duration_ms())});
    }
    out.rails.reserve(static_cast<std::size_t>(in.rails_size()));
    for (const pb::PowerBudgetRequest::Rail& rail : in.rails()) {
        out.rails.push_back(Out::Rail{rail.name(), rail.fed_by(),
                                      Given(rail.has_voltage_v(), rail.voltage_v()),
                                      FromProto(rail.regulator()), FromProto(rail.ground_current_ma()),
                                      FromProto(rail.efficiency_percent())});
    }
    out.loads.reserve(static_cast<std::size_t>(in.loads_size()));
    for (const pb::PowerBudgetRequest::Load& load : in.loads()) {
        out.loads.push_back(Out::Load{load.name(), load.rail(), FromProto(load.current_ma())});
    }
    return out;
}

calc::BatteryLifeRequest FromProto(const pb::BatteryLifeRequest& in)
{
    return calc::BatteryLifeRequest{Given(in.has_capacity_mah(), in.capacity_mah()),
                                    Given(in.has_average_current_ma(), in.average_current_ma())};
}

calc::TrackWidthRequest::Layer FromProto(const pb::TrackWidthRequest::Layer in)
{
    switch (in) {
    case pb::TrackWidthRequest::LAYER_OUTER:
        return calc::TrackWidthRequest::Layer::k_Outer;
    case pb::TrackWidthRequest::LAYER_INNER:
        return calc::TrackWidthRequest::Layer::k_Inner;
    default: // unset, or a number the enum doesn't define: the calculator refuses it as not set
        return calc::TrackWidthRequest::Layer::k_Unspecified;
    }
}

calc::TrackWidthRequest FromProto(const pb::TrackWidthRequest& in)
{
    return calc::TrackWidthRequest{FromProto(in.layer()), Given(in.has_current_ma(), in.current_ma()),
                                   Given(in.has_copper_thickness(), in.copper_thickness()),
                                   Given(in.has_temperature_rise_c(), in.temperature_rise_c()),
                                   Given(in.has_width(), in.width())};
}

// ---- The library's answer to the proto ----

void ToProto(const calc::Source& in, pb::Source& out)
{
    out.set_kind(in.kind);
    out.set_title(in.title);
    out.set_locator(in.locator);
    out.set_quote(in.quote);
}

void ToProto(const calc::CalcReport& in, pb::CalculateResponse& out)
{
    out.set_method_version(in.methodVersion);
    for (const calc::CalcStep& step : in.steps) {
        pb::CalcStep& added = *out.add_steps();
        added.set_name(step.name);
        added.set_formula(step.formula);
        added.set_value(step.value);
        added.set_unit(step.unit);
        ToProto(step.source, *added.mutable_source());
    }
    for (const calc::Source& source : in.methodSources) {
        ToProto(source, *out.add_method_sources());
    }
    if (!in.methodSources.empty()) {
        ToProto(in.methodSources.front(), *out.mutable_method());
    }
    for (const calc::CalcInput& input : in.inputs) {
        pb::CalcInput& added = *out.add_inputs();
        added.set_name(input.name);
        added.set_value(input.value);
        added.set_unit(input.unit);
        ToProto(input.source, *added.mutable_source());
    }
    for (const std::string& warning : in.warnings) {
        out.add_warnings(warning);
    }
}

void ToProto(const calc::CrystalLoadResult& in, pb::CalculateResponse& out)
{
    out.mutable_crystal_load()->set_each_capacitor_pf(in.eachCapacitorPf);
}

void ToProto(const calc::RegulatorHeatResult& in, pb::CalculateResponse& out)
{
    pb::RegulatorHeatResult& result = *out.mutable_regulator_heat();
    result.set_loss_mw(in.lossMw);
    result.set_chip_loss_mw(in.chipLossMw);
    result.set_junction_c(in.junctionC);
    result.set_margin_c(in.marginC);
    result.set_max_ambient_c(in.maxAmbientC);
    result.set_max_theta_ja_c_per_w(in.maxThetaJaCPerW);
    if (in.maxDropV.has_value()) {
        result.set_max_drop_v(*in.maxDropV);
    }
    if (in.maxOutputCurrentMa.has_value()) {
        result.set_max_output_current_ma(*in.maxOutputCurrentMa);
    }
}

void ToProto(const calc::AverageCurrentResult& in, pb::CalculateResponse& out)
{
    pb::AverageCurrentResult& result = *out.mutable_average_current();
    result.set_average_ma(in.averageMa);
    result.set_peak_ma(in.peakMa);
    result.set_cycle_ms(in.cycleMs);
}

void ToProto(const calc::PowerBudgetResult& in, pb::CalculateResponse& out)
{
    pb::PowerBudgetResult& result = *out.mutable_power_budget();
    for (const calc::PowerBudgetResult::RailMode& railMode : in.railModes) {
        pb::PowerBudgetResult::RailMode& added = *result.add_rail_modes();
        added.set_rail(railMode.rail);
        added.set_mode(railMode.mode);
        added.set_current_ma(railMode.currentMa);
        added.set_power_mw(railMode.powerMw);
        added.set_regulator_loss_mw(railMode.regulatorLossMw);
    }
    for (const calc::PowerBudgetResult::BatteryMode& mode : in.battery) {
        pb::PowerBudgetResult::BatteryMode& added = *result.add_battery();
        added.set_mode(mode.mode);
        added.set_current_ma(mode.currentMa);
        added.set_power_mw(mode.powerMw);
    }
    result.set_battery_average_ma(in.batteryAverageMa);
    result.set_battery_peak_ma(in.batteryPeakMa);
}

void ToProto(const calc::BatteryLifeResult& in, pb::CalculateResponse& out)
{
    pb::BatteryLifeResult& result = *out.mutable_battery_life();
    result.set_life_h(in.lifeH);
    result.set_life_days(in.lifeDays);
    result.set_life_years(in.lifeYears);
}

void ToProto(const calc::TrackWidthResult& in, pb::CalculateResponse& out)
{
    pb::TrackWidthResult& result = *out.mutable_track_width();
    result.set_width_nm(in.widthNm);
    result.set_temperature_rise_c(in.temperatureRiseC);
}

// A calculator's outcome as the reply, its calc_id made from `calculation` (the typed request it answers).
template <typename TResult>
Answer ToAnswer(const calc::CalcOutcome<TResult>& outcome, const google::protobuf::Message& calculation)
{
    if (const auto* refusal = std::get_if<calc::Refusal>(&outcome)) {
        return ToRefusal(*refusal);
    }
    const auto& answer = std::get<calc::Calculation<TResult>>(outcome);
    pb::CalculateResponse response;
    ToProto(answer.result, response);
    ToProto(answer.report, response);
    response.set_calc_id(CalcId(answer.report.methodVersion, calculation));
    return response;
}

Answer Run(const pb::CalculateRequest& request)
{
    switch (request.calculation_case()) {
    case pb::CalculateRequest::kCrystalLoad:
        return ToAnswer(calc::CalculateCrystalLoad(FromProto(request.crystal_load())),
                        request.crystal_load());
    case pb::CalculateRequest::kRegulatorHeat:
        return ToAnswer(calc::CalculateRegulatorHeat(FromProto(request.regulator_heat())),
                        request.regulator_heat());
    case pb::CalculateRequest::kAverageCurrent:
        return ToAnswer(calc::CalculateAverageCurrent(FromProto(request.average_current())),
                        request.average_current());
    case pb::CalculateRequest::kPowerBudget:
        return ToAnswer(calc::CalculatePowerBudget(FromProto(request.power_budget())),
                        request.power_budget());
    case pb::CalculateRequest::kBatteryLife:
        return ToAnswer(calc::CalculateBatteryLife(FromProto(request.battery_life())),
                        request.battery_life());
    case pb::CalculateRequest::kTrackWidth:
        return ToAnswer(calc::CalculateTrackWidth(FromProto(request.track_width())), request.track_width());
    case pb::CalculateRequest::CALCULATION_NOT_SET:
        break;
    }
    return RefuseOldForm(request);
}

} // namespace

std::variant<pb::CalculateResponse, CalcRefusal> RunCalculation(const pb::CalculateRequest& request)
{
    if (const TypedKind* typed = FindCalculation(request.calculation_case())) {
        if (std::optional<CalcRefusal> refusal = CheckForm(request, *typed)) {
            return *std::move(refusal);
        }
    }
    return Run(request);
}

std::string CalcId(const std::string_view methodVersion, const google::protobuf::Message& calculation)
{
    std::string bytes(methodVersion);
    bytes.push_back('\0');
    {
        google::protobuf::io::StringOutputStream stream(&bytes);
        google::protobuf::io::CodedOutputStream coded(&stream);
        coded.SetSerializationDeterministic(true);
        if (!calculation.SerializeToCodedStream(&coded)) {
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        "protobuf could not write the calculation to make its calc_id");
        }
    }
    return "sha256:" + picosha2::hash256_hex_string(bytes);
}

} // namespace perfboard::api
