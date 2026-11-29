// The op rules for nets: Connect, Disconnect, NameNet, MarkNoConnect (the lead's table in
// docs/plan/milestones/M8b-schematic-engine.md, "M8b-T5: the op rules").

#include "perfboard/schematic/SchematicPlanState.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <format>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::schematic::plan_detail {

namespace {

namespace code = sch_error_code;

constexpr std::size_t k_maxNotePins = 20; // the most pins a note names one by one

// Every pin of the list with its part's name resolved, in the order given, or the first pin's problem.
std::variant<std::vector<ResolvedPin>, SchErrorInfo> ResolvePins(const PlanState& state,
                                                                 const std::vector<PinRef>& pins)
{
    std::vector<ResolvedPin> resolved;
    resolved.reserve(pins.size());
    for (const PinRef& pin : pins) {
        auto one = ResolvePin(state, pin);
        if (auto* error = std::get_if<SchErrorInfo>(&one)) {
            return std::move(*error);
        }
        resolved.push_back(std::get<ResolvedPin>(one));
    }
    return resolved;
}

std::vector<PinRef> RefsOf(const std::vector<ResolvedPin>& pins)
{
    std::vector<PinRef> refs;
    refs.reserve(pins.size());
    for (const ResolvedPin& pin : pins) {
        refs.push_back(pin.ref);
    }
    return refs;
}

// Connect's rules for each pin: not on another net, not marked no-connect.
std::optional<SchErrorInfo> CheckConnectPins(const PlanState& state, const std::vector<ResolvedPin>& pins,
                                             const std::string& netName)
{
    for (const ResolvedPin& pin : pins) {
        const std::string shown = pin.ref.ToText();
        const auto net = state.netOfPin.find(pin.ref);
        if (net != state.netOfPin.end() && net->second != netName) {
            return MakeError(
                code::k_pinOnOtherNet,
                std::format("pin {} is on net {}, not {}", shown, net->second, ShortenText(netName)),
                IsEngineNetName(net->second)
                    ? std::format(
                          "{} is a net with no name: to name it, NameNet from {}; or disconnect the pin "
                          "first (Disconnect)",
                          net->second, net->second)
                    : std::string("disconnect it first (Disconnect), so no op joins two nets by accident"));
        }
        if (state.noConnect.contains(pin.ref)) {
            return MakeError(
                code::k_pinIsNoConnect, std::format("pin {} is marked no-connect", shown),
                "it is meant to stay open: take the mark off first (Disconnect), then connect it");
        }
    }
    return std::nullopt;
}

// The pins as "R1.1, R2.1"; past `maxShown` pins, "and N more".
std::string PinList(const std::vector<PinRef>& pins, const std::size_t maxShown = k_maxNotePins)
{
    std::string list;
    for (std::size_t index = 0; index < pins.size() && index < maxShown; ++index) {
        list += (list.empty() ? "" : ", ") + pins[index].ToText();
    }
    if (pins.size() > maxShown) {
        list += std::format(" and {} more", pins.size() - maxShown);
    }
    return list;
}

// The engine name a new net with no name gets (T2.7b rule 3): "N$" and one more than the highest number an
// engine name of the design has.
std::string NextEngineNetName(const Design& design)
{
    std::uint64_t highest = 0;
    for (const Net& net : design.nets) {
        if (!IsEngineNetName(net.name)) {
            continue;
        }
        const std::string_view digits = std::string_view(net.name).substr(k_engineNetPrefix.size());
        std::uint64_t number = 0;
        const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), number);
        if (error == std::errc() && end == digits.data() + digits.size()) {
            highest = std::max(highest, number);
        }
    }
    return std::format("{}{}", k_engineNetPrefix, highest + 1);
}

// Connect with no name: each pin not marked no-connect and on no named net; the unnamed net some of them are
// on already (empty: none), or PIN_ON_OTHER_NET when they are on two.
std::variant<std::string, SchErrorInfo> UnnamedNetOf(const PlanState& state,
                                                     const std::vector<ResolvedPin>& pins)
{
    std::string joined;
    PinRef joinedBy;
    for (const ResolvedPin& pin : pins) {
        const std::string shown = pin.ref.ToText();
        if (state.noConnect.contains(pin.ref)) {
            return MakeError(
                code::k_pinIsNoConnect, std::format("pin {} is marked no-connect", shown),
                "it is meant to stay open: take the mark off first (Disconnect), then connect it");
        }
        const auto net = state.netOfPin.find(pin.ref);
        if (net == state.netOfPin.end()) {
            continue;
        }
        if (!IsEngineNetName(net->second)) {
            return MakeError(code::k_nameNeeded, std::format("pin {} is on {}", shown, net->second),
                             std::format("connect with that name ({}) to add pins to it", net->second));
        }
        if (!joined.empty() && joined != net->second) {
            return MakeError(
                code::k_pinOnOtherNet,
                std::format("pin {} is on {} and pin {} on {}: two nets with no name", joinedBy.ToText(),
                            joined, shown, net->second),
                "no op joins two nets by accident: disconnect the pins of one first (Disconnect)");
        }
        joined = net->second;
        joinedBy = pin.ref;
    }
    return joined;
}

