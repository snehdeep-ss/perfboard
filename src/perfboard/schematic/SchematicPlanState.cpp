#include "perfboard/schematic/SchematicPlanState.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace perfboard::schematic::plan_detail {

namespace code = sch_error_code;

PlanState MakeState(const Design& design)
{
    PlanState state;
    state.design = design;
    for (const Net& net : state.design.nets) {
        for (const PinRef& pin : net.pins) {
            state.netOfPin.emplace(pin, net.name);
        }
    }
    state.noConnect.insert(state.design.noConnectPins.begin(), state.design.noConnectPins.end());
    return state;
}

SchErrorInfo MakeError(const std::string_view code, std::string message, std::string hint)
{
    return {std::string(code), std::move(message), std::move(hint)};
}

std::string ShortenText(const std::string_view text, const std::size_t maxBytes)
{
    if (text.size() <= maxBytes) {
        return std::string(text);
    }
    std::size_t end = maxBytes;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) { // a continuation byte
        --end;
    }
    return std::string(text.substr(0, end)) + "...";
}

bool HasControlCharacter(const std::string_view text) noexcept
{
    return std::ranges::any_of(text, [](const char c) {
        const auto byte = static_cast<unsigned char>(c);
        return byte < 0x20U || byte == 0x7FU;
    });
}

std::variant<std::size_t, SchErrorInfo> ResolvePart(const PlanState& state, const std::string& name)
{
    const std::string shown = ShortenText(name);
    std::string reference = name;
    if (name.starts_with('@')) {
        const std::string opId = name.substr(1);
        if (const auto removed = state.removedBy.find(opId); removed != state.removedBy.end()) {
            return MakeError(code::k_unknownRef,
                             std::format("the part op {} added was removed by op {}", ShortenText(opId),
                                         ShortenText(removed->second)),
                             "a removed part has no name any more: add a new one if it is needed");
        }
        const auto added = state.referenceOfOp.find(opId);
        if (added == state.referenceOfOp.end()) {
            const bool wasRefused = state.refusedAddOps.contains(opId);
            return MakeError(
                code::k_unknownRef,
                wasRefused
                    ? std::format("{} names the part of op {}, which was refused", shown, ShortenText(opId))
                    : std::format("no earlier AddSymbol op has op_id {}", ShortenText(opId)),
                wasRefused ? "fix that op first; this one is checked again with it"
                           : R"("@<op_id>" names a part an earlier AddSymbol op of this transaction )"
                             "added; name other parts by their reference");
        }
        reference = added->second;
    }
    const auto part = std::ranges::find(state.design.parts, reference, &Part::refdes);
    if (part == state.design.parts.end()) {
        return MakeError(code::k_unknownRef, std::format("no part {}", shown),
                         "list the design's parts to find the right reference");
    }
    return static_cast<std::size_t>(part - state.design.parts.begin());
}

std::variant<ResolvedPin, SchErrorInfo> ResolvePin(const PlanState& state, const PinRef& pin)
{
    auto part = ResolvePart(state, pin.refdes);
    if (auto* error = std::get_if<SchErrorInfo>(&part)) {
        return std::move(*error);
    }
    const Part& found = state.design.parts[std::get<std::size_t>(part)];
    const auto number = std::ranges::find(found.pins, pin.pin, &Pin::number);
    if (number == found.pins.end()) {
        return MakeError(code::k_unknownPin,
                         std::format("part {} has no pin {}", found.refdes, ShortenText(pin.pin)),
                         "name the pin by its number, as the symbol numbers it");
    }
    return ResolvedPin{{found.refdes, pin.pin}, number->type};
}

std::optional<SchErrorInfo> CheckNetName(const std::string_view name)
{
    const std::string shown = ShortenText(name);
    if (name.empty() || name.size() > k_maxSchNameBytes || HasControlCharacter(name)) {
        return MakeError(code::k_badName,
                         std::format(R"(the net name "{}" is empty, longer than {} bytes or has a control )"
                                     "character",
                                     shown, k_maxSchNameBytes),
                         R"(use a short plain name such as "SDA" or "+3V3")");
    }
    if (name.find("${") != std::string_view::npos) {
        return MakeError(
            code::k_badName,
            std::format(R"(the net name "{}" holds "${{": KiCad would read it as a text variable)", shown),
            R"(use a plain name without "${")");
    }
    if (name.find_first_of("[]{}") != std::string_view::npos) {
        return MakeError(code::k_busNotSupported, std::format(R"(the net name "{}" is a bus form)", shown),
                         "buses are not supported yet (B503): connect each line as a net of its own");
    }
    if (name.starts_with("Net-(") || name.starts_with("unconnected-(") || name.starts_with('/')) {
        return MakeError(code::k_reservedNetName,
                         std::format(R"(the net name "{}" is a form KiCad gives nets itself)", shown),
                         R"(names starting "Net-(", "unconnected-(" or "/" are KiCad's: choose another; )"
                         "to join such a net, rename it first with NameNet");
    }
    if (name.find('/') != std::string_view::npos) {
        // KiCad writes a '/' inside a net's name as "{slash}" in its netlist, so the proof would see another
        // name (BACKLOG B532). A leading '/' is refused above as KiCad's own form.
        return MakeError(code::k_badName, std::format(R"(the net name "{}" holds "/")", shown),
                         R"(KiCad writes "/" in a net name as "{slash}": use "_" or "-" instead)");
    }
    if (IsEngineNetName(name)) {
        return MakeError(
            code::k_reservedNetName,
            std::format(R"(the net name "{}" is a form the engine gives unnamed nets itself)", shown),
            R"(names starting "N$" are the engine's own for nets with no name: choose another, or connect )"
            "with an empty name to make a net with no name");
    }
    return std::nullopt;
}

Net* FindNetPtr(PlanState& state, const std::string_view name) noexcept
{
    const auto net = std::ranges::find(state.design.nets, name, &Net::name);
    return net == state.design.nets.end() ? nullptr : &*net;
}

std::string RemovePinFromNet(PlanState& state, const PinRef& pin)
{
    const auto entry = state.netOfPin.find(pin);
    if (entry == state.netOfPin.end()) {
        return {};
    }
    std::string name = entry->second;
    state.netOfPin.erase(entry);
    Net* net = FindNetPtr(state, name);
    if (net != nullptr) {
        std::erase(net->pins, pin);
        if (net->pins.empty()) {
            std::erase_if(state.design.nets, [&name](const Net& each) { return each.name == name; });
        }
    }
    return name;
}

std::optional<std::string> DropShortUnnamedNet(PlanState& state, const std::string& name)
{
    if (!IsEngineNetName(name)) {
        return std::nullopt;
    }
    Net* net = FindNetPtr(state, name);
    if (net == nullptr) {
        return std::format("net {} (no name) has no pin left and is gone", name);
    }
    if (net->pins.size() >= 2) {
        return std::nullopt;
    }
    const PinRef last = net->pins.front();
    RemovePinFromNet(state, last);
    return std::format(
        "net {} (no name) has 1 pin left, {}: a net with no name needs 2, so it is gone and {} "
        "is on no net",
        name, last.ToText(), last.ToText());
}

} // namespace perfboard::schematic::plan_detail
