#include "LayoutJoins.hpp"

#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/ScoredSheetFromLayout.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <cstddef>
#include <format>
#include <map>
#include <set>
#include <utility>

namespace perfboard::schematic::test_support {

namespace {

// The page's points, each a node, joined in sets.
class PointSets
{
public:
    std::size_t Node(const PointNm point)
    {
        const auto [found, isNew] = m_nodes.emplace(point, m_parent.size());
        if (isNew) {
            m_parent.push_back(m_parent.size());
        }
        return found->second;
    }

    void Unite(const PointNm first, const PointNm second)
    {
        m_parent[Root(Node(first))] = Root(Node(second));
    }

    std::size_t Root(std::size_t node)
    {
        while (m_parent[node] != node) {
            m_parent[node] = m_parent[m_parent[node]];
            node = m_parent[node];
        }
        return node;
    }

    [[nodiscard]] const std::map<PointNm, std::size_t>& GetNodesConst() const noexcept { return m_nodes; }

private:
    std::map<PointNm, std::size_t> m_nodes;
    std::vector<std::size_t> m_parent;
};

// The page's items the joins read.
struct PageItems
{
    std::vector<std::pair<WireNm, std::string>> wires; // with their net
    std::vector<PointNm> junctions;
    // Named points: (namespace, text) -> points. Local labels are one namespace, global labels and power
    // symbols another.
    std::map<std::pair<bool, std::string>, std::vector<PointNm>> names;
    std::vector<PointNm> labels;
    ExitItems exits;
};

PageItems ReadItems(const SchematicLayout& layout, const ScoredSheet& scored, const std::string& sheet)
{
    PageItems page;
    std::size_t symbolNumber = 0;
    for (const DrawnItem& item : layout.items) {
        if (item.sheet != sheet) {
            continue;
        }
        switch (item.kind) {
        case DrawnKind::k_Wire:
            page.wires.emplace_back(WireNm{item.aNm, item.bNm}, item.text);
            page.exits.wires.push_back(WireNm{item.aNm, item.bNm});
            break;
        case DrawnKind::k_Junction:
            page.junctions.push_back(item.aNm);
            page.exits.junctions.push_back(item.aNm);
            break;
        case DrawnKind::k_LocalLabel:
        case DrawnKind::k_GlobalLabel:
            page.names[{item.kind == DrawnKind::k_LocalLabel, item.text}].push_back(item.aNm);
            page.labels.push_back(item.aNm);
            page.exits.labels.push_back(item.aNm);
            break;
        case DrawnKind::k_PowerSymbol:
            page.names[{false, item.text}].push_back(item.aNm);
            page.exits.pins.push_back({std::format("#power{}", symbolNumber++), item.aNm});
            break;
        case DrawnKind::k_PwrFlag:
            page.exits.pins.push_back({std::format("#flag{}", symbolNumber++), item.aNm});
            break;
        default:
            break;
        }
    }
    for (const ScoredPin& pin : scored.pins) {
        page.exits.pins.push_back({pin.pin.refdes, pin.atNm});
    }
    return page;
}

void JoinPage(const PageItems& page, const ScoredSheet& scored, PointSets& sets)
{
    for (const ScoredPin& pin : scored.pins) {
        static_cast<void>(sets.Node(pin.atNm));
    }
    for (const auto& [wire, net] : page.wires) {
        sets.Unite(wire.aNm, wire.bNm); // K1: a wire joins its two ends
    }
    const auto joinThrough = [&page, &sets](const PointNm point, const std::size_t atLeast) {
        std::vector<PointNm> through;
        for (const auto& [wire, net] : page.wires) {
            if (IsOnWire(wire, point)) {
                through.push_back(wire.aNm);
            }
        }
        if (through.size() >= atLeast) {
            for (const PointNm end : through) {
                sets.Unite(point, end);
            }
        }
    };
    for (const PointNm junction : page.junctions) {
        joinThrough(junction, 1); // K2
    }
    for (const PointNm label : page.labels) {
        joinThrough(label, 2); // K3
    }
    std::vector<PointNm> points;
    for (const auto& [point, node] : sets.GetNodesConst()) {
        points.push_back(point);
    }
    for (const PointNm point : points) {
        if (CountExits(page.exits, point) >= 3) {
            joinThrough(point, 1); // K6: KiCad's repair would join them here
        }
    }
    for (const auto& [name, at] : page.names) {
        for (const PointNm point : at) {
            sets.Unite(point, at.front());
        }
    }
}

} // namespace

std::vector<std::string> CheckLayoutJoins(const SchematicLayout& layout, const Design& design,
                                          const SymbolTexts& symbolTexts, const std::string& sheet)
{
    const ScoredSheet scored = MakeScoredSheet(layout, design, symbolTexts, sheet);
    const PageItems page = ReadItems(layout, scored, sheet);
    PointSets sets;
    JoinPage(page, scored, sets);
    std::map<std::string, std::set<std::size_t>> setsOfNet;
    std::map<std::size_t, std::set<std::string>> netsOfSet;
    for (const ScoredPin& pin : scored.pins) {
        const std::size_t root = sets.Root(sets.Node(pin.atNm));
        const std::string net = pin.net.empty() ? "(open) " + pin.pin.ToText() : pin.net;
        setsOfNet[net].insert(root);
        netsOfSet[root].insert(net);
    }
    for (const auto& [wire, net] : page.wires) {
        netsOfSet[sets.Root(sets.Node(wire.aNm))].insert(net);
    }
    std::vector<std::string> problems;
    for (const auto& [net, roots] : setsOfNet) {
        if (roots.size() > 1) {
            problems.push_back(
                std::format("page \"{}\": net {}'s pins are in {} joined sets", sheet, net, roots.size()));
        }
    }
    for (const auto& [root, nets] : netsOfSet) {
        if (nets.size() > 1) {
            problems.push_back(
                std::format("page \"{}\": {} nets joined, the first {}", sheet, nets.size(), *nets.begin()));
        }
    }
    return problems;
}

} // namespace perfboard::schematic::test_support
