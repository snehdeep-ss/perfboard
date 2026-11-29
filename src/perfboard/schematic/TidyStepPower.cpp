// The step-by-step drawing's power nets (M8b2-T7, T2.11 T7 rules 4 and 5): a power net kept as it is
// pruned of the wire ends a removed part left. See TidyStep.hpp; the power symbols an old pin gets for its
// changed net, and a renamed power net's Value fields, are checked against the page in TidyStepRemade.cpp.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyStep.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <iterator>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace perfboard::schematic::tidy_detail {

namespace {

// Every grid point of `wires`, joined into pieces: two points of one wire step are one piece.
class WirePieces
{
public:
    explicit WirePieces(const std::vector<WireNm>& wires)
    {
        for (const WireNm& wire : wires) {
            const PointNm a = YxLess(wire.aNm, wire.bNm) ? wire.aNm : wire.bNm;
            const PointNm b = YxLess(wire.aNm, wire.bNm) ? wire.bNm : wire.aNm;
            const Direction way = a.xNm == b.xNm ? Direction::k_Down : Direction::k_Right;
            m_parent.emplace(a, a);
            for (PointNm at = a; at != b;) {
                const PointNm next = Step(at, way, k_gridNm);
                m_parent.emplace(next, next);
                m_parent[Find(next)] = Find(at);
                at = next;
            }
        }
    }
    [[nodiscard]] bool Holds(const PointNm point) const { return m_parent.contains(point); }
    PointNm Find(PointNm point)
    {
        while (m_parent.at(point) != point) {
            point = m_parent.at(point);
        }
        return point;
    }

private:
    std::map<PointNm, PointNm> m_parent;
};

} // namespace

// A power net kept as it is (NetChanges::pruned; T2.9b W7's form): its wire ends that join nothing taken away
// (a removed part's stub), the rest in KiCad's form. A piece of wire left with no power symbol or PWR_FLAG on
// it (a rail row whose symbol went with a removed part) goes too, and its pins are given back (they get their
// own power symbols, A13). The net's items stay byte for byte when nothing was taken away.
namespace {

// A power net's items on the page, as WireTree's functions take them.
struct PowerNetItems
{
    std::vector<WireNm> wires;
    std::vector<PointNm> keep; // its pin ends and symbols' points
    std::vector<ExitPin> exits;
    std::vector<PointNm> symbols;
    std::set<PinRef> owned; // pins with their own power symbol
    std::vector<const OldPin*> onNet;
};

PowerNetItems ItemsOfNet(const std::string& net, const std::vector<OldPin>& pins,
                         const std::vector<DrawnItem>& kept)
{
    PowerNetItems items;
    for (const DrawnItem& item : kept) {
        const bool isSymbol = item.kind == DrawnKind::k_PowerSymbol || item.kind == DrawnKind::k_PwrFlag;
        if (item.text != net || (!isSymbol && item.kind != DrawnKind::k_Wire)) {
            continue;
        }
        if (!isSymbol) {
            items.wires.push_back(WireNm{item.aNm, item.bNm});
            continue;
        }
        items.keep.push_back(item.aNm);
        items.symbols.push_back(item.aNm);
        items.exits.push_back(
            ExitPin{std::format("{}@{},{}", ToString(item.kind), item.aNm.xNm, item.aNm.yNm), item.aNm});
        if (item.kind == DrawnKind::k_PowerSymbol && !item.owner.empty()) {
            items.owned.insert(PinRef{item.owner, item.pin});
        }
    }
    for (const OldPin& pin : pins) {
        if (pin.netAfter == net) {
            items.onNet.push_back(&pin);
            items.keep.push_back(pin.atNm);
            items.exits.push_back(ExitPin{std::format("{}:{}", pin.pin.refdes, pin.unit), pin.atNm});
        }
    }
    return items;
}

// The net's wires and junctions as `kept` holds them, in NetWires' order (a PWR_FLAG taken away may have left
// a junction where now only 2 exits meet: then they differ from KiCad's form and are made again).
NetWires KeptWires(const std::string& net, const std::vector<DrawnItem>& kept)
{
    NetWires wires;
    for (const DrawnItem& item : kept) {
        if (item.text == net && item.kind == DrawnKind::k_Wire) {
            wires.wires.push_back(YxLess(item.aNm, item.bNm) ? WireNm{item.aNm, item.bNm}
                                                             : WireNm{item.bNm, item.aNm});
        } else if (item.text == net && item.kind == DrawnKind::k_Junction) {
            wires.junctions.push_back(item.aNm);
        }
    }
    std::ranges::sort(wires.wires, WireYxLess);
    std::ranges::sort(wires.junctions, YxLess);
    return wires;
}

// The net's wires and junctions in `kept` replaced by `canonical`.
void ReplaceWires(const std::string& net, const NetWires& canonical, std::vector<DrawnItem>& kept)
{
    const std::string sheet = kept.empty() ? std::string() : kept.front().sheet;
    std::erase_if(kept, [&net](const DrawnItem& item) {
        return item.text == net && (item.kind == DrawnKind::k_Wire || item.kind == DrawnKind::k_Junction);
    });
    for (const WireNm& wire : canonical.wires) {
        kept.push_back(WireItem(sheet, net, wire.aNm, wire.bNm));
    }
    for (const PointNm junction : canonical.junctions) {
        DrawnItem item;
        item.kind = DrawnKind::k_Junction;
        item.sheet = sheet;
        item.text = net;
        item.aNm = junction;
        kept.push_back(std::move(item));
    }
}

} // namespace

std::set<PinRef> PrunePowerNet(const std::string& net, const std::vector<OldPin>& pins,
                               std::vector<DrawnItem>& kept)
{
    const PowerNetItems items = ItemsOfNet(net, pins, kept);
    const std::vector<WireNm> pruned = PruneWires(items.wires, items.keep);
    WirePieces pieces(pruned);
    std::set<PointNm> powered;
    for (const PointNm symbol : items.symbols) {
        if (pieces.Holds(symbol)) {
            powered.insert(pieces.Find(symbol));
        }
    }
    std::set<PinRef> givenBack;
    for (const OldPin* pin : items.onNet) {
        if (!items.owned.contains(pin->pin) &&
            (!pieces.Holds(pin->atNm) || !powered.contains(pieces.Find(pin->atNm)))) {
            givenBack.insert(pin->pin);
        }
    }
    std::vector<WireNm> left;
    std::ranges::copy_if(pruned, std::back_inserter(left),
                         [&](const WireNm& wire) { return powered.contains(pieces.Find(wire.aNm)); });
    const NetWires canonical = CanonicalWires(left, items.exits);
    if (!items.wires.empty() && canonical != KeptWires(net, kept)) {
        ReplaceWires(net, canonical, kept); // else nothing changed: every item stays
    }
    return givenBack;
}

} // namespace perfboard::schematic::tidy_detail
