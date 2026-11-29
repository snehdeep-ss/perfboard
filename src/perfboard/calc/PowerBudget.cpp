#include "perfboard/calc/PowerBudget.hpp"

#include "perfboard/calc/InputChecks.hpp"
#include "perfboard/calc/MethodSources.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::calc {

namespace {

using Request = PowerBudgetRequest;
using ModeValue = PowerBudgetRequest::ModeValue;

constexpr std::string_view k_name = "power_budget";
constexpr std::string_view k_nameHint = "name a mode or rail this request defines (names are case-sensitive)";

std::string RailPath(const Request::Rail& rail, const std::string_view field)
{
    return std::format("power_budget.rails[{}].{}", rail.name, field);
}

std::string LoadPath(const Request::Load& load, const std::string_view field)
{
    return std::format("power_budget.loads[{}].{}", load.name, field);
}

template <typename TItem>
std::optional<std::size_t> IndexOf(const std::vector<TItem>& items, const std::string_view name)
{
    const auto found = std::ranges::find(items, name, &TItem::name);
    return found == items.end() ? std::nullopt
                                : std::optional(static_cast<std::size_t>(found - items.begin()));
}

// The entries of `values` for `mode`.
std::size_t CountFor(const std::vector<ModeValue>& values, const std::string_view mode)
{
    return static_cast<std::size_t>(std::ranges::count(values, mode, &ModeValue::mode));
}

// The value for `mode` (0 when there is none; read only after CheckCoverage).
double ValueFor(const std::vector<ModeValue>& values, const std::string_view mode)
{
    const auto found = std::ranges::find(values, mode, &ModeValue::mode);
    return found == values.end() ? 0.0 : GivenValue(found->value);
}

// Every cited number, in field order.
std::vector<InputSlot> MakeSlots(const Request& request)
{
    std::vector<InputSlot> slots;
    slots.push_back(InputSlot{"power_budget.battery_voltage_v", "V", &request.batteryVoltageV,
                              InputUse::k_Required, Range::k_AboveZero});
    for (const Request::Mode& mode : request.modes) {
        slots.push_back(InputSlot{std::format("power_budget.modes[{}].duration_ms", mode.name), "ms",
                                  &mode.durationMs, InputUse::k_Required, Range::k_AboveZero});
    }
    for (const Request::Rail& rail : request.rails) {
        slots.push_back(InputSlot{RailPath(rail, "voltage_v"), "V", &rail.voltageV, InputUse::k_Required,
                                  Range::k_AboveZero});
        const bool isLinear = rail.regulator == RegulatorKind::k_Linear;
        for (const ModeValue& value : rail.groundCurrentMa) {
            slots.push_back(InputSlot{
                std::format("{}[{}]", RailPath(rail, "ground_current_ma"), value.mode), "mA", &value.value,
                isLinear ? InputUse::k_Required : InputUse::k_Unused, Range::k_ZeroOrMore});
        }
        const bool isSwitching = rail.regulator == RegulatorKind::k_Switching;
        for (const ModeValue& value : rail.efficiencyPercent) {
            slots.push_back(InputSlot{
                std::format("{}[{}]", RailPath(rail, "efficiency_percent"), value.mode), "%", &value.value,
                isSwitching ? InputUse::k_Required : InputUse::k_Unused, Range::k_Percent});
        }
    }
    for (const Request::Load& load : request.loads) {
        for (const ModeValue& value : load.currentMa) {
            slots.push_back(InputSlot{std::format("{}[{}]", LoadPath(load, "current_ma"), value.mode), "mA",
                                      &value.value, InputUse::k_Required, Range::k_ZeroOrMore});
        }
    }
    return slots;
}

bool IsKnownKind(const RegulatorKind kind) noexcept
{
    return kind == RegulatorKind::k_None || kind == RegulatorKind::k_Linear ||
           kind == RegulatorKind::k_Switching;
}

// INVALID_INPUT for a rail's regulator: not set (or not a kind at all), or a list it has no use for.
std::optional<Refusal> CheckRegulator(const Request::Rail& rail)
{
    if (!IsKnownKind(rail.regulator)) {
        return RefuseInput(
            RailPath(rail, "regulator"), std::format("{} is not set", RailPath(rail, "regulator")),
            "set it to REGULATOR_KIND_NONE, REGULATOR_KIND_LINEAR or REGULATOR_KIND_SWITCHING");
    }
    if (rail.regulator != RegulatorKind::k_Linear && !rail.groundCurrentMa.empty()) {
        return RefuseInput(
            RailPath(rail, "ground_current_ma"),
            std::format("{} is given, but only a linear rail uses it", RailPath(rail, "ground_current_ma")),
            "leave it out, or check the rail's regulator");
    }
    if (rail.regulator != RegulatorKind::k_Switching && !rail.efficiencyPercent.empty()) {
        return RefuseInput(RailPath(rail, "efficiency_percent"),
                           std::format("{} is given, but only a switching rail uses it",
                                       RailPath(rail, "efficiency_percent")),
                           "leave it out, or check the rail's regulator");
    }
    return std::nullopt;
}

// A list of values by mode: at most k_maxModes items (whether one per mode is CheckCoverage's), each mode's
// name within k_maxNameBytes. `path` names the list ("power_budget.rails[1V2].efficiency_percent"); its
// rail's or load's name is already known to be short.
std::optional<Refusal> CheckModeValuesSize(const std::string& path, const std::vector<ModeValue>& values)
{
    if (values.size() > k_maxModes) {
        return RefuseInput(path,
                           std::format("{} has {} items: it takes at most {}, one per mode", path,
                                       values.size(), k_maxModes),
                           "give one value per mode");
    }
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (std::optional<Refusal> refusal = CheckNameLength(path, i, "mode", values[i].mode)) {
            return refusal;
        }
    }
    return std::nullopt;
}