// The net with no name after the Connect: why it needs a name (NAME_NEEDED), or nothing.
std::optional<SchErrorInfo> CheckUnnamedNet(const PlanState& state, const std::set<PinRef>& after)
{
    if (after.size() < 2) {
        return MakeError(code::k_nameNeeded,
                         std::format("a net with no name needs 2 or more pins; it would hold only {}",
                                     after.empty() ? std::string("none") : after.begin()->ToText()),
                         "one pin alone is connected with a name, or stays open");
    }
    std::set<std::string> sheets;
    for (const PinRef& ref : after) {
        const auto resolved = ResolvePin(state, ref);
        const auto* pin = std::get_if<ResolvedPin>(&resolved);
        if (pin != nullptr && (pin->type == PinType::k_PowerIn || pin->type == PinType::k_PowerOut)) {
            return MakeError(code::k_nameNeeded,
                             std::format("pin {} is a power pin ({})", ref.ToText(), ToString(pin->type)),
                             "a rail is drawn with power symbols, and a power symbol shows a name: connect "
                             "with the rail's name");
        }
        sheets.insert(std::ranges::find(state.design.parts, ref.refdes, &Part::refdes)->sheet);
    }
    if (sheets.size() > 1) {
        return MakeError(
            code::k_nameNeeded,
            std::format("the pins {} are on {} sheets", PinList({after.begin(), after.end()}), sheets.size()),
            "a net that crosses sheets is shown by a label on each sheet, and a label shows a "
            "name: connect with a name");
    }
    return std::nullopt;
}

// Connect with an empty name (Q99, T2.7b rule 4): a new net with no name, or more pins for one.
Planned PlanConnectUnnamed(const Connect& op, PlanState& state)
{
    if (op.pins.empty()) {
        return MakeError(code::k_noPins, "Connect with no name names no pin",
                         R"(name the pins to connect, as "R1" and "2")");
    }
    auto resolved = ResolvePins(state, op.pins);
    if (auto* error = std::get_if<SchErrorInfo>(&resolved)) {
        return std::move(*error);
    }
    const std::vector<ResolvedPin>& pins = std::get<std::vector<ResolvedPin>>(resolved);
    auto joined = UnnamedNetOf(state, pins);
    if (auto* error = std::get_if<SchErrorInfo>(&joined)) {
        return std::move(*error);
    }
    std::string name = std::get<std::string>(std::move(joined));
    std::set<PinRef> after;
    if (const Net* net = name.empty() ? nullptr : FindNetPtr(state, name)) {
        after.insert(net->pins.begin(), net->pins.end());
    }
    for (const ResolvedPin& pin : pins) {
        after.insert(pin.ref);
    }
    if (auto error = CheckUnnamedNet(state, after)) {
        return *std::move(error);
    }
    Accepted accepted{Connect{RefsOf(pins), {}}, {}, {}, {}};
    const bool isNew = name.empty();
    if (isNew) {
        name = NextEngineNetName(state.design);
        state.design.nets.push_back({name, {}});
    }
    Net* net = FindNetPtr(state, name);
    std::vector<PinRef> added;
    for (const ResolvedPin& pin : pins) {
        if (state.netOfPin.emplace(pin.ref, name).second) {
            net->pins.push_back(pin.ref);
            added.push_back(pin.ref);
        }
    }
    if (isNew) {
        accepted.notes.push_back(
            std::format("a net with no name, engine name {}, joins {}", name, PinList(added)));
    } else if (!added.empty()) {
        accepted.notes.push_back(std::format("{} {} the net with no name {}", PinList(added),
                                             added.size() == 1 ? "joins" : "join", name));
    } else {
        accepted.notes.push_back(std::format("the pins are on {} already: nothing changed", name));
    }
    return accepted;
}

} // namespace

Planned PlanConnect(const Connect& op, PlanState& state)
{
    if (op.net.empty()) {
        return PlanConnectUnnamed(op, state);
    }
    if (auto error = CheckNetName(op.net)) {
        return *std::move(error);
    }
    if (op.pins.empty()) {
        return MakeError(code::k_noPins, std::format("Connect to {} names no pin", op.net),
                         R"(name the pins to connect, as "R1" and "2")");
    }
    auto resolved = ResolvePins(state, op.pins);
    if (auto* error = std::get_if<SchErrorInfo>(&resolved)) {
        return std::move(*error);
    }
    const std::vector<ResolvedPin>& pins = std::get<std::vector<ResolvedPin>>(resolved);
    if (auto error = CheckConnectPins(state, pins, op.net)) {
        return *std::move(error);
    }
    Accepted accepted{Connect{RefsOf(pins), op.net}, {}, {}, {}};
    Net* net = FindNetPtr(state, op.net);
    if (net == nullptr) {
        state.design.nets.push_back({op.net, {}});
        net = &state.design.nets.back();
    }
    std::set<PinRef> noted;
    for (const ResolvedPin& pin : pins) {
        if (state.netOfPin.emplace(pin.ref, op.net).second) {
            net->pins.push_back(pin.ref);
        } else if (noted.insert(pin.ref).second) {
            accepted.notes.push_back(
                std::format("pin {} is on {} already: nothing changed for it", pin.ref.ToText(), op.net));
        }
    }
    return accepted;
}

