// The counts of the readability score (Readability.hpp). Each step follows the spike's script
// (docs/research/schematic-readability-spike/readability.py, `measure`); where it says "the script", that is
// the line it copies.

#include "perfboard/schematic/Readability.hpp"

#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/PowerNets.hpp"
#include "perfboard/schematic/ReadabilityWires.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace perfboard::schematic {

namespace {

constexpr std::int64_t k_nmPerUnit = 100;           // KiCad's schematic unit
constexpr std::int64_t k_groupRangeNm = 25'400'000; // R4's 25.4 mm (T2.5, k_groupRangeNm)

// A part's pins on this sheet, each with all the points it is drawn at (a pin of unit 0 is drawn with every
// unit).
using PinPoints = std::map<PinRef, std::vector<PointNm>>;

struct NetFacts
{
    std::map<std::string, const Net*> byName;
    std::set<std::string> power;
};

NetFacts ReadNets(const Design& design)
{
    NetFacts facts;
    for (const Net& net : design.nets) {
        facts.byName.emplace(net.name, &net);
        if (IsScorePowerNet(net, design)) {
            facts.power.insert(net.name);
        }
    }
    return facts;
}

bool HoldsListedPin(const Net& net, const std::set<PinRef>& listed)
{
    return std::ranges::any_of(net.pins, [&](const PinRef& pin) { return listed.contains(pin); });
}

// The signal nets with a pin on this sheet (the script: `signal`).
std::set<std::string> SignalNets(const PinPoints& pins, const std::map<PinRef, std::string>& netOf,
                                 const NetFacts& nets, const SignalNetRule& rule)
{
    std::set<std::string> signal;
    for (const auto& [pin, points] : pins) {
        const auto net = netOf.find(pin);
        if (net == netOf.end() || nets.power.contains(net->second)) {
            continue;
        }
        const Net& found = *nets.byName.at(net->second);
        const bool isSignal =
            rule.listedPins.has_value() ? HoldsListedPin(found, *rule.listedPins) : found.pins.size() >= 2;
        if (isSignal) {
            signal.insert(net->second);
        }
    }
    return signal;
}

// x gap plus y gap between two boxes, 0 where they touch or overlap (the script: `gap`).
std::int64_t Gap(const ScoredBoxNm& a, const ScoredBoxNm& b) noexcept
{
    const std::int64_t dx =
        std::max<std::int64_t>(0, std::max(a.minNm.xNm, b.minNm.xNm) - std::min(a.maxNm.xNm, b.maxNm.xNm));
    const std::int64_t dy =
        std::max<std::int64_t>(0, std::max(a.minNm.yNm, b.minNm.yNm) - std::min(a.maxNm.yNm, b.maxNm.yNm));
    return dx + dy;
}

struct Nearest
{
    std::int64_t gapNm = 0;
    std::string anchor;
};

// The anchor nearest to `part` by the gap between any of their unit boxes; `anchors` in natural order, so a
// tie keeps the lower reference.
std::optional<Nearest> NearestAnchor(const ScoredPart& part, const std::vector<std::string>& anchors,
                                     const std::map<std::string, const ScoredPart*>& parts)
{
    std::optional<Nearest> nearest;
    for (const std::string& anchor : anchors) {
        const auto found = parts.find(anchor);
        if (found == parts.end()) {
            continue;
        }
        for (const ScoredBoxNm& a : part.boxesNm) {
            for (const ScoredBoxNm& b : found->second->boxesNm) {
                const std::int64_t gap = Gap(a, b);
                if (!nearest || gap < nearest->gapNm) {
                    nearest = Nearest{gap, anchor};
                }
            }
        }
    }
    return nearest;
}

// R4 (the script's third form, from "R4 with a set"): the nearest anchor of every small part with a group,
// ties to the lower reference in natural order; in its group when that anchor is in the set and at most 25.4
// mm away.
void CountGroups(const ScoredSheet& sheet, const ScoredGroups& groups, ReadabilityCounts& counts,
                 ReadabilityShown& shown)
{
    std::map<std::string, const ScoredPart*> parts;
    for (const ScoredPart& part : sheet.parts) {
        parts.emplace(part.refdes, &part);
    }
    std::vector<std::string> anchors = groups.anchors;
    std::ranges::sort(anchors, NaturalRefLess);
    for (const ScoredGroup& small : groups.small) {
        if (small.set.empty()) {
            ++counts.smallNoGroup;
            continue;
        }
        ++counts.smallWithGroup;
        const auto own = parts.find(small.refdes);
        if (own == parts.end() || anchors.empty()) {
            ++shown.groupNotNearest;
            continue;
        }
        const std::optional<Nearest> nearest = NearestAnchor(*own->second, anchors, parts);
        if (!nearest || std::ranges::find(small.set, nearest->anchor) == small.set.end()) {
            ++shown.groupNotNearest;
        } else if (nearest->gapNm > k_groupRangeNm) {
            ++shown.groupTooFar;
        } else {
            ++counts.smallInGroup;
        }
    }
    counts.hasGroups = true;
    shown.anchors = static_cast<std::int64_t>(anchors.size());
}

// One wired piece of 2 or more pins into R3's counts and the shown numbers.
void CountPiece(const WiredPiece& piece, const std::map<PinRef, std::string>& netOf,
                ReadabilityCounts& counts, ReadabilityShown& shown)
{
    ++shown.wiredPieces;
    counts.pieceWire += piece.wireNm / k_nmPerUnit;
    std::set<PointNm> distinct;
    std::set<std::string> pieceNets;
    for (const auto& [pin, points] : piece.pins) {
        const auto net = netOf.find(pin);
        pieceNets.insert(net == netOf.end() ? std::string() : net->second);
        distinct.insert(points.begin(), points.end());
    }
    const auto [minX, maxX] = std::ranges::minmax(distinct, {}, &PointNm::xNm);
    const auto [minY, maxY] = std::ranges::minmax(distinct, {}, &PointNm::yNm);
    counts.halfPerimeter += ((maxX.xNm - minX.xNm) + (maxY.yNm - minY.yNm)) / k_nmPerUnit;
    if (distinct.size() == 1) {
        ++shown.zeroBoxPieces;
        shown.zeroBoxPieceWire += piece.wireNm / k_nmPerUnit;
    }
    if (pieceNets.size() > 1) {
        ++shown.mixedNetPieces;
    }
    shown.bends += piece.bends;
}

// R3's counts over the pieces with 2 or more pins; gives their pins (the wired ones).
std::set<PinRef> CountPieces(const std::vector<WiredPiece>& pieces,
                             const std::map<PinRef, std::string>& netOf, ReadabilityCounts& counts,
                             ReadabilityShown& shown)
{
    std::set<PinRef> wired;
    for (const WiredPiece& piece : pieces) {
        if (piece.pins.size() < 2) {
            continue;
        }
        CountPiece(piece, netOf, counts, shown);
        for (const auto& entry : piece.pins) {
            wired.insert(entry.first);
        }
    }
    return wired;
}

void CountArea(const ScoredSheet& sheet, ReadabilityShown& shown)
{
    std::vector<PointNm> points;
    for (const ScoredWire& wire : sheet.wires) {
        points.push_back(wire.aNm);
        points.push_back(wire.bNm);
    }
    points.insert(points.end(), sheet.junctions.begin(), sheet.junctions.end());
    for (const ScoredLabel& label : sheet.labels) {
        points.push_back(label.atNm);
    }
    for (const ScoredPart& part : sheet.parts) {
        for (const ScoredBoxNm& box : part.boxesNm) {
            points.push_back(box.minNm);
            points.push_back(box.maxNm);
        }
    }
    for (const ScoredBoxNm& box : sheet.sheetSymbolsNm) {
        points.push_back(box.minNm);
        points.push_back(box.maxNm);
    }
    if (points.empty()) {
        return;
    }
    const auto [minX, maxX] = std::ranges::minmax(points, {}, &PointNm::xNm);
    const auto [minY, maxY] = std::ranges::minmax(points, {}, &PointNm::yNm);
    shown.areaWidthNm = maxX.xNm - minX.xNm;
    shown.areaHeightNm = maxY.yNm - minY.yNm;
}

// R5's counts, the power pins, and whether a signal net has 2 or more pins on this sheet (R3 with no value is
// then a miss).
void CountSignalPins(const std::map<PinRef, std::string>& netOf, const std::set<std::string>& signal,
                     const std::set<PinRef>& wired, const NetFacts& nets, ReadabilityCounts& counts,
                     ReadabilityShown& shown)
{
    std::map<std::string, std::int64_t> pinsOnSheet;
    for (const auto& [pin, net] : netOf) {
        if (signal.contains(net)) {
            ++counts.signalPins;
            counts.wiredSignalPins += wired.contains(pin) ? 1 : 0;
            ++pinsOnSheet[net];
        }
        shown.powerPins += nets.power.contains(net) ? 1 : 0;
    }
    counts.hasNetToWire =
        std::ranges::any_of(pinsOnSheet, [](const auto& entry) { return entry.second >= 2; });
}

// The plain counts of the shown numbers.
void CountShown(const ScoredSheet& sheet, ReadabilityShown& shown)
{
    shown.wires = static_cast<std::int64_t>(sheet.wires.size());
    for (const ScoredWire& wire : sheet.wires) {
        shown.wireLength += ManhattanNm(wire) / k_nmPerUnit;
    }
    shown.junctions = static_cast<std::int64_t>(sheet.junctions.size());
    shown.powerSymbols = static_cast<std::int64_t>(sheet.powerSymbolsNm.size());
    shown.pwrFlags = sheet.pwrFlags;
    shown.parts = static_cast<std::int64_t>(sheet.parts.size());
    CountArea(sheet, shown);
}

} // namespace