std::optional<Refusal> CheckRailsSize(const std::vector<Request::Rail>& rails)
{
    for (std::size_t i = 0; i < rails.size(); ++i) {
        const Request::Rail& rail = rails[i];
        for (const auto& [field, name] : {std::pair{"name", &rail.name}, std::pair{"fed_by", &rail.fedBy}}) {
            if (std::optional<Refusal> refusal = CheckNameLength("power_budget.rails", i, field, *name)) {
                return refusal;
            }
        }
        if (std::optional<Refusal> refusal =
                CheckModeValuesSize(RailPath(rail, "ground_current_ma"), rail.groundCurrentMa)) {
            return refusal;
        }
        if (std::optional<Refusal> refusal =
                CheckModeValuesSize(RailPath(rail, "efficiency_percent"), rail.efficiencyPercent)) {
            return refusal;
        }
    }
    return std::nullopt;
}

std::optional<Refusal> CheckLoadsSize(const std::vector<Request::Load>& loads)
{
    for (std::size_t i = 0; i < loads.size(); ++i) {
        const Request::Load& load = loads[i];
        for (const auto& [field, name] : {std::pair{"name", &load.name}, std::pair{"rail", &load.rail}}) {
            if (std::optional<Refusal> refusal = CheckNameLength("power_budget.loads", i, field, *name)) {
                return refusal;
            }
        }
        if (std::optional<Refusal> refusal =
                CheckModeValuesSize(LoadPath(load, "current_ma"), load.currentMa)) {
            return refusal;
        }
    }
    return std::nullopt;
}

