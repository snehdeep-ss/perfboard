#include "perfboard/analysis/AnalysisScope.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <utility>

namespace perfboard::analysis {

namespace {

__extension__ using Int128 = __int128;

Int128 Cross(const model::Point& a, const model::Point& b, const model::Point& p) noexcept
{
    return Int128{(b.x - a.x).GetValue()} * (p.y - a.y).GetValue() -
           Int128{(b.y - a.y).GetValue()} * (p.x - a.x).GetValue();
}

bool IsInBox(const model::Point& point, const model::Box& box) noexcept
{
    return point.x >= box.min.x && point.x <= box.max.x && point.y >= box.min.y && point.y <= box.max.y;
}

bool Has(const std::vector<std::uint32_t>& sorted, const std::uint32_t value)
{
    return std::ranges::binary_search(sorted, value);
}

void SortOnce(std::vector<std::uint32_t>& values)
{
    std::ranges::sort(values);
    values.erase(std::ranges::unique(values).begin(), values.end());
}

// What an items scope names: its nets, and the nets of every pad of its parts (the parts' own).
struct NamedNets
{
    std::vector<std::uint32_t> nets;        // named, sorted
    std::vector<std::uint32_t> netsOfParts; // with a pad on a named part, sorted
};

NamedNets NamedNetsOf(const model::Board& board, const AnalysisScope& scope)
{
    NamedNets named{scope.nets, {}};
    for (const std::uint32_t part : scope.parts) {
        const std::span<const std::uint32_t> nets = board.GetPartNets({part});
        named.netsOfParts.insert(named.netsOfParts.end(), nets.begin(), nets.end());
    }
    SortOnce(named.netsOfParts);
    return named;
}

// A finding about `net` (and its plane nets): named by its nets, or by a part with a pad on `net`.
bool IsNetNamed(const NamedNets& named, const model::NetIndex net, std::span<const model::NetIndex> others)
{
    if (Has(named.nets, net.value) || Has(named.netsOfParts, net.value)) {
        return true;
    }
    return std::ranges::any_of(others,
                               [&](const model::NetIndex other) { return Has(named.nets, other.value); });
}

void AddPadNet(const model::Board& board, const std::optional<model::PadIndex> pad,
               std::vector<model::NetIndex>& nets)
{
    if (pad) {
        if (const std::optional<model::NetIndex> net = board.GetNet(*pad)) {
            nets.push_back(*net);
        }
    }
}

// A loop's parts, nets and pads, and its two straight lines (capacitor + to the chip's pin, the chip's ground
// pin to capacitor -), as the header's rules read them.
struct LoopPlace
{
    std::vector<std::uint32_t> parts;
    std::vector<model::NetIndex> nets;
    std::vector<model::PadIndex> pads;
    std::vector<std::pair<model::PadIndex, model::PadIndex>> lines;
};

void AddLines(const MeasuredLoop& loop, LoopPlace& place)
{
    place.lines.emplace_back(loop.capacitor.plus, loop.icPin);
    place.lines.emplace_back(loop.icGround, loop.capacitor.minus);
}

LoopPlace HotLoopPlace(const model::Board& board, const HotLoopSpec& spec,
                       const std::optional<MeasuredLoop>& measured)
{
    LoopPlace place;
    place.parts.push_back(spec.ic.value);
    place.nets.push_back(spec.switchNet);
    for (const model::PadIndex pad : spec.switchPads) {
        place.pads.push_back(pad);
    }
    for (const model::PadIndex onSwitch : spec.inductorPads) { // every pad of each inductor
        const model::PartIndex inductor = board.GetPart(onSwitch);
        place.parts.push_back(inductor.value);
        const model::PadIndex first = board.GetFirstPad(inductor);
        for (std::uint32_t k = 0; k < board.GetPadCount(inductor); ++k) {
            place.pads.push_back({first.value + k});
        }
    }
    AddPadNet(board, spec.input, place.nets);
    AddPadNet(board, spec.ground, place.nets);
    for (const std::optional<model::PadIndex> pad : {spec.input, spec.ground}) {
        if (pad) {
            place.pads.push_back(*pad);
        }
    }
    if (measured) {
        place.parts.push_back(measured->capacitor.cap.value);
        place.pads.push_back(measured->capacitor.plus);
        place.pads.push_back(measured->capacitor.minus);
        AddLines(*measured, place);
    }
    return place;
}

LoopPlace DecouplingPlace(const model::Board& board, const MeasuredLoop& loop)
{
    LoopPlace place;
    place.parts = {loop.capacitor.cap.value, board.GetPart(loop.icPin).value};
    place.pads = {loop.capacitor.plus, loop.capacitor.minus, loop.icPin, loop.icGround};
    AddPadNet(board, loop.capacitor.plus, place.nets);
    AddPadNet(board, loop.capacitor.minus, place.nets);
    AddLines(loop, place);
    return place;
}

bool IsLoopInScope(const model::Board& board, const AnalysisScope& scope, const LoopPlace& place)
{
    switch (scope.kind) {
    case AnalysisScope::Kind::k_Full:
        return true;
    case AnalysisScope::Kind::k_Region:
        return std::ranges::any_of(place.pads,
                                   [&](const model::PadIndex pad) {
                                       return IsInBox(board.GetBoardPosition(pad), scope.region);
                                   }) ||
               std::ranges::any_of(place.lines, [&](const std::pair<model::PadIndex, model::PadIndex>& line) {
                   return SegmentMeetsBox(board.GetBoardPosition(line.first),
                                          board.GetBoardPosition(line.second), scope.region);
               });
    case AnalysisScope::Kind::k_Items:
        return std::ranges::any_of(place.parts,
                                   [&](const std::uint32_t part) { return Has(scope.parts, part); }) ||
               std::ranges::any_of(place.nets,
                                   [&](const model::NetIndex net) { return Has(scope.nets, net.value); });
    }
    return true; // not reached: every kind is above
}

// Every (net, layer) with a track (a segment, or a straight piece of an arc's polyline) that meets `box`,
// sorted, each once.
std::vector<std::pair<std::uint32_t, std::int32_t>> TracksMeetingBox(const model::Copper& copper,
                                                                     const model::Box& box)
{
    std::vector<std::pair<std::uint32_t, std::int32_t>> found;
    for (const model::CopperSegment& segment : copper.GetSegments()) {
        if (segment.net && SegmentMeetsBox(segment.start, segment.end, box)) {
            found.emplace_back(segment.net->value, segment.layer);
        }
    }
    const std::span<const model::CopperArc> arcs = copper.GetArcs();
    for (std::size_t arc = 0; arc < arcs.size(); ++arc) {
        const model::CopperArc& piece = arcs[arc];
        if (!piece.net) {
            continue;
        }
        const std::uint32_t net = piece.net->value;
        const std::span<const model::CompactPoint> line = copper.GetArcPolyline(arc);
        for (std::size_t k = 1; k < line.size(); ++k) {
            if (SegmentMeetsBox(line[k - 1].ToPoint(), line[k].ToPoint(), box)) {
                found.emplace_back(net, piece.layer);
                break;
            }
        }
    }
    std::ranges::sort(found);
    found.erase(std::ranges::unique(found).begin(), found.end());
    return found;
}

bool HasTrackOn(const std::vector<std::pair<std::uint32_t, std::int32_t>>& found, const model::NetIndex net,
                const std::optional<std::int32_t> layer)
{
    if (layer) {
        return std::ranges::binary_search(found, std::pair{net.value, *layer});
    }
    const auto first =
        std::ranges::lower_bound(found, std::pair{net.value, std::numeric_limits<std::int32_t>::min()});
    return first != found.end() && first->first == net.value;
}

// The return path's slow findings taken out of the lists and counted. An items scope (`isItems`) lists in
// full what it names by the finding's own net (or a part with a pad on it); a finding kept only by a plane
// net named (GND names every gap over a GND plane) is listed only when likely fast, as in a full scope, and
// otherwise counted.
void CountSlowNotNamed(const NamedNets& named, const bool isItems, ReturnPathResult& all,
                       ScopedReturnPath& scoped)
{
    scoped.slowGapsNotListed = static_cast<std::size_t>(std::erase_if(all.gaps, [&](const GapCrossing& gap) {
        return !gap.likelyFast.has_value() && !(isItems && IsNetNamed(named, gap.net, {}));
    }));
    scoped.slowChangesNotListed =
        static_cast<std::size_t>(std::erase_if(all.layerChanges, [&](const LayerChange& change) {
            return !change.likelyFast.has_value() && !(isItems && IsNetNamed(named, change.net, {}));
        }));
}

} // namespace

ResolvedScope ResolveItems(const model::Board& board, const std::span<const ScopeName> names)
{
    ResolvedScope resolved;
    resolved.scope.kind = AnalysisScope::Kind::k_Items;
    const std::vector<std::string>& netNames = board.GetDesignConst().netNames;
    for (const ScopeName& name : names) {
        bool isFound = false;
        switch (name.kind) {
        case ScopeName::Kind::k_Part: {
            const std::span<const std::uint32_t> parts = board.FindPartsByRefdes(name.name);
            resolved.scope.parts.insert(resolved.scope.parts.end(), parts.begin(), parts.end());
            isFound = !parts.empty();
            if (!isFound) {
                if (const std::optional<model::PartIndex> part = board.FindPartByName(name.name)) {
                    resolved.scope.parts.push_back(part->value);
                    isFound = true;
                }
            }
            break;
        }
        case ScopeName::Kind::k_PartId:
            if (const std::optional<model::PartIndex> part = board.FindPart(name.name)) {
                resolved.scope.parts.push_back(part->value);
                isFound = true;
            }
            break;
        case ScopeName::Kind::k_Net:
            for (std::uint32_t net = 0; net < netNames.size(); ++net) {
                if (netNames[net] == name.name) {
                    resolved.scope.nets.push_back(net);
                    isFound = true;
                }
            }
            break;
        }
        if (!isFound && std::ranges::find(resolved.unknown, name.name) == resolved.unknown.end()) {
            resolved.unknown.push_back(name.name);
        }
    }
    SortOnce(resolved.scope.parts);
    SortOnce(resolved.scope.nets);
    return resolved;
}

bool SegmentMeetsBox(const model::Point a, const model::Point b, const model::Box& box) noexcept
{
    if (std::max(a.x, b.x) < box.min.x || std::min(a.x, b.x) > box.max.x || std::max(a.y, b.y) < box.min.y ||
        std::min(a.y, b.y) > box.max.y) {
        return false; // their boxes are apart
    }
    // The boxes meet: the line meets the box unless all four corners lie strictly on one side of it.
    // (A point, a == b, has every corner "on" its line: its box test above decides.)
    const std::array<model::Point, 4> corners = {box.min, model::Point{box.max.x, box.min.y}, box.max,
                                                 model::Point{box.min.x, box.max.y}};
    bool isAnyLeftOrOn = false;
    bool isAnyRightOrOn = false;
    for (const model::Point& corner : corners) {
        const Int128 side = Cross(a, b, corner);
        isAnyLeftOrOn = isAnyLeftOrOn || side >= 0;
        isAnyRightOrOn = isAnyRightOrOn || side <= 0;
    }
    return isAnyLeftOrOn && isAnyRightOrOn;
}

ScopedPowerLoops ScopePowerLoops(const model::Board& board, const PowerLoopsResult& all,
                                 const AnalysisScope& scope)
{
    ScopedPowerLoops scoped;
    PowerLoopsResult& kept = scoped.loops;
    for (std::size_t k = 0; k < all.hotSpecs.size(); ++k) {
        if (!IsLoopInScope(board, scope, HotLoopPlace(board, all.hotSpecs[k], all.hot[k]))) {
            ++scoped.leftOut;
            continue;
        }
        scoped.keptHot.push_back(k);
        kept.hotSpecs.push_back(all.hotSpecs[k]);
        kept.hot.push_back(all.hot[k]);
        kept.switchNodeNm.push_back(all.switchNodeNm[k]);
        kept.switchTotalNm += all.switchNodeNm[k];
        if (const std::optional<MeasuredLoop>& loop = all.hot[k]) {
            kept.hotTotalNm += loop->length.totalNm;
        }
    }
    for (const MeasuredLoop& loop : all.decoupling) {
        if (!IsLoopInScope(board, scope, DecouplingPlace(board, loop))) {
            ++scoped.leftOut;
            continue;
        }
        kept.decoupling.push_back(loop);
        kept.decouplingTotalNm += loop.length.totalNm;
    }
    return scoped;
}

ScopedReturnPath ScopeReturnPath(const model::Board& board, ReturnPathResult all, const AnalysisScope& scope,
                                 const bool shouldListSlow)
{
    const NamedNets named = NamedNetsOf(board, scope);
    const auto gapInScope = [&](const GapCrossing& gap) {
        switch (scope.kind) {
        case AnalysisScope::Kind::k_Full:
            return true;
        case AnalysisScope::Kind::k_Region:
            return SegmentMeetsBox(gap.start, gap.middle, scope.region) ||
                   SegmentMeetsBox(gap.middle, gap.end, scope.region);
        case AnalysisScope::Kind::k_Items: {
            std::vector<model::NetIndex> others = gap.planeNets;
            if (gap.farPlane) {
                others.push_back(gap.farPlane->net);
            }
            return IsNetNamed(named, gap.net, others);
        }
        }
        return true; // not reached
    };
    const auto changeInScope = [&](const LayerChange& change) {
        switch (scope.kind) {
        case AnalysisScope::Kind::k_Full:
            return true;
        case AnalysisScope::Kind::k_Region:
            return IsInBox(change.at, scope.region);
        case AnalysisScope::Kind::k_Items: {
            const std::array<model::NetIndex, 2> planes = {change.fromPlaneNet, change.toPlaneNet};
            return IsNetNamed(named, change.net, planes);
        }
        }
        return true; // not reached
    };
    ScopedReturnPath scoped;
    const std::size_t total = all.gaps.size() + all.layerChanges.size();
    std::erase_if(all.gaps, [&](const GapCrossing& gap) { return !gapInScope(gap); });
    std::erase_if(all.layerChanges, [&](const LayerChange& change) { return !changeInScope(change); });
    scoped.gapsInScope = all.gaps.size();
    scoped.changesInScope = all.layerChanges.size();
    scoped.gapsWithFarPlane = static_cast<std::size_t>(
        std::ranges::count_if(all.gaps, [](const GapCrossing& gap) { return gap.farPlane.has_value(); }));
    scoped.leftOut = total - scoped.gapsInScope - scoped.changesInScope;
    // Likely fast first; each group keeps the check's order (worst first).
    std::ranges::stable_partition(all.gaps,
                                  [](const GapCrossing& gap) { return gap.likelyFast.has_value(); });
    std::ranges::stable_partition(all.layerChanges,
                                  [](const LayerChange& change) { return change.likelyFast.has_value(); });
    if (!shouldListSlow) {
        CountSlowNotNamed(named, scope.kind == AnalysisScope::Kind::k_Items, all, scoped);
    }
    scoped.result = std::move(all);
    return scoped;
}

ScopedTooThin ScopeTooThin(const model::Board& board, const model::Copper& copper, TooThinResult all,
                           std::vector<SwitchNodeTracks> switchNodes, const AnalysisScope& scope)
{
    ScopedTooThin scoped;
    if (scope.kind == AnalysisScope::Kind::k_Full) {
        scoped.result = std::move(all);
        scoped.switchNodes = std::move(switchNodes);
        return scoped;
    }
    const NamedNets named = NamedNetsOf(board, scope);
    const std::vector<std::pair<std::uint32_t, std::int32_t>> inRegion =
        scope.kind == AnalysisScope::Kind::k_Region ? TracksMeetingBox(copper, scope.region)
                                                    : std::vector<std::pair<std::uint32_t, std::int32_t>>();
    const auto netInScope = [&](const model::NetIndex net, const std::optional<std::int32_t> layer) {
        return scope.kind == AnalysisScope::Kind::k_Region ? HasTrackOn(inRegion, net, layer)
                                                           : IsNetNamed(named, net, {});
    };
    TooThinResult& kept = all; // kept in place: what the scope leaves out is erased
    const std::size_t before = kept.checks.size();
    std::erase_if(kept.checks,
                  [&](const LayerWidthCheck& check) { return !netInScope(check.net, check.layer); });
    scoped.leftOut = before - kept.checks.size();
    kept.tooThinCount = 0;
    kept.coveredCount = 0;
    kept.wideEnoughCount = 0;
    kept.notCheckedCount = 0;
    for (const LayerWidthCheck& check : kept.checks) {
        switch (check.verdict) {
        case WidthVerdict::k_TooThin:
            ++kept.tooThinCount;
            break;
        case WidthVerdict::k_CoveredNotJudged:
            ++kept.coveredCount;
            break;
        case WidthVerdict::k_WideEnough:
            ++kept.wideEnoughCount;
            break;
        case WidthVerdict::k_NotChecked:
            ++kept.notCheckedCount;
            break;
        }
    }
    std::erase_if(kept.netsWithNoCurrent,
                  [&](const model::NetIndex net) { return !netInScope(net, std::nullopt); });
    // A switch node: its net's tracks (a region) or its net (items: the chip and the inductor have a pad on
    // it); in a region also its net's pads.
    std::erase_if(switchNodes, [&](const SwitchNodeTracks& node) {
        const bool isPadInRegion =
            scope.kind == AnalysisScope::Kind::k_Region &&
            std::ranges::any_of(board.GetNetPads(node.net), [&](const std::uint32_t pad) {
                return IsInBox(board.GetBoardPosition({pad}), scope.region);
            });
        return !netInScope(node.net, std::nullopt) && !isPadInRegion;
    });
    scoped.result = std::move(kept);
    scoped.switchNodes = std::move(switchNodes);
    return scoped;
}

} // namespace perfboard::analysis
