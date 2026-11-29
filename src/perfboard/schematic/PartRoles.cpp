// The groups and roles of a sheet's parts (PartRoles.hpp). Each step of the group rule follows the spike's
// script (docs/research/schematic-readability-spike/readability.py, `measure`, the third form); the homes and
// roles are T2.7's rules 4 and 5 (PartHomes.cpp).

#include "perfboard/schematic/PartRoles.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/schematic/PartRolesDetail.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic {

namespace {

using roles_detail::PartFacts;
using roles_detail::SheetFacts;

bool IsDigit(const char c) noexcept
{
    return c >= '0' && c <= '9'; // not std::isdigit: that depends on the locale
}

NetKind KindOf(const Net& net, const Design& design)
{
    if (!IsScorePowerNet(net, design)) {
        return net.pins.size() >= 2 ? NetKind::k_Signal : NetKind::k_OnePin;
    }
    const std::string_view base = NetBaseName(net.name);
    if (IsGroundNetName(base)) {
        return NetKind::k_Ground;
    }
    return base.starts_with('-') || base == "VEE" ? NetKind::k_NegativeRail : NetKind::k_PositiveRail;
}

// The facts of every part on the sheet: its pins with their nets, its signal nets and rails.
SheetFacts ReadFacts(const Design& design, const std::string_view sheet)
{
    SheetFacts facts;
    std::map<PinRef, const Net*> netOfPin;
    for (const Net& net : design.nets) {
        for (const PinRef& pin : net.pins) {
            netOfPin.emplace(pin, &net);
        }
    }
    std::map<std::string, NetKind> kinds; // of every net met, worked out once
    for (const Part& part : design.parts) {
        if (part.sheet != sheet) {
            continue;
        }
        PartFacts& one = facts.parts[part.refdes];
        one.part = &part;
        for (const Pin& pin : part.pins) {
            const auto found = netOfPin.find(PinRef{part.refdes, pin.number});
            if (found == netOfPin.end()) {
                one.pins.push_back({PinRef{part.refdes, pin.number}, {}, std::nullopt});
                continue;
            }
            const Net& net = *found->second;
            auto known = kinds.find(net.name);
            if (known == kinds.end()) {
                known = kinds.emplace(net.name, KindOf(net, design)).first;
            }
            const NetKind kind = known->second;
            one.pins.push_back({PinRef{part.refdes, pin.number}, net.name, kind});
            facts.netKinds.emplace(net.name, kind);
            if (kind == NetKind::k_Signal) {
                one.signalNets.insert(net.name);
            } else if (kind == NetKind::k_PositiveRail || kind == NetKind::k_NegativeRail) {
                one.rails.insert(net.name);
            }
        }
        if (part.pins.size() >= 5 || IsConnectorRef(part.refdes)) {
            facts.anchors.push_back(part.refdes);
        } else if (part.pins.size() <= 4) {
            facts.small.push_back(part.refdes);
        }
    }
    std::ranges::sort(facts.anchors, NaturalRefLess);
    std::ranges::sort(facts.small, NaturalRefLess);
    return facts;
}

// FindSheetRoles' precondition (checked in Debug only, so Release never calls it): every net has a name, and
// its pins belong to parts of the design. A net's name is its key here, and "" means "on no net", so two nets
// with an empty name would be taken for one. Neither of the designs it is given can hold one: the planner
// never makes a net with an empty name (Q99's nets have engine names), and KiCad's netlist names every net.
[[maybe_unused]] bool IsNamedAndComplete(const Design& design)
{
    std::set<std::string_view> refs;
    for (const Part& part : design.parts) {
        refs.insert(part.refdes);
    }
    return std::ranges::all_of(design.nets, [&refs](const Net& net) {
        return !net.name.empty() && std::ranges::all_of(net.pins, [&refs](const PinRef& pin) {
            return refs.contains(pin.refdes);
        });
    });
}

std::size_t CountShared(const std::set<std::string>& a, const std::set<std::string>& b)
{
    std::vector<std::string> shared;
    std::ranges::set_intersection(a, b, std::back_inserter(shared));
    return shared.size();
}

// Rules 1 and 2 for one small part (the script's first loop).
void GroupByRule1Or2(const SheetFacts& facts, SmallPart& small)
{
    const PartFacts& own = facts.parts.at(small.refdes);
    std::size_t most = 0;
    for (const std::string& anchor : facts.anchors) {
        const std::size_t shared = CountShared(own.signalNets, facts.parts.at(anchor).signalNets);
        if (shared > most) {
            most = shared;
            small.group.clear();
        }
        if (shared > 0 && shared == most) {
            small.group.push_back(anchor); // a tie stays a set: no tie-break (the third form)
        }
    }
    if (most > 0) {
        small.rule = GroupRule::k_SignalNets;
        return;
    }
    for (const std::string& anchor : facts.anchors) {
        const PartFacts& other = facts.parts.at(anchor);
        if (std::ranges::any_of(other.pins, [&own](const roles_detail::PinFacts& pin) {
                return own.rails.contains(pin.net);
            })) {
            small.group.push_back(anchor);
        }
    }
    small.rule = small.group.empty() ? GroupRule::k_None : GroupRule::k_Rail;
}

// Rule 3, after rules 1 and 2 for every part: the group of the first mate (natural order) that shares a
// signal net and has a group by rule 1 or 2. One level only.
void GroupByRule3(const SheetFacts& facts, std::vector<SmallPart>& small)
{
    std::map<std::string, std::size_t> indexOf;
    for (std::size_t index = 0; index < small.size(); ++index) {
        indexOf.emplace(small[index].refdes, index);
    }
    for (SmallPart& part : small) {
        if (part.rule != GroupRule::k_None) {
            continue;
        }
        const PartFacts& own = facts.parts.at(part.refdes);
        for (const std::string& mate : facts.small) { // natural order
            const SmallPart& other = small[indexOf.at(mate)];
            if (mate == part.refdes || CountShared(own.signalNets, facts.parts.at(mate).signalNets) == 0 ||
                (other.rule != GroupRule::k_SignalNets && other.rule != GroupRule::k_Rail)) {
                continue;
            }
            part.group = other.group;
            part.rule = GroupRule::k_BehindSmall;
            part.mate = mate;
            break;
        }
    }
}

} // namespace