// The request's size, before anything else (InputChecks): the lists' lengths, then each item's names and
// lists of values by mode, in field order.
std::optional<Refusal> CheckSize(const Request& request)
{
    if (std::optional<Refusal> refusal = CheckCount("power_budget.modes", request.modes.size(), k_maxModes)) {
        return refusal;
    }
    if (std::optional<Refusal> refusal = CheckCount("power_budget.rails", request.rails.size(), k_maxRails)) {
        return refusal;
    }
    if (std::optional<Refusal> refusal = CheckCount("power_budget.loads", request.loads.size(), k_maxLoads)) {
        return refusal;
    }
    for (std::size_t i = 0; i < request.modes.size(); ++i) {
        if (std::optional<Refusal> refusal =
                CheckNameLength("power_budget.modes", i, "name", request.modes[i].name)) {
            return refusal;
        }
    }
    if (std::optional<Refusal> refusal = CheckRailsSize(request.rails)) {
        return refusal;
    }
    return CheckLoadsSize(request.loads);
}

// INVALID_INPUT for the lists themselves, after CheckSize and the sources: their names, each rail's
// regulator, each load's rail.
std::optional<Refusal> CheckLists(const Request& request)
{
    if (std::optional<Refusal> refusal = CheckNames("power_budget.modes", NamesOf(request.modes))) {
        return refusal;
    }
    if (std::optional<Refusal> refusal = CheckNames("power_budget.rails", NamesOf(request.rails))) {
        return refusal;
    }
    if (std::optional<Refusal> refusal = CheckNames("power_budget.loads", NamesOf(request.loads))) {
        return refusal;
    }
    for (const Request::Rail& rail : request.rails) {
        if (std::optional<Refusal> refusal = CheckRegulator(rail)) {
            return refusal;
        }
    }
    for (const Request::Load& load : request.loads) {
        if (IsBlank(load.rail)) {
            return RefuseInput(LoadPath(load, "rail"), std::format("{} is empty", LoadPath(load, "rail")),
                               "name the rail the load is on");
        }
    }
    return std::nullopt;
}

// INVALID_INPUT unless `values` has exactly one entry for each of the request's modes.
std::optional<Refusal> CheckOnePerMode(const Request& request, const std::vector<ModeValue>& values,
                                       const std::string& path, const std::string_view why)
{
    for (const Request::Mode& mode : request.modes) {
        const std::size_t count = CountFor(values, mode.name);
        if (count == 0) {
            return RefuseInput(std::format("{}[{}]", path, mode.name),
                               std::format("{}[{}] is missing: {}", path, mode.name, why),
                               "give one value for each mode, with its source");
        }
        if (count > 1) {
            return RefuseInput(std::format("{}[{}]", path, mode.name),
                               std::format("{}[{}] is given {} times", path, mode.name, count),
                               "give one value for each mode");
        }
    }
    return std::nullopt;
}

// INVALID_INPUT for a value missing or repeated for a mode.
std::optional<Refusal> CheckCoverage(const Request& request)
{
    for (const Request::Rail& rail : request.rails) {
        std::optional<Refusal> refusal;
        if (rail.regulator == RegulatorKind::k_Switching) {
            refusal = CheckOnePerMode(request, rail.efficiencyPercent, RailPath(rail, "efficiency_percent"),
                                      "a switcher's efficiency is needed in every mode, at that mode's load");
        } else if (rail.regulator == RegulatorKind::k_Linear && !rail.groundCurrentMa.empty()) {
            refusal = CheckOnePerMode(request, rail.groundCurrentMa, RailPath(rail, "ground_current_ma"),
                                      "give the regulator's own current for every mode, or for none");
        }
        if (refusal.has_value()) {
            return refusal;
        }
    }
    for (const Request::Load& load : request.loads) {
        if (std::optional<Refusal> refusal =
                CheckOnePerMode(request, load.currentMa, LoadPath(load, "current_ma"),
                                "a load's current is needed in every mode")) {
            return refusal;
        }
    }
    return std::nullopt;
}