std::string_view NetBaseName(const std::string_view name) noexcept
{
    const std::size_t slash = name.rfind('/');
    return slash == std::string_view::npos ? name : name.substr(slash + 1);
}

bool IsScorePowerNet(const Net& net, const Design& design)
{
    for (const PinRef& ref : net.pins) {
        const auto part = std::ranges::find(design.parts, ref.refdes, &Part::refdes);
        if (part == design.parts.end()) {
            continue;
        }
        const auto pin = std::ranges::find(part->pins, ref.pin, &Pin::number);
        if (pin != part->pins.end() &&
            (pin->type == PinType::k_PowerIn || pin->type == PinType::k_PowerOut)) {
            return true;
        }
    }
    return IsPowerNetName(NetBaseName(net.name));
}

ReadabilityResult CountReadability(const ScoredSheet& sheet, const Design& design, const SignalNetRule& rule,
                                   const ScoredGroups* groups)
{
    ReadabilityResult result;
    ReadabilityCounts& counts = result.counts;
    ReadabilityShown& shown = result.shown;
    const NetFacts nets = ReadNets(design);

    PinPoints pinPoints;
    std::map<PinRef, std::string> netOf;
    for (const ScoredPin& pin : sheet.pins) {
        pinPoints[pin.pin].push_back(pin.atNm);
        if (!pin.net.empty() && nets.byName.contains(pin.net)) {
            netOf.emplace(pin.pin, pin.net);
        }
    }
    const std::set<std::string> signal = SignalNets(pinPoints, netOf, nets, rule);

    // R1, R2
    counts.labels = static_cast<std::int64_t>(sheet.labels.size());
    counts.signalNets = static_cast<std::int64_t>(signal.size());
    const CrossingCount crossings = CountCrossings(sheet.wires, sheet.junctions);
    counts.crossings = crossings.free;
    shown.crossingsWithJunction = crossings.withJunction;

    // R3: the wired pieces with 2 or more pins
    const std::set<PinRef> wired =
        CountPieces(FindWiredPieces(sheet.wires, sheet.junctions, pinPoints), netOf, counts, shown);

    CountSignalPins(netOf, signal, wired, nets, counts, shown);
    if (groups != nullptr) {
        CountGroups(sheet, *groups, counts, shown);
    }

    CountShown(sheet, shown);
    return result;
}

ReadabilityCounts AddCounts(const ReadabilityCounts& a, const ReadabilityCounts& b) noexcept
{
    ReadabilityCounts sum;
    sum.labels = a.labels + b.labels;
    sum.signalNets = a.signalNets + b.signalNets;
    sum.crossings = a.crossings + b.crossings;
    sum.pieceWire = a.pieceWire + b.pieceWire;
    sum.halfPerimeter = a.halfPerimeter + b.halfPerimeter;
    sum.smallWithGroup = a.smallWithGroup + b.smallWithGroup;
    sum.smallInGroup = a.smallInGroup + b.smallInGroup;
    sum.smallNoGroup = a.smallNoGroup + b.smallNoGroup;
    sum.signalPins = a.signalPins + b.signalPins;
    sum.wiredSignalPins = a.wiredSignalPins + b.wiredSignalPins;
    sum.hasGroups = a.hasGroups && b.hasGroups;
    sum.hasNetToWire = a.hasNetToWire || b.hasNetToWire;
    return sum;
}

} // namespace perfboard::schematic