bool NaturalRefLess(const std::string_view a, const std::string_view b) noexcept
{
    std::size_t i = 0;
    std::size_t j = 0;
    bool isDigits = false;
    while (true) {
        const auto runEnd = [isDigits](const std::string_view text, std::size_t at) {
            while (at < text.size() && IsDigit(text[at]) == isDigits) {
                ++at;
            }
            return at;
        };
        const std::size_t iEnd = runEnd(a, i);
        const std::size_t jEnd = runEnd(b, j);
        std::string_view runA = a.substr(i, iEnd - i);
        std::string_view runB = b.substr(j, jEnd - j);
        if (isDigits) {
            runA.remove_prefix(std::min(runA.find_first_not_of('0'), runA.size()));
            runB.remove_prefix(std::min(runB.find_first_not_of('0'), runB.size()));
            if (runA.size() != runB.size()) {
                return runA.size() < runB.size();
            }
        }
        if (runA != runB) {
            return runA < runB;
        }
        if (iEnd == a.size() && jEnd == b.size()) {
            return a < b; // equal by value: by bytes
        }
        if (iEnd == a.size() || jEnd == b.size()) {
            return iEnd == a.size();
        }
        i = iEnd;
        j = jEnd;
        isDigits = !isDigits;
    }
}

bool IsConnectorRef(const std::string_view refdes) noexcept
{
    return refdes.size() >= 2 && (refdes.front() == 'J' || refdes.front() == 'P') &&
           std::all_of(refdes.begin() + 1, refdes.end(), IsDigit);
}

bool IsGroundNetName(const std::string_view name) noexcept
{
    std::string upper(NetBaseName(name));
    for (char& c : upper) {
        c = (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
    }
    return upper.find("GND") != std::string::npos || upper == "VSS" || upper == "EARTH" || upper == "0V";
}

std::string_view ToString(const GroupRule rule) noexcept
{
    switch (rule) {
    case GroupRule::k_None:
        return "none";
    case GroupRule::k_SignalNets:
        return "signal_nets";
    case GroupRule::k_Rail:
        return "rail";
    case GroupRule::k_BehindSmall:
        return "behind_small";
    }
    return "none";
}

std::string_view ToString(const PartRole role) noexcept
{
    switch (role) {
    case PartRole::k_Decoupling:
        return "decoupling";
    case PartRole::k_RailOther:
        return "rail_other";
    case PartRole::k_Tap:
        return "tap";
    case PartRole::k_Series:
        return "series";
    case PartRole::k_Cluster:
        return "cluster";
    case PartRole::k_Loose:
        return "loose";
    }
    return "loose";
}

SheetRoles FindSheetRoles(const Design& design, const std::string_view sheet)
{
    PB_PRECONDITION(IsNamedAndComplete(design),
                    "a net with no name, or a net naming a pin of a part the design does not have");
    const SheetFacts facts = ReadFacts(design, sheet);
    SheetRoles roles;
    for (const auto& [name, kind] : facts.netKinds) {
        roles.nets.push_back({name, kind});
    }
    roles.anchors = facts.anchors;
    for (const std::string& refdes : facts.small) {
        SmallPart& small = roles.small.emplace_back();
        small.refdes = refdes;
        GroupByRule1Or2(facts, small);
    }
    GroupByRule3(facts, roles.small);
    for (SmallPart& small : roles.small) {
        std::ranges::sort(small.group, NaturalRefLess);
    }
    roles_detail::FindHomes(facts, roles.small);
    for (SmallPart& small : roles.small) {
        roles_detail::FindRoleAndPins(facts, small);
    }
    return roles;
}

ScoredGroups ToScoredGroups(const SheetRoles& roles)
{
    ScoredGroups groups;
    groups.anchors = roles.anchors;
    for (const SmallPart& small : roles.small) {
        groups.small.push_back({small.refdes, small.group});
    }
    return groups;
}

} // namespace perfboard::schematic