// INVALID_INPUT for a rail's voltage against its feed's (where the feed is known).
std::optional<Refusal> CheckFeedVoltages(const Request& request)
{
    for (const Request::Rail& rail : request.rails) {
        const std::optional<std::size_t> feed = IndexOf(request.rails, rail.fedBy);
        if (!rail.fedBy.empty() && !feed.has_value()) {
            continue; // UNKNOWN_NAME, later
        }
        const double feedV = feed.has_value() ? GivenValue(request.rails.at(*feed).voltageV)
                                              : GivenValue(request.batteryVoltageV);
        const double railV = GivenValue(rail.voltageV);
        const std::string path = RailPath(rail, "voltage_v");
        if (rail.regulator == RegulatorKind::k_None && railV != feedV) {
            return RefuseInput(
                path,
                std::format("{} is {} V: a rail with no regulator has its feed's voltage, {} V", path, railV,
                            feedV),
                "give it the feed's voltage, or set its regulator");
        }
        if (rail.regulator == RegulatorKind::k_Linear && railV > feedV) {
            return RefuseInput(
                path,
                std::format("{} is {} V: a linear regulator's output can't be above its input, {} V", path,
                            railV, feedV),
                "a step-up needs a switching regulator");
        }
    }
    return std::nullopt;
}

Refusal UnknownName(std::string input, const std::string_view what, const std::string_view name)
{
    std::string message = std::format("{} is \"{}\": no {} has that name", input, name, what);
    return Refusal{RefusalCode::k_UnknownName, std::move(input), std::move(message), std::string(k_nameHint)};
}

std::optional<Refusal> CheckModesKnown(const Request& request, const std::vector<ModeValue>& values,
                                       const std::string& path)
{
    for (const ModeValue& value : values) {
        if (!IndexOf(request.modes, value.mode).has_value()) {
            return UnknownName(std::format("{}[{}]", path, value.mode), "mode", value.mode);
        }
    }
    return std::nullopt;
}

// UNKNOWN_NAME, in field order: a rail's feed and modes, then a load's rail and modes.
std::optional<Refusal> CheckNamesKnown(const Request& request)
{
    for (const Request::Rail& rail : request.rails) {
        if (!rail.fedBy.empty() && !IndexOf(request.rails, rail.fedBy).has_value()) {
            return UnknownName(RailPath(rail, "fed_by"), "rail", rail.fedBy);
        }
        for (const auto& refusal :
             {CheckModesKnown(request, rail.groundCurrentMa, RailPath(rail, "ground_current_ma")),
              CheckModesKnown(request, rail.efficiencyPercent, RailPath(rail, "efficiency_percent"))}) {
            if (refusal.has_value()) {
                return refusal;
            }
        }
    }
    for (const Request::Load& load : request.loads) {
        if (!IndexOf(request.rails, load.rail).has_value()) {
            return UnknownName(LoadPath(load, "rail"), "rail", load.rail);
        }
        if (std::optional<Refusal> refusal =
                CheckModesKnown(request, load.currentMa, LoadPath(load, "current_ma"))) {
            return refusal;
        }
    }
    return std::nullopt;
}

// A rail's feed when it is the battery.
constexpr std::size_t k_battery = std::numeric_limits<std::size_t>::max();

// Each rail's feed: another rail's index, or k_battery (every name known by now).
std::vector<std::size_t> FeedsOf(const Request& request)
{
    std::vector<std::size_t> feeds;
    feeds.reserve(request.rails.size());
    for (const Request::Rail& rail : request.rails) {
        feeds.push_back(rail.fedBy.empty() ? k_battery
                                           : IndexOf(request.rails, rail.fedBy).value_or(k_battery));
    }
    return feeds;
}

// RAIL_LOOP for the first rail, in request order, that its own feeds lead back to.
std::optional<Refusal> CheckLoops(const Request& request, const std::vector<std::size_t>& feeds)
{
    for (std::size_t start = 0; start < feeds.size(); ++start) {
        std::string chain = request.rails.at(start).name;
        std::size_t at = feeds.at(start);
        for (std::size_t step = 0; at != k_battery && step < feeds.size(); ++step) {
            chain += std::format(" ← {}", request.rails.at(at).name);
            if (at == start) {
                const std::string path = RailPath(request.rails.at(start), "fed_by");
                return Refusal{RefusalCode::k_RailLoop, path,
                               std::format("{}: the rails feed each other in a loop ({})", path, chain),
                               "every chain of rails must end at the battery (an empty fed_by)"};
            }
            at = feeds.at(at);
        }
    }
    return std::nullopt;
}

