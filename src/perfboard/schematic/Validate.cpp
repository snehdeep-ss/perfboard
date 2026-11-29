#include "perfboard/schematic/Validate.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <map>
#include <set>

namespace perfboard::schematic {

namespace {

using Problems = std::vector<DesignProblem>;

// How many times each name is used, in name order.
std::map<std::string, std::size_t> CountNames(const std::vector<std::string>& names)
{
    std::map<std::string, std::size_t> counts;
    for (const std::string& name : names) {
        ++counts[name];
    }
    return counts;
}

void CheckParts(const Design& design, Problems& problems)
{
    std::vector<std::string> refdes;
    refdes.reserve(design.parts.size());
    for (const Part& part : design.parts) {
        refdes.push_back(part.refdes);
        std::vector<std::string> numbers;
        numbers.reserve(part.pins.size());
        for (const Pin& pin : part.pins) {
            numbers.push_back(pin.number);
        }
        for (const auto& [number, count] : CountNames(numbers)) {
            if (count > 1) {
                problems.push_back(
                    {DesignProblemCode::k_DuplicatePinNumber,
                     std::format("part {} has {} pins numbered {}", part.refdes, count, number)});
            }
        }
    }
    for (const auto& [name, count] : CountNames(refdes)) {
        if (count > 1) {
            problems.push_back({DesignProblemCode::k_DuplicateRefdes,
                                std::format("refdes {} is used by {} parts", name, count)});
        }
    }
}

// A pin a net or a no-connect mark names must exist: its part, then its pin on that part. `where` says who
// names it ("net GND", "the no-connect mark").
void CheckPinExists(const Design& design, const PinRef& pin, const std::string& where, Problems& problems)
{
    const auto part = std::ranges::find(design.parts, pin.refdes, &Part::refdes);
    if (part == design.parts.end()) {
        problems.push_back(
            {DesignProblemCode::k_UnknownPart,
             std::format("{} names pin {}, but there is no part {}", where, pin.ToText(), pin.refdes)});
        return;
    }
    if (std::ranges::find(part->pins, pin.pin, &Pin::number) == part->pins.end()) {
        problems.push_back(
            {DesignProblemCode::k_UnknownPin, std::format("{} names pin {}, but part {} has no pin {}", where,
                                                          pin.ToText(), pin.refdes, pin.pin)});
    }
}

std::string NetLabel(const std::string& name)
{
    return name.empty() ? std::string("(no name)") : name;
}

std::string PinList(const std::set<PinRef>& pins)
{
    std::string list;
    for (const PinRef& pin : pins) {
        list += (list.empty() ? "" : ", ") + pin.ToText();
    }
    return list;
}

void CheckNetNames(const Design& design, Problems& problems)
{
    std::vector<std::string> names;
    for (const Net& net : design.nets) {
        names.push_back(net.name);
        if (net.name.empty()) {
            const std::set<PinRef> pins(net.pins.begin(), net.pins.end());
            problems.push_back(
                {DesignProblemCode::k_EmptyNetName,
                 std::format("a net has no name; it joins {}", pins.empty() ? "no pin" : PinList(pins))});
        }
        if (net.pins.empty()) {
            problems.push_back(
                {DesignProblemCode::k_EmptyNet, std::format("net {} has no pin", NetLabel(net.name))});
        }
    }
    for (const auto& [name, count] : CountNames(names)) {
        if (count > 1 && !name.empty()) {
            problems.push_back({DesignProblemCode::k_DuplicateNetName,
                                std::format("net name {} is used by {} nets", name, count)});
        }
    }
}

void CheckNetPins(const Design& design, Problems& problems)
{
    // The nets of each pin, one entry per net (a pin twice in one net counts once).
    std::map<PinRef, std::vector<std::string>> netsOfPin;
    for (const Net& net : design.nets) {
        const std::string where = net.name.empty() ? std::string("a net with no name") : "net " + net.name;
        for (const PinRef& pin : std::set<PinRef>(net.pins.begin(), net.pins.end())) {
            CheckPinExists(design, pin, where, problems);
            netsOfPin[pin].push_back(NetLabel(net.name));
        }
    }
    for (auto& [pin, nets] : netsOfPin) {
        if (nets.size() > 1) {
            std::ranges::sort(nets);
            std::string list;
            for (const std::string& name : nets) {
                list += (list.empty() ? "" : ", ") + name;
            }
            problems.push_back({DesignProblemCode::k_PinOnTwoNets,
                                std::format("pin {} is on {} nets: {}", pin.ToText(), nets.size(), list)});
        }
    }
    for (const PinRef& pin : std::set<PinRef>(design.noConnectPins.begin(), design.noConnectPins.end())) {
        CheckPinExists(design, pin, "the no-connect mark", problems);
        const auto nets = netsOfPin.find(pin);
        if (nets != netsOfPin.end()) {
            problems.push_back({DesignProblemCode::k_NoConnectOnNet,
                                std::format("pin {} is marked no-connect but is on net {}", pin.ToText(),
                                            nets->second.front())});
        }
    }
}

void CheckSheets(const Design& design, Problems& problems)
{
    std::vector<std::string> names;
    for (const Sheet& sheet : design.sheets) {
        names.push_back(sheet.name);
        if (!sheet.parent.empty() &&
            std::ranges::find(design.sheets, sheet.parent, &Sheet::name) == design.sheets.end()) {
            problems.push_back(
                {DesignProblemCode::k_UnknownParentSheet,
                 std::format("sheet {} has parent {}, which does not exist", sheet.name, sheet.parent)});
        }
    }
    for (const auto& [name, count] : CountNames(names)) {
        if (count > 1) {
            problems.push_back({DesignProblemCode::k_DuplicateSheetName,
                                std::format("sheet name {} is used by {} sheets", name, count)});
        }
    }
    for (const Part& part : design.parts) {
        if (!part.sheet.empty() &&
            std::ranges::find(design.sheets, part.sheet, &Sheet::name) == design.sheets.end()) {
            problems.push_back(
                {DesignProblemCode::k_UnknownSheet,
                 std::format("part {} is on sheet {}, which does not exist", part.refdes, part.sheet)});
        }
    }
}

} // namespace

std::string_view ToString(const DesignProblemCode code) noexcept
{
    switch (code) {
    case DesignProblemCode::k_DuplicateRefdes:
        return "duplicate_refdes";
    case DesignProblemCode::k_UnknownPart:
        return "unknown_part";
    case DesignProblemCode::k_UnknownPin:
        return "unknown_pin";
    case DesignProblemCode::k_PinOnTwoNets:
        return "pin_on_two_nets";
    case DesignProblemCode::k_NoConnectOnNet:
        return "no_connect_on_net";
    case DesignProblemCode::k_UnknownSheet:
        return "unknown_sheet";
    case DesignProblemCode::k_EmptyNetName:
        return "empty_net_name";
    case DesignProblemCode::k_DuplicateNetName:
        return "duplicate_net_name";
    case DesignProblemCode::k_DuplicatePinNumber:
        return "duplicate_pin_number";
    case DesignProblemCode::k_EmptyNet:
        return "empty_net";
    case DesignProblemCode::k_DuplicateSheetName:
        return "duplicate_sheet_name";
    case DesignProblemCode::k_UnknownParentSheet:
        return "unknown_parent_sheet";
    }
    return "unknown";
}

std::vector<DesignProblem> Validate(const Design& design)
{
    Problems problems;
    CheckParts(design, problems);
    CheckNetNames(design, problems);
    CheckNetPins(design, problems);
    CheckSheets(design, problems);
    std::ranges::sort(problems);
    problems.erase(std::ranges::unique(problems).begin(), problems.end());
    return problems;
}

} // namespace perfboard::schematic
