#include "perfboard/schematic/NetlistCompare.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <iterator>
#include <map>
#include <string>
#include <tuple>
#include <utility>

namespace perfboard::schematic {

namespace {

// Each pin's net, by its index in the netlist.
using NetOfPin = std::map<PinRef, std::size_t>;

NetOfPin IndexPins(const Netlist& netlist)
{
    NetOfPin index;
    for (std::size_t net = 0; net < netlist.nets.size(); ++net) {
        for (const PinRef& pin : netlist.nets[net].pins) {
            index.emplace(pin, net);
        }
    }
    return index;
}

// `pins` (sorted) grouped by the net of `other` each sits in, in the order of each group's first pin. Pins
// that are in no net of `other` are left out.
std::vector<NetPart> GroupByNet(const std::vector<PinRef>& pins, const NetOfPin& index, const Netlist& other)
{
    std::map<std::size_t, NetPart> groups;
    for (const PinRef& pin : pins) {
        const auto found = index.find(pin);
        if (found != index.end()) {
            NetPart& group = groups[found->second];
            group.name = other.nets[found->second].name;
            group.otherNames = other.nets[found->second].otherNames;
            group.pins.push_back(pin);
        }
    }
    std::vector<NetPart> parts;
    parts.reserve(groups.size());
    for (auto& [net, group] : groups) {
        parts.push_back(std::move(group));
    }
    std::ranges::sort(parts,
                      [](const NetPart& a, const NetPart& b) { return a.pins.front() < b.pins.front(); });
    return parts;
}

std::vector<PinRef> PinsNotIn(const std::vector<PinRef>& pins, const NetOfPin& index)
{
    std::vector<PinRef> missing;
    std::ranges::copy_if(pins, std::back_inserter(missing),
                         [&](const PinRef& pin) { return !index.contains(pin); });
    return missing;
}

std::vector<PinRef> AllPins(const std::vector<NetPart>& parts)
{
    std::vector<PinRef> pins;
    for (const NetPart& part : parts) {
        pins.insert(pins.end(), part.pins.begin(), part.pins.end());
    }
    std::ranges::sort(pins);
    return pins;
}

// The findings of one intended net: its missing pins, its split, its name.
void CompareIntendedNet(const NetlistNet& net, const NetOfPin& drawnIndex, const Netlist& drawn,
                        const LocalNetNames& localNames, std::vector<NetlistFinding>& findings)
{
    std::vector<PinRef> missing = PinsNotIn(net.pins, drawnIndex);
    if (!missing.empty()) {
        findings.push_back(
            {NetlistFindingKind::k_MissingPin, {{net.name, missing, net.otherNames}}, {}, missing});
    }
    std::vector<NetPart> drawnParts = GroupByNet(net.pins, drawnIndex, drawn);
    if (drawnParts.size() >= 2) {
        std::vector<PinRef> present = AllPins(drawnParts);
        findings.push_back({NetlistFindingKind::k_SplitNet,
                            {{net.name, present, net.otherNames}},
                            std::move(drawnParts),
                            present});
        return;
    }
    if (drawnParts.size() == 1 && missing.empty() && !net.name.empty()) {
        // A drawn net with other names too was joined from several: its name is not simply this one.
        const NetlistNet& drawnNet = drawn.nets[drawnIndex.at(net.pins.front())];
        // Q97 a: a net drawn with local labels has KiCad's sheet name before its own; that one name is
        // accepted for it, and for no other net.
        const auto local = localNames.find(net.name);
        const bool isNameRight =
            drawnNet.name == net.name || (local != localNames.end() && drawnNet.name == local->second);
        if (drawnNet.pins == net.pins && (!isNameRight || !drawnNet.otherNames.empty())) {
            findings.push_back({NetlistFindingKind::k_NetNameDiffers,
                                {{net.name, net.pins, net.otherNames}},
                                {{drawnNet.name, net.pins, drawnNet.otherNames}},
                                net.pins});
        }
    }
}

// The findings of one drawn net: its extra pins, its short.
void CompareDrawnNet(const NetlistNet& net, const NetOfPin& intendedIndex, const Netlist& intended,
                     std::vector<NetlistFinding>& findings)
{
    std::vector<PinRef> extra = PinsNotIn(net.pins, intendedIndex);
    if (!extra.empty()) {
        findings.push_back({NetlistFindingKind::k_ExtraPin, {}, {{net.name, extra, net.otherNames}}, extra});
    }
    std::vector<NetPart> intendedParts = GroupByNet(net.pins, intendedIndex, intended);
    if (intendedParts.size() >= 2) {
        std::vector<PinRef> present = AllPins(intendedParts);
        findings.push_back({NetlistFindingKind::k_Short,
                            std::move(intendedParts),
                            {{net.name, present, net.otherNames}},
                            present});
    }
}

// A pin marked no-connect on one side only. The side that marks it holds the pin with its net there.
void CompareNoConnects(const Netlist& intended, const NetOfPin& intendedIndex, const Netlist& drawn,
                       const NetOfPin& drawnIndex, std::vector<NetlistFinding>& findings)
{
    const auto markedOnOneSide = [](const Netlist& marking, const Netlist& other) {
        std::vector<PinRef> only;
        std::ranges::set_difference(marking.noConnectPins, other.noConnectPins, std::back_inserter(only));
        return only;
    };
    const auto partOf = [](const PinRef& pin, const NetOfPin& index, const Netlist& netlist) {
        const auto found = index.find(pin);
        return found == index.end()
                   ? NetPart{{}, {pin}}
                   : NetPart{netlist.nets[found->second].name, {pin}, netlist.nets[found->second].otherNames};
    };
    for (const PinRef& pin : markedOnOneSide(intended, drawn)) {
        findings.push_back(
            {NetlistFindingKind::k_NoConnectDiffers, {partOf(pin, intendedIndex, intended)}, {}, {pin}});
    }
    for (const PinRef& pin : markedOnOneSide(drawn, intended)) {
        findings.push_back(
            {NetlistFindingKind::k_NoConnectDiffers, {}, {partOf(pin, drawnIndex, drawn)}, {pin}});
    }
}

std::string NetName(const std::string& name)
{
    return name.empty() ? std::string("unnamed") : name;
}

// A net's name with the other names of the nets joined into it: "GND (also VCC)".
std::string NetName(const NetPart& part)
{
    std::string others;
    for (const std::string& other : part.otherNames) {
        others += (others.empty() ? "" : ", ") + other;
    }
    return others.empty() ? NetName(part.name) : std::format("{} (also {})", NetName(part.name), others);
}

std::string PinList(const std::vector<PinRef>& pins)
{
    std::string list;
    for (const PinRef& pin : pins) {
        list += (list.empty() ? "" : ", ") + pin.ToText();
    }
    return list;
}

// "GND (C1.2, U1.4), Net-(C1-Pad2) (C2.2)"
std::string PartList(const std::vector<NetPart>& parts)
{
    std::string list;
    for (const NetPart& part : parts) {
        list += (list.empty() ? "" : ", ") + std::format("{} ({})", NetName(part), PinList(part.pins));
    }
    return list;
}

std::string CountWord(const std::size_t count)
{
    switch (count) {
    case 2:
        return "two";
    case 3:
        return "three";
    case 4:
        return "four";
    default:
        return std::to_string(count);
    }
}

std::string Pins(const std::vector<PinRef>& pins)
{
    return std::format("{} {} {}", pins.size() == 1 ? "pin" : "pins", PinList(pins),
                       pins.size() == 1 ? "is" : "are");
}

} // namespace

std::string_view ToString(const NetlistFindingKind kind) noexcept
{
    switch (kind) {
    case NetlistFindingKind::k_MissingPin:
        return "missing_pin";
    case NetlistFindingKind::k_ExtraPin:
        return "extra_pin";
    case NetlistFindingKind::k_SplitNet:
        return "split_net";
    case NetlistFindingKind::k_Short:
        return "short";
    case NetlistFindingKind::k_NetNameDiffers:
        return "net_name_differs";
    case NetlistFindingKind::k_NoConnectDiffers:
        return "no_connect_differs";
    }
    return "unknown";
}

std::string NetlistFinding::ToText() const
{
    switch (kind) {
    case NetlistFindingKind::k_MissingPin:
        return std::format("net {}: {} missing from the drawing", NetName(intended.front()), Pins(pins));
    case NetlistFindingKind::k_ExtraPin:
        return std::format("drawn net {}: {} in the drawing but in no net of the design",
                           NetName(drawn.front()), Pins(pins));
    case NetlistFindingKind::k_SplitNet:
        return std::format("net {} is split in {} in the drawing: {}", NetName(intended.front()),
                           CountWord(drawn.size()), PartList(drawn));
    case NetlistFindingKind::k_Short:
        return std::format("drawn net {} shorts {} nets of the design together: {}", NetName(drawn.front()),
                           CountWord(intended.size()), PartList(intended));
    case NetlistFindingKind::k_NetNameDiffers:
        return std::format("net {} is drawn with the name {} ({})", NetName(intended.front()),
                           NetName(drawn.front()), PinList(pins));
    case NetlistFindingKind::k_NoConnectDiffers:
        return intended.empty()
                   ? std::format("pin {} is marked no-connect in the drawing but not in the design",
                                 PinList(pins))
                   : std::format("pin {} is marked no-connect in the design but not in the drawing",
                                 PinList(pins));
    }
    return "unknown finding";
}

std::string NetlistDiff::ToText() const
{
    std::string text;
    for (const NetlistFinding& finding : findings) {
        text += finding.ToText() + "\n";
    }
    return text;
}

NetlistDiff CompareNetlists(const Netlist& intended, const Netlist& drawn, const LocalNetNames& localNames)
{
    const NetOfPin intendedIndex = IndexPins(intended);
    const NetOfPin drawnIndex = IndexPins(drawn);
    NetlistDiff diff;
    for (const NetlistNet& net : intended.nets) {
        CompareIntendedNet(net, drawnIndex, drawn, localNames, diff.findings);
    }
    for (const NetlistNet& net : drawn.nets) {
        CompareDrawnNet(net, intendedIndex, intended, diff.findings);
    }
    CompareNoConnects(intended, intendedIndex, drawn, drawnIndex, diff.findings);
    std::ranges::sort(diff.findings, [](const NetlistFinding& a, const NetlistFinding& b) {
        return std::tie(a.kind, a.pins.front(), a) < std::tie(b.kind, b.pins.front(), b);
    });
    return diff;
}

} // namespace perfboard::schematic