// What one rail carries in one mode.
struct Flow
{
    double outputMa = 0.0;
    double powerMw = 0.0;
    double lossMw = 0.0;
    double inputMa = 0.0;
};

// The rails, each after every rail it feeds (the deepest first; ties in request order).
std::vector<std::size_t> LeavesFirst(const std::vector<std::size_t>& feeds)
{
    std::vector<std::size_t> depth(feeds.size(), 0);
    for (std::size_t rail = 0; rail < feeds.size(); ++rail) {
        for (std::size_t at = feeds.at(rail); at != k_battery; at = feeds.at(at)) {
            ++depth.at(rail);
        }
    }
    std::vector<std::size_t> order(feeds.size());
    for (std::size_t rail = 0; rail < order.size(); ++rail) {
        order.at(rail) = rail;
    }
    std::ranges::stable_sort(
        order, [&depth](const std::size_t a, const std::size_t b) { return depth.at(a) > depth.at(b); });
    return order;
}

// The rails as a tree: each one's feed, and an order that puts every rail after the rails it feeds.
struct RailTree
{
    std::vector<std::size_t> feeds;
    std::vector<std::size_t> leavesFirst;
};

// The flows of every rail in one mode, and the battery's current.
double FlowsInMode(const Request& request, const RailTree& tree, const std::string_view mode,
                   std::vector<Flow>& flows)
{
    flows.assign(request.rails.size(), Flow{});
    for (const Request::Load& load : request.loads) {
        flows.at(IndexOf(request.rails, load.rail).value_or(0)).outputMa += ValueFor(load.currentMa, mode);
    }
    double batteryMa = 0.0;
    for (const std::size_t at : tree.leavesFirst) {
        const Request::Rail& rail = request.rails.at(at);
        Flow& flow = flows.at(at);
        const double railV = GivenValue(rail.voltageV);
        const std::size_t feed = tree.feeds.at(at);
        const double feedV = feed != k_battery ? GivenValue(request.rails.at(feed).voltageV)
                                               : GivenValue(request.batteryVoltageV);
        flow.powerMw = railV * flow.outputMa;
        if (rail.regulator == RegulatorKind::k_Linear) {
            const double groundMa = ValueFor(rail.groundCurrentMa, mode);
            flow.inputMa = flow.outputMa + groundMa;
            flow.lossMw = (feedV - railV) * flow.outputMa + groundMa * feedV;
        } else if (rail.regulator == RegulatorKind::k_Switching) {
            flow.lossMw = flow.powerMw * (100.0 / ValueFor(rail.efficiencyPercent, mode) - 1.0);
            flow.inputMa = (flow.powerMw + flow.lossMw) / feedV;
        } else {
            flow.inputMa = flow.outputMa;
        }
        if (feed != k_battery) {
            flows.at(feed).outputMa += flow.inputMa;
        } else {
            batteryMa += flow.inputMa;
        }
    }
    return batteryMa;
}

bool IsFinite(const Flow& flow) noexcept
{
    return std::isfinite(flow.outputMa) && std::isfinite(flow.powerMw) && std::isfinite(flow.lossMw) &&
           std::isfinite(flow.inputMa);
}