Planned PlanDisconnect(const Disconnect& op, PlanState& state)
{
    auto resolved = ResolvePins(state, op.pins);
    if (auto* error = std::get_if<SchErrorInfo>(&resolved)) {
        return std::move(*error);
    }
    const std::vector<ResolvedPin>& pins = std::get<std::vector<ResolvedPin>>(resolved);
    Accepted accepted{Disconnect{RefsOf(pins)}, {}, {}, {}};
    if (pins.empty()) {
        accepted.notes.emplace_back("no pin given: nothing changed");
    }
    std::set<PinRef> seen;      // a pin named twice: the second mention is skipped (one note per pin)
    std::set<std::string> left; // the nets with no name pins left: checked after every pin is off
    for (const ResolvedPin& pin : pins) {
        if (!seen.insert(pin.ref).second) {
            continue;
        }
        const std::string net = RemovePinFromNet(state, pin.ref);
        if (IsEngineNetName(net)) {
            left.insert(net);
            continue;
        }
        if (net.empty() &&
            state.noConnect.erase(pin.ref) > 0) { // the lead, 2026-11-19: Disconnect takes it off
            accepted.notes.push_back(std::format("pin {}: no-connect mark removed", pin.ref.ToText()));
        } else if (net.empty()) {
            accepted.notes.push_back(
                std::format("pin {} is on no net: nothing changed for it", pin.ref.ToText()));
        } else if (FindNetPtr(state, net) == nullptr) {
            accepted.notes.push_back(std::format("net {} has no pin left and is gone", net));
        }
    }
    for (const std::string& net : left) {
        if (auto note = DropShortUnnamedNet(state, net)) {
            accepted.notes.push_back(*std::move(note));
        }
    }
    return accepted;
}

Planned PlanNameNet(const NameNet& op, PlanState& state)
{
    Net* net = FindNetPtr(state, op.oldName);
    if (net == nullptr) {
        return MakeError(code::k_unknownNet, std::format("no net {}", ShortenText(op.oldName)),
                         "list the design's nets to find the right name");
    }
    if (auto error = CheckNetName(op.newName)) {
        return *std::move(error);
    }
    Accepted accepted{op, {}, {}, {}};
    if (op.newName == op.oldName) {
        accepted.notes.push_back(std::format("net {} has that name already: nothing changed", op.oldName));
        return accepted;
    }
    if (FindNetPtr(state, op.newName) != nullptr) {
        return MakeError(code::k_nameTaken, std::format("a net is named {} already", op.newName),
                         "renaming never joins two nets: to join them, move the pins one by one with "
                         "Disconnect and Connect");
    }
    if (IsEngineNetName(op.oldName)) {
        // A number can come back after its net is gone (T2.7b rule 3): the note names the pins, so the
        // journal shows which net got the name.
        std::vector<PinRef> pins = net->pins;
        std::ranges::sort(pins);
        accepted.notes.push_back(
            std::format("net {} ({}), a net with no name, is now {}", op.oldName, PinList(pins), op.newName));
    }
    net->name = op.newName;
    for (const PinRef& pin : net->pins) {
        state.netOfPin[pin] = op.newName;
    }
    return accepted;
}

Planned PlanMarkNoConnect(const MarkNoConnect& op, PlanState& state)
{
    auto resolved = ResolvePin(state, op.pin);
    if (auto* error = std::get_if<SchErrorInfo>(&resolved)) {
        return std::move(*error);
    }
    const ResolvedPin& pin = std::get<ResolvedPin>(resolved);
    const std::string shown = pin.ref.ToText();
    if (const auto net = state.netOfPin.find(pin.ref); net != state.netOfPin.end()) {
        return MakeError(code::k_pinOnNet, std::format("pin {} is on net {}", shown, net->second),
                         "disconnect it first if it is meant to stay open");
    }
    if (pin.type == PinType::k_PowerIn) {
        return MakeError(code::k_noConnectOnPowerPin, std::format("pin {} is a power input", shown),
                         "a chip's supply pin is never left open: connect it to its rail");
    }
    Accepted accepted{MarkNoConnect{pin.ref}, {}, {}, {}};
    if (!state.noConnect.insert(pin.ref).second) {
        accepted.notes.push_back(std::format("pin {} is marked no-connect already: nothing changed", shown));
    }
    return accepted;
}

} // namespace perfboard::schematic::plan_detail
