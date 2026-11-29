#include "perfboard/schematic/Netlist.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <map>
#include <numeric>
#include <set>
#include <utility>

namespace perfboard::schematic {

namespace {

// Union-find over the design's nets: nets that share a pin end in one set.
class NetSets
{
public:
    explicit NetSets(const std::size_t count) : m_parent(count)
    {
        std::iota(m_parent.begin(), m_parent.end(), 0);
    }

    [[nodiscard]] std::size_t Find(std::size_t net) noexcept
    {
        while (m_parent[net] != net) {
            m_parent[net] = m_parent[m_parent[net]];
            net = m_parent[net];
        }
        return net;
    }

    // Joins the two sets; the smaller index stays the root.
    void Join(const std::size_t a, const std::size_t b) noexcept
    {
        const std::size_t rootA = Find(a);
        const std::size_t rootB = Find(b);
        m_parent[std::max(rootA, rootB)] = std::min(rootA, rootB);
    }

private:
    std::vector<std::size_t> m_parent;
};

// A joined net's names: the first non-empty one in byte order is its name, the rest its other names.
void SetNames(NetlistNet& net, std::set<std::string> names)
{
    names.erase(std::string());
    if (names.empty()) {
        return;
    }
    net.name = *names.begin();
    net.otherNames.assign(std::next(names.begin()), names.end());
}

// Each pin of a net, and its pins and names of each set of joined nets, keyed by the set's root.
struct JoinedNets
{
    std::map<PinRef, std::size_t> netOfPin;
    std::map<std::size_t, std::set<PinRef>> pinsOfSet;
    std::map<std::size_t, std::set<std::string>> namesOfSet;
};

JoinedNets JoinNets(const std::vector<Net>& nets)
{
    JoinedNets joined;
    NetSets sets(nets.size());
    for (std::size_t net = 0; net < nets.size(); ++net) {
        for (const PinRef& pin : nets[net].pins) {
            const auto [found, isNew] = joined.netOfPin.emplace(pin, net);
            if (!isNew) {
                sets.Join(found->second, net);
            }
        }
    }
    for (std::size_t net = 0; net < nets.size(); ++net) {
        const std::size_t root = sets.Find(net);
        joined.pinsOfSet[root].insert(nets[net].pins.begin(), nets[net].pins.end());
        joined.namesOfSet[root].insert(nets[net].name);
    }
    return joined;
}

// The netlist of `nets` and the design's parts and no-connect pins (MakeNetlist's words).
Netlist BuildNetlist(const std::vector<Net>& nets, const Design& design)
{
    JoinedNets joined = JoinNets(nets);
    Netlist netlist;
    for (auto& [root, pins] : joined.pinsOfSet) {
        if (pins.empty()) {
            continue;
        }
        NetlistNet& net = netlist.nets.emplace_back(NetlistNet{{}, {pins.begin(), pins.end()}});
        SetNames(net, std::move(joined.namesOfSet[root]));
    }
    for (const Part& part : design.parts) {
        for (const Pin& pin : part.pins) {
            PinRef ref{part.refdes, pin.number};
            if (joined.netOfPin.emplace(ref, 0).second) {
                netlist.nets.push_back(NetlistNet{{}, {std::move(ref)}});
            }
        }
    }
    std::ranges::sort(netlist.nets, [](const NetlistNet& a, const NetlistNet& b) {
        return a.pins.front() < b.pins.front();
    });
    const std::set<PinRef> noConnect(design.noConnectPins.begin(), design.noConnectPins.end());
    netlist.noConnectPins.assign(noConnect.begin(), noConnect.end());
    return netlist;
}

} // namespace

Netlist MakeNetlist(const Design& design)
{
    return BuildNetlist(design.nets, design);
}

Netlist MakeIntendedNetlist(const Design& design)
{
    std::vector<Net> nets = design.nets;
    for (Net& net : nets) {
        if (IsEngineNetName(net.name)) {
            net.name.clear();
        }
    }
    return BuildNetlist(nets, design);
}

std::string ToCanonicalText(const Netlist& netlist)
{
    std::string text;
    for (const NetlistNet& net : netlist.nets) {
        text += net.name.empty() ? std::string("(no name)") : net.name;
        std::string others;
        for (const std::string& other : net.otherNames) {
            others += (others.empty() ? " (also " : ", ") + other;
        }
        text += others.empty() ? ":" : others + "):";
        for (const PinRef& pin : net.pins) {
            text += " " + pin.ToText();
        }
        text += "\n";
    }
    if (!netlist.noConnectPins.empty()) {
        text += "no-connect:";
        for (const PinRef& pin : netlist.noConnectPins) {
            text += " " + pin.ToText();
        }
        text += "\n";
    }
    return text;
}

} // namespace perfboard::schematic