// A rail-mode's four steps.
void AddRailSteps(const Request::Rail& rail, const std::string_view mode, const Flow& flow,
                  std::vector<CalcStep>& steps)
{
    const std::string at = std::format("rail_modes[{}][{}]", rail.name, mode);
    const Source arithmetic = Arithmetic(k_powerBudgetVersion);
    steps.push_back(CalcStep{at + ".current_ma", "Σ its loads + Σ the input currents of the rails it feeds",
                             flow.outputMa, "mA", arithmetic});
    steps.push_back(CalcStep{at + ".power_mw", "V × current", flow.powerMw, "mW", arithmetic});
    const bool hasGround = !rail.groundCurrentMa.empty();
    switch (rail.regulator) {
    case RegulatorKind::k_Linear:
        steps.push_back(CalcStep{at + ".regulator_loss_mw",
                                 hasGround ? "(Vfeed − V) × current + I_GND × Vfeed"
                                           : "(Vfeed − V) × current (I_GND left out)",
                                 flow.lossMw, "mW", ToSource(k_sbva027Dissipation)});
        steps.push_back(CalcStep{at + ".input_current_ma",
                                 hasGround ? "current + I_GND" : "current (I_GND left out)", flow.inputMa,
                                 "mA", ToSource(k_sbva027InputCurrent)});
        break;
    case RegulatorKind::k_Switching:
        steps.push_back(CalcStep{at + ".regulator_loss_mw", "power × (100 / η − 1)", flow.lossMw, "mW",
                                 ToSource(k_lm26420Efficiency)});
        steps.push_back(CalcStep{at + ".input_current_ma", "(power + loss) / Vfeed", flow.inputMa, "mA",
                                 ToSource(k_lm26420Efficiency)});
        break;
    case RegulatorKind::k_None:
    case RegulatorKind::k_Unspecified:
        steps.push_back(
            CalcStep{at + ".regulator_loss_mw", "0: no regulator", flow.lossMw, "mW", arithmetic});
        steps.push_back(
            CalcStep{at + ".input_current_ma", "current: no regulator", flow.inputMa, "mA", arithmetic});
        break;
    }
}

// The battery's steps: each mode's current and power, then the average and the peak.
void AddBatterySteps(const PowerBudgetResult& result, std::vector<CalcStep>& steps)
{
    const Source arithmetic = Arithmetic(k_powerBudgetVersion);
    for (const PowerBudgetResult::BatteryMode& mode : result.battery) {
        const std::string at = std::format("battery[{}]", mode.mode);
        steps.push_back(CalcStep{at + ".current_ma", "Σ the input currents of the rails it feeds",
                                 mode.currentMa, "mA", arithmetic});
        steps.push_back(CalcStep{at + ".power_mw", "Vbattery × current", mode.powerMw, "mW", arithmetic});
    }
    steps.push_back(CalcStep{"battery_average_ma", "Σ (current × duration) / Σ duration",
                             result.batteryAverageMa, "mA", ToSource(k_swra478Averaging)});
    steps.push_back(
        CalcStep{"battery_peak_ma", "the largest mode's current", result.batteryPeakMa, "mA", arithmetic});
}

// The names of the rails that `has` picks, as "A, B".
template <typename TPredicate> std::string RailsWhere(const Request& request, const TPredicate has)
{
    std::string names;
    for (const Request::Rail& rail : request.rails) {
        if (has(rail)) {
            names += std::format("{}{}", names.empty() ? "" : ", ", rail.name);
        }
    }
    return names;
}

// The warnings; `{}` is the rails (or rails and modes) a warning is about.
constexpr std::string_view k_switcherWarning =
    "{}: a switcher's efficiency changes with its load (TI LM26420's \"Efficiency vs Load\" curves, "
    "§6.6, p. 8–9): read it at each mode's own load. Its \"switching losses remain relatively fixed and "
    "dominate at lower output loads\" (§8.2.1.2.5, p. 23), so a light load, such as a sleep mode, is often "
    "far less efficient; and datasheet efficiency is usually taken at 25 °C, lower when hotter (TI SNVA951, "
    "p. 4).";
constexpr std::string_view k_idleSwitcherWarning =
    "{}: a switcher carrying 0 mA costs nothing here, but it still draws its own current (quiescent, or "
    "shutdown if it is off), which this budget leaves out (BACKLOG B232); the LM26420's Table 3 counts "
    "an I_Q of 8.4 mA, 42 mW, in its losses (p. 25).";
