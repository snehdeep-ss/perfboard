#include "perfboard/schematic/PowerNets.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <map>
#include <optional>

namespace perfboard::schematic {

namespace {

constexpr std::array<std::string_view, 11> k_powerNames = {"GND", "GNDA", "GNDD", "GNDPWR", "Earth", "VCC",
                                                           "VDD", "VEE",  "VSS",  "VBUS",   "VBAT"};

constexpr std::array<std::string_view, 3> k_feedPrefixes = {"J", "P", "BT"};

bool IsDigit(const char c) noexcept
{
    return c >= '0' && c <= '9';
}

bool IsLetter(const char c) noexcept
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

// Sign, one or more digits, "V", digits (none or more): "+3V3", "+5V", "-12V".
bool IsVoltageName(const std::string_view name) noexcept
{
    if (name.size() < 3 || (name.front() != '+' && name.front() != '-')) {
        return false;
    }
    const std::size_t v = name.find('V');
    if (v == std::string_view::npos || v < 2) {
        return false;
    }
    const std::string_view before = name.substr(1, v - 1);
    const std::string_view after = name.substr(v + 1);
    return std::ranges::all_of(before, IsDigit) && std::ranges::all_of(after, IsDigit);
}

// The pin's type, or nullopt when its part or pin is missing.
std::optional<PinType> TypeOf(const std::map<std::string, const Part*>& parts, const PinRef& ref)
{
    const auto part = parts.find(ref.refdes);
    if (part == parts.end()) {
        return std::nullopt;
    }
    const auto pin = std::ranges::find(part->second->pins, ref.pin, &Pin::number);
    if (pin == part->second->pins.end()) {
        return std::nullopt;
    }
    return pin->type;
}

std::string PinList(const std::vector<PinRef>& pins)
{
    std::string list;
    for (const PinRef& pin : pins) {
        list += (list.empty() ? "" : ", ") + pin.ToText();
    }
    return list;
}

// The net as a PowerNet, or nullopt when it is not a power net.
std::optional<PowerNet> Classify(const Net& net, const std::map<std::string, const Part*>& parts)
{
    std::vector<PinRef> pins = net.pins;
    std::ranges::sort(pins);
    std::optional<PinRef> firstPowerPin;
    std::string firstPowerType;
    bool hasPowerOut = false;
    std::vector<PinRef> feedPins;
    for (const PinRef& pin : pins) {
        const std::optional<PinType> type = TypeOf(parts, pin);
        if (!type) {
            continue;
        }
        if ((*type == PinType::k_PowerIn || *type == PinType::k_PowerOut) && !firstPowerPin) {
            firstPowerPin = pin;
            firstPowerType = std::string(ToString(*type));
        }
        hasPowerOut = hasPowerOut || *type == PinType::k_PowerOut;
        if (std::ranges::find(k_feedPrefixes, RefdesPrefixOf(pin.refdes)) != k_feedPrefixes.end()) {
            feedPins.push_back(pin);
        }
    }
    PowerNet power;
    power.name = net.name;
    if (firstPowerPin) {
        power.reason = "pin " + firstPowerPin->ToText() + " is " + firstPowerType;
    } else if (IsPowerNetName(net.name)) {
        power.reason = "its name is on the power list";
    } else {
        return std::nullopt;
    }
    if (!hasPowerOut && !feedPins.empty()) {
        power.needsPwrFlag = true;
        power.flagReason = "no power_out pin; fed through " + PinList(feedPins);
        power.feedPins = std::move(feedPins);
    }
    return power;
}

} // namespace

bool IsPowerNetName(const std::string_view name) noexcept
{
    return std::ranges::find(k_powerNames, name) != k_powerNames.end() || IsVoltageName(name);
}

std::string_view RefdesPrefixOf(const std::string_view refdes) noexcept
{
    std::size_t end = 0;
    while (end < refdes.size() && IsLetter(refdes[end])) {
        ++end;
    }
    return refdes.substr(0, end);
}

std::vector<PowerNet> FindPowerNets(const Design& design)
{
    std::map<std::string, const Part*> parts;
    for (const Part& part : design.parts) {
        parts.emplace(part.refdes, &part);
    }
    std::vector<PowerNet> powerNets;
    for (const Net& net : design.nets) {
        if (std::optional<PowerNet> power = Classify(net, parts)) {
            powerNets.push_back(*std::move(power));
        }
    }
    std::ranges::sort(powerNets, {}, &PowerNet::name); // names are unique in a valid design
    return powerNets;
}

} // namespace perfboard::schematic