constexpr std::string_view k_batteryVoltageWarning =
    "{}: (practice) battery_voltage_v is one voltage, but a switcher fed by the battery draws more current "
    "as the cell's voltage falls: give the voltage near the end of its life for a careful answer.";
constexpr std::string_view k_noGroundWarning =
    "{}: no ground_current_ma, so the linear regulator's own current is left out; it adds I_GND to the "
    "rail's input in every mode (TI SBVA027 Eq. 1).";
constexpr std::string_view k_groundWarning =
    "{}: ground_current_ma has no worked example in the sources yet (BACKLOG B228): its I_GND term is TI "
    "SBVA027 Eq. 1, not checked against printed numbers.";
constexpr std::string_view k_peaksWarning =
    "Each mode's current is its average: peaks inside a mode (a radio sending) are not here. Work a mode's "
    "average out with average_current (TI SWRA478D §6.3.3), and see battery_life's warnings on pulsed "
    "loads (TI SWRA349).";

// The switching rails and modes that carry 0 mA, as "3V3 in sleep, ...".
std::string IdleSwitchers(const Request& request, const PowerBudgetResult& result)
{
    std::string idle;
    for (const PowerBudgetResult::RailMode& railMode : result.railModes) {
        const std::optional<std::size_t> rail = IndexOf(request.rails, railMode.rail);
        if (rail.has_value() && request.rails.at(*rail).regulator == RegulatorKind::k_Switching &&
            railMode.currentMa == 0.0) {
            idle += std::format("{}{} in {}", idle.empty() ? "" : ", ", railMode.rail, railMode.mode);
        }
    }
    return idle;
}

std::vector<std::string> Warnings(const Request& request, const PowerBudgetResult& result)
{
    std::vector<std::string> warnings;
    const auto isSwitching = [](const Request::Rail& rail) {
        return rail.regulator == RegulatorKind::k_Switching;
    };
    const auto isLinearWithout = [](const Request::Rail& rail) {
        return rail.regulator == RegulatorKind::k_Linear && rail.groundCurrentMa.empty();
    };
    const auto hasGround = [](const Request::Rail& rail) {
        return rail.regulator == RegulatorKind::k_Linear &&
               std::ranges::any_of(rail.groundCurrentMa,
                                   [](const ModeValue& value) { return GivenValue(value.value) > 0.0; });
    };
    if (const std::string rails = RailsWhere(request, isSwitching); !rails.empty()) {
        warnings.push_back(std::format(k_switcherWarning, rails));
    }
    if (const std::string idle = IdleSwitchers(request, result); !idle.empty()) {
        warnings.push_back(std::format(k_idleSwitcherWarning, idle));
    }
    const auto isFromBattery = [](const Request::Rail& rail) {
        return rail.regulator == RegulatorKind::k_Switching && rail.fedBy.empty();
    };
    if (const std::string rails = RailsWhere(request, isFromBattery); !rails.empty()) {
        warnings.push_back(std::format(k_batteryVoltageWarning, rails));
    }
    if (const std::string rails = RailsWhere(request, isLinearWithout); !rails.empty()) {
        warnings.push_back(std::format(k_noGroundWarning, rails));
    }
    if (const std::string rails = RailsWhere(request, hasGround); !rails.empty()) {
        warnings.push_back(std::format(k_groundWarning, rails));
    }
    warnings.emplace_back(k_peaksWarning);
    return warnings;
}

std::vector<Source> MethodSourcesOf(const Request& request)
{
    std::vector<Source> sources{ToSource(k_swra478Averaging)};
    const auto uses = [&request](const RegulatorKind kind) {
        return std::ranges::any_of(request.rails,
                                   [kind](const Request::Rail& rail) { return rail.regulator == kind; });
    };
    if (uses(RegulatorKind::k_Linear)) {
        sources.push_back(ToSource(k_sbva027Dissipation));
    }
    if (uses(RegulatorKind::k_Switching)) {
        sources.push_back(ToSource(k_lm26420Efficiency));
        sources.push_back(ToSource(k_lm26420EfficiencyCurves));
    }
    return sources;
}

// The checks, in the contract's order.
std::optional<Refusal> CheckRequest(const Request& request, const std::vector<InputSlot>& slots)
{
    if (std::optional<Refusal> refusal = CheckSources(slots)) {
        return refusal;
    }
    if (std::optional<Refusal> refusal = CheckLists(request)) {
        return refusal;
    }
    if (std::optional<Refusal> refusal = CheckGiven(slots)) {
        return refusal;
    }
    if (std::optional<Refusal> refusal = CheckRanges(slots)) {
        return refusal;
    }
    for (const auto& check : {&CheckCoverage, &CheckFeedVoltages, &CheckNamesKnown}) {
        if (std::optional<Refusal> refusal = check(request)) {
            return refusal;
        }
    }
    return CheckLoops(request, FeedsOf(request));
}

} // namespace

CalcOutcome<PowerBudgetResult> CalculatePowerBudget(const PowerBudgetRequest& request)
{
    if (std::optional<Refusal> refusal = CheckSize(request)) {
        return std::move(*refusal);
    }
    const std::vector<InputSlot> slots = MakeSlots(request);
    if (std::optional<Refusal> refusal = CheckRequest(request, slots)) {
        return std::move(*refusal);
    }
    RailTree tree{FeedsOf(request), {}};
    tree.leavesFirst = LeavesFirst(tree.feeds);
    const std::size_t modeCount = request.modes.size();
    std::vector<Flow> flows(request.rails.size() * modeCount); // rail by rail, then mode by mode
    std::vector<Flow> inMode;
    Calculation<PowerBudgetResult> calculation;
    PowerBudgetResult& result = calculation.result;
    const double batteryV = GivenValue(request.batteryVoltageV);
    double chargeMaMs = 0.0;
    double cycleMs = 0.0;
    for (std::size_t m = 0; m < modeCount; ++m) {
        const Request::Mode& mode = request.modes.at(m);
        const double batteryMa = FlowsInMode(request, tree, mode.name, inMode);
        for (std::size_t r = 0; r < request.rails.size(); ++r) {
            flows.at(r * modeCount + m) = inMode.at(r);
        }
        result.battery.push_back(PowerBudgetResult::BatteryMode{mode.name, batteryMa, batteryV * batteryMa});
        chargeMaMs += batteryMa * GivenValue(mode.durationMs);
        cycleMs += GivenValue(mode.durationMs);
        result.batteryPeakMa = std::max(result.batteryPeakMa, batteryMa);
    }
    result.batteryAverageMa = chargeMaMs / cycleMs;

    std::vector<CalcStep>& steps = calculation.report.steps;
    for (std::size_t r = 0; r < request.rails.size(); ++r) {
        for (std::size_t m = 0; m < modeCount; ++m) {
            const Flow& flow = flows.at(r * modeCount + m);
            if (!IsFinite(flow)) {
                return RefuseTooLarge(k_name);
            }
            result.railModes.push_back(PowerBudgetResult::RailMode{request.rails.at(r).name,
                                                                   request.modes.at(m).name, flow.outputMa,
                                                                   flow.powerMw, flow.lossMw});
            AddRailSteps(request.rails.at(r), request.modes.at(m).name, flow, steps);
        }
    }
    AddBatterySteps(result, steps);
    if (!std::isfinite(result.batteryAverageMa) || !std::isfinite(cycleMs)) {
        return RefuseTooLarge(k_name);
    }
    calculation.report.methodVersion = k_powerBudgetVersion;
    calculation.report.methodSources = MethodSourcesOf(request);
    calculation.report.inputs = EchoInputs(slots);
    calculation.report.warnings = Warnings(request, result);
    return calculation;
}

} // namespace perfboard::calc
