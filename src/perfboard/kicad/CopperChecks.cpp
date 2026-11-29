// CheckCopper (CopperChecks.hpp): the copper read from a board against KiCad's own answers, item by item.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/CopperChecks.hpp"

#include "perfboard/kicad/CopperItems.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/PartFrame.hpp"

#include <algorithm>
#include <board.h>
#include <board_design_settings.h>
#include <board_stackup_manager/board_stackup.h>
#include <cmath>
#include <connectivity/connectivity_algo.h>
#include <connectivity/connectivity_data.h>
#include <connectivity/connectivity_items.h>
#include <cstdint>
#include <footprint.h>
#include <format>
#include <geometry/shape_arc.h>
#include <geometry/shape_poly_set.h>
#include <layer_ids.h>
#include <lset.h>
#include <map>
#include <memory>
#include <optional>
#include <pcb_track.h>
#include <ratsnest/ratsnest_data.h>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <zone.h>

namespace perfboard::kicad {

namespace {

constexpr std::size_t k_problemsKept = 20;
constexpr double k_lengthToleranceNm = 1.0;
constexpr double k_areaToleranceNm2 = 1e6;    // 1 µm²
constexpr double k_areaToleranceShare = 1e-6; // a millionth
constexpr double k_arcToleranceNm = 2.0;      // the rounding of KiCad's centre, radius and points

void Note(CopperCheck& check, std::string problem)
{
    if (check.problems.size() < k_problemsKept) {
        check.problems.push_back(std::move(problem));
    }
}

std::string Mm(const model::Point& p)
{
    return std::format("({:.6f}, {:.6f}) mm", static_cast<double>(p.x.GetValue()) / 1e6,
                       static_cast<double>(p.y.GetValue()) / 1e6);
}

// The index of an item equal to `item` in `items` (sorted by `key`), or nothing.
template <typename TItem, typename TKey>
std::optional<std::size_t> Find(const std::span<const TItem> items, const TItem& item, const TKey& key)
{
    const auto [first, last] = std::ranges::equal_range(items, key(item), {}, key);
    const auto found = std::find(first, last, item);
    if (found == last) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(found - items.begin());
}

// The board's tracks, arcs and vias found in the copper, each length against KiCad's; the counts equal.
void CheckItems(const BOARD& board, const model::Copper& copper, const CopperNets& nets, CopperCheck& check)
{
    std::int64_t segments = 0;
    std::int64_t arcs = 0;
    std::int64_t vias = 0;
    for (const PCB_TRACK* track : board.Tracks()) {
        std::optional<double> ours;
        bool isFound = false;
        if (track->Type() == PCB_VIA_T) {
            ++vias;
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked as KiCad does
            const model::CopperVia via = ViaOf(static_cast<const PCB_VIA&>(*track), nets);
            isFound = Find(copper.GetVias(), via, model::ViaOrder).has_value();
        } else if (track->Type() == PCB_ARC_T) {
            ++arcs;
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked as KiCad does
            const model::CopperArc arc = ArcOf(static_cast<const PCB_ARC&>(*track), nets);
            if (const std::optional<std::size_t> at = Find(copper.GetArcs(), arc, model::ArcOrder)) {
                isFound = true;
                ours = model::ArcLengthNm(copper.GetArcs()[*at]);
            }
        } else {
            ++segments;
            const model::CopperSegment segment = SegmentOf(*track, nets);
            if (const std::optional<std::size_t> at =
                    Find(copper.GetSegments(), segment, model::SegmentOrder)) {
                isFound = true;
                ours = static_cast<double>(model::SegmentLength(copper.GetSegments()[*at]).GetValue());
            }
        }
        if (!isFound) {
            ++check.itemMismatches;
            Note(check, std::format("a track or via at {} is not in the copper",
                                    Mm(ToModelPoint(track->GetStart()))));
        } else if (ours && std::abs(*ours - track->GetLength()) > k_lengthToleranceNm) {
            ++check.lengthMismatches;
            Note(check, std::format("a track at {}: length {:.3f} nm in the copper, {:.3f} nm in KiCad",
                                    Mm(ToModelPoint(track->GetStart())), *ours, track->GetLength()));
        }
    }
    const auto countsDiffer = [&check](const std::int64_t theirs, const std::size_t ours, const char* what) {
        if (theirs != static_cast<std::int64_t>(ours)) {
            check.itemMismatches += std::abs(theirs - static_cast<std::int64_t>(ours));
            Note(check, std::format("{}: {} in KiCad, {} in the copper", what, theirs, ours));
        }
    };
    countsDiffer(segments, copper.GetSegments().size(), "segments");
    countsDiffer(arcs, copper.GetArcs().size(), "arcs");
    countsDiffer(vias, copper.GetVias().size(), "vias");
}

// Each arc's polyline equal, point by point, to KiCad's own, its ends on the arc's circle and its middle
// points at the radius plus half KiCad's actual error (SHAPE_ARC::ConvertToPolyline puts them half the error
// band outside the arc, so the chords dip as far inside), each within 2 nm.
void CheckArcs(const BOARD& board, const model::Copper& copper, const CopperNets& nets, CopperCheck& check)
{
    const int maxError = board.GetDesignSettings().m_MaxError;
    for (const PCB_TRACK* track : board.Tracks()) {
        if (track->Type() != PCB_ARC_T) {
            continue;
        }
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked as KiCad does
        const auto& kicadArc = static_cast<const PCB_ARC&>(*track);
        const std::optional<std::size_t> at = Find(copper.GetArcs(), ArcOf(kicadArc, nets), model::ArcOrder);
        if (!at) {
            continue; // counted by CheckItems
        }
        int actualErrorNm = 0;
        const SHAPE_LINE_CHAIN theirs =
            SHAPE_ARC(kicadArc.GetStart(), kicadArc.GetMid(), kicadArc.GetEnd(), 0)
                .ConvertToPolyline(maxError, &actualErrorNm);
        const model::CopperArc& arc = copper.GetArcs()[*at];
        const std::span<const model::CompactPoint> line = copper.GetArcPolyline(*at);
        bool isKicads = static_cast<int>(line.size()) == theirs.PointCount();
        const auto centreXNm = static_cast<double>(arc.centre.x.GetValue());
        const auto centreYNm = static_cast<double>(arc.centre.y.GetValue());
        const double radiusNm = std::hypot(static_cast<double>(arc.start.x.GetValue()) - centreXNm,
                                           static_cast<double>(arc.start.y.GetValue()) - centreYNm);
        double worstNm = 0.0; // the point furthest from where KiCad's rule puts it
        for (std::size_t k = 0; k < line.size(); ++k) {
            isKicads = isKicads && line[k].ToPoint() == ToModelPoint(theirs.CPoint(static_cast<int>(k)));
            const bool isEnd = k == 0 || k + 1 == line.size();
            const double expectedNm = radiusNm + (isEnd ? 0.0 : actualErrorNm / 2.0);
            worstNm = std::max(
                worstNm, std::abs(std::hypot(line[k].xNm - centreXNm, line[k].yNm - centreYNm) - expectedNm));
        }
        check.largestArcOffNm = std::max(check.largestArcOffNm, worstNm);
        const bool isOnEnds =
            line.size() >= 2 && line.front().ToPoint() == arc.start && line.back().ToPoint() == arc.end;
        if (!isKicads || !isOnEnds || worstNm > k_arcToleranceNm) {
            ++check.arcMismatches;
            Note(check,
                 std::format("the arc from {} to {} (radius {:.0f} nm, {} points): {}, {}, {:.1f} nm off "
                             "KiCad's rule at most",
                             Mm(arc.start), Mm(arc.end), radiusNm, line.size(),
                             isKicads ? "KiCad's polyline" : "NOT KiCad's polyline",
                             isOnEnds ? "on its ends" : "NOT on its ends", worstNm));
        }
    }
}

void CheckVias(const BOARD& board, const model::Copper& copper, const CopperNets& nets, CopperCheck& check)
{
    for (const PCB_TRACK* track : board.Tracks()) {
        if (track->Type() != PCB_VIA_T) {
            continue;
        }
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked as KiCad does
        const auto& via = static_cast<const PCB_VIA&>(*track);
        const std::optional<std::size_t> at = Find(copper.GetVias(), ViaOf(via, nets), model::ViaOrder);
        if (!at) {
            continue; // counted by CheckItems
        }
        std::vector<std::int32_t> ours = model::ViaLayers(copper.GetStackupConst(), copper.GetVias()[*at]);
        std::vector<std::int32_t> theirs;
        for (const PCB_LAYER_ID layer : via.GetLayerSet().CuStack()) {
            theirs.push_back(static_cast<std::int32_t>(layer));
        }
        std::ranges::sort(ours);
        std::ranges::sort(theirs);
        if (ours != theirs) {
            ++check.viaLayerMismatches;
            Note(check, std::format("the via at {}: on {} copper layers by the stackup, {} in KiCad",
                                    Mm(ToModelPoint(via.GetPosition())), ours.size(), theirs.size()));
        }
    }
}

using FillsByZoneLayer = std::map<std::pair<std::string, std::int32_t>, const model::CopperFill*>;

// The copper's fills by zone name (KiCad's ID, or "<ID>#2" ...: ForEachCopperZone) and layer.
FillsByZoneLayer FillsByZone(const model::Copper& copper)
{
    FillsByZoneLayer fills;
    for (const model::CopperFill& fill : copper.GetFills()) {
        fills.emplace(std::pair(copper.GetZones()[fill.zone].id, fill.layer), &fill);
    }
    return fills;
}

// What a cluster's fill item is looked up by: the copper's fills by zone name and layer, and each KiCad
// zone's name in the copper.
struct FillLookup
{
    FillsByZoneLayer byZoneLayer;
    std::map<const ZONE*, std::string> names;
};

// Every point of a ring equal to KiCad's, in KiCad's order.
bool IsSameRing(const std::span<const model::CompactPoint> ours, const SHAPE_LINE_CHAIN& theirs)
{
    if (static_cast<int>(ours.size()) != theirs.PointCount()) {
        return false;
    }
    for (std::size_t k = 0; k < ours.size(); ++k) {
        if (ours[k].ToPoint() != ToModelPoint(theirs.CPoint(static_cast<int>(k)))) {
            return false;
        }
    }
    return true;
}

// The same polygons and rings, every point KiCad's, each polygon's box KiCad's box of its outline, and its
// area within 1 µm² or a millionth of KiCad's.
bool IsSameFill(const model::Copper& copper, const model::CopperFill& fill, const SHAPE_POLY_SET& theirs)
{
    if (static_cast<std::int64_t>(fill.polygonCount) != theirs.OutlineCount()) {
        return false;
    }
    const std::span<const model::FillPolygon> polygons = copper.GetFillPolygons(fill);
    for (int i = 0; i < theirs.OutlineCount(); ++i) {
        const model::FillPolygon& polygon = polygons[static_cast<std::size_t>(i)];
        if (static_cast<std::int64_t>(polygon.ringCount) != 1 + theirs.HoleCount(i)) {
            return false;
        }
        const BOX2I box = theirs.COutline(i).BBox();
        if (polygon.box != model::Box{ToModelPoint(box.GetOrigin()), ToModelPoint(box.GetEnd())}) {
            return false;
        }
        double areaNm2 = 0.0; // KiCad's: the outline's less the holes'
        for (std::uint32_t r = 0; r < polygon.ringCount; ++r) {
            const SHAPE_LINE_CHAIN& ring =
                r == 0 ? theirs.COutline(i) : theirs.CHole(i, static_cast<int>(r) - 1);
            areaNm2 += r == 0 ? ring.Area(true) : -ring.Area(true);
            if (!IsSameRing(copper.GetRing(polygon.firstRing + r), ring)) {
                return false;
            }
        }
        const double oursNm2 = model::PolygonAreaNm2(copper, polygon);
        if (std::abs(oursNm2 - areaNm2) >
            std::max(k_areaToleranceNm2, k_areaToleranceShare * std::abs(areaNm2))) {
            return false;
        }
    }
    return true;
}

// Every copper zone's fill on each layer, the board's and the footprints', against the copper's.
void CheckFills(const BOARD& board, const model::Copper& copper, CopperCheck& check)
{
    const auto fills = FillsByZone(copper);
    std::size_t theirCount = 0;
    check.zonesRenamed = ForEachCopperZone(board, [&](const ZONE& zone, const std::string& name) {
        for (const PCB_LAYER_ID layer : zone.GetLayerSet().CuStack()) {
            if (!zone.HasFilledPolysForLayer(layer) || zone.GetFilledPolysList(layer)->OutlineCount() == 0) {
                continue;
            }
            ++theirCount;
            const auto found = fills.find({name, static_cast<std::int32_t>(layer)});
            if (found == fills.end() ||
                !IsSameFill(copper, *found->second, *zone.GetFilledPolysList(layer))) {
                ++check.fillMismatches;
                Note(check, std::format("zone {} ('{}') on layer {}: its fill differs from KiCad's", name,
                                        ToText(zone.GetZoneName()), static_cast<int>(layer)));
            }
        }
    });
    if (theirCount != copper.GetFills().size()) {
        check.fillMismatches += std::abs(static_cast<std::int64_t>(theirCount) -
                                         static_cast<std::int64_t>(copper.GetFills().size()));
        Note(check,
             std::format("fills: {} in KiCad, {} in the copper", theirCount, copper.GetFills().size()));
    }
    for (const model::CopperFill& fill : copper.GetFills()) {
        for (const model::FillPolygon& polygon : copper.GetFillPolygons(fill)) {
            check.ringsBeyondFirst += polygon.ringCount - 1;
        }
    }
}

void CheckStackup(const BOARD& board, const model::Copper& copper, CopperCheck& check)
{
    const model::Stackup& ours = copper.GetStackupConst();
    const LSEQ cuStack = board.GetEnabledLayers().CuStack();
    const std::vector<std::int32_t> boardLayers(cuStack.begin(), cuStack.end());
    std::vector<std::int32_t> stackLayers;
    stackLayers.reserve(ours.layers.size());
    for (const model::StackLayer& layer : ours.layers) {
        stackLayers.push_back(layer.number);
    }
    if (boardLayers != stackLayers) {
        ++check.stackupMismatches;
        Note(check, std::format("the stackup has {} copper layers, the board {} (or in another order)",
                                stackLayers.size(), boardLayers.size()));
        return;
    }
    const BOARD_STACKUP stack = FindStackupInUse(board).stack;
    for (std::size_t a = 0; a < stackLayers.size(); ++a) {
        for (std::size_t b = a + 1; b < stackLayers.size(); ++b) {
            ++check.layerPairs;
            const int theirs = stack.GetLayerDistance(ToLAYER_ID(stackLayers[a]), ToLAYER_ID(stackLayers[b]));
            const core::Nm mine = model::LayerDistance(ours, stackLayers[a], stackLayers[b]);
            if (mine.GetValue() != theirs) {
                ++check.stackupMismatches;
                Note(check, std::format("layers {} and {}: {} nm apart by the copper, {} nm by KiCad",
                                        ours.layers[a].name, ours.layers[b].name, mine.GetValue(), theirs));
            }
        }
    }
}

// One net's points for the tree: each with its island (its KiCad cluster).
struct NetPoints
{
    std::vector<model::Point> points;
    std::vector<std::uint32_t> islands;
    bool hasOtherCopper = false; // an item the copper doesn't hold gave its own anchors
};

// The anchors KiCad's ratsnest takes from one cluster item (RN_NET::AddCluster: every anchor; a fill
// polygon's first point only), from the copper where it holds the item; nothing where it doesn't (a pad is
// the Board's, a copper shape isn't held) or can't find it (counted by CheckItems or CheckFills).
std::optional<std::vector<model::Point>> CopperAnchors(const CN_ITEM& item, const model::Copper& copper,
                                                       const CopperNets& nets, const FillLookup& fills)
{
    const BOARD_CONNECTED_ITEM& parent = *item.Parent();
    // Each type is checked first, as KiCad does (CODING_STANDARD §9.1).
    // NOLINTBEGIN(cppcoreguidelines-pro-type-static-cast-downcast)
    if (parent.Type() == PCB_TRACE_T) {
        if (const auto at = Find(copper.GetSegments(), SegmentOf(static_cast<const PCB_TRACK&>(parent), nets),
                                 model::SegmentOrder)) {
            return std::vector{copper.GetSegments()[*at].start, copper.GetSegments()[*at].end};
        }
    } else if (parent.Type() == PCB_ARC_T) {
        if (const auto at =
                Find(copper.GetArcs(), ArcOf(static_cast<const PCB_ARC&>(parent), nets), model::ArcOrder)) {
            return std::vector{copper.GetArcs()[*at].start, copper.GetArcs()[*at].end};
        }
    } else if (parent.Type() == PCB_VIA_T) {
        if (const auto at =
                Find(copper.GetVias(), ViaOf(static_cast<const PCB_VIA&>(parent), nets), model::ViaOrder)) {
            return std::vector{copper.GetVias()[*at].at};
        }
    } else if (const auto* zoneLayer = dynamic_cast<const CN_ZONE_LAYER*>(&item)) {
        const auto name = fills.names.find(&static_cast<const ZONE&>(parent));
        const auto found =
            name == fills.names.end()
                ? fills.byZoneLayer.end()
                : fills.byZoneLayer.find({name->second, static_cast<std::int32_t>(zoneLayer->GetLayer())});
        const auto polygon = static_cast<std::size_t>(zoneLayer->SubpolyIndex());
        if (found != fills.byZoneLayer.end() && polygon < found->second->polygonCount) {
            const std::span<const model::CompactPoint> outline =
                copper.GetRing(copper.GetFillPolygons(*found->second)[polygon].firstRing);
            if (!outline.empty()) {
                return std::vector{outline.front().ToPoint()};
            }
        }
    }
    // NOLINTEND(cppcoreguidelines-pro-type-static-cast-downcast)
    return std::nullopt;
}

// One cluster item's anchors into its net's points, on `island`: the copper's where it holds the item, else
// KiCad's own (a pad's copper centre on each of its layers; an item the copper doesn't hold marks the net).
void AddAnchors(CN_ITEM& item, const std::uint32_t island, const model::Copper& copper,
                const CopperNets& nets, const FillLookup& fills, NetPoints& net)
{
    const bool isFill = dynamic_cast<const CN_ZONE_LAYER*>(&item) != nullptr;
    if (item.Anchors().empty()) {
        return; // KiCad's ratsnest takes nothing from it either
    }
    std::optional<std::vector<model::Point>> points = CopperAnchors(item, copper, nets, fills);
    if (!points) {
        const KICAD_T type = item.Parent()->Type();
        net.hasOtherCopper = net.hasOtherCopper || (!isFill && type != PCB_PAD_T && type != PCB_TRACE_T &&
                                                    type != PCB_ARC_T && type != PCB_VIA_T);
        points.emplace();
        for (const std::shared_ptr<CN_ANCHOR>& anchor : item.Anchors()) {
            points->push_back(ToModelPoint(anchor->Pos()));
            if (isFill) {
                break; // a fill polygon's first anchor only
            }
        }
    }
    for (const model::Point& p : *points) {
        net.points.push_back(p);
        net.islands.push_back(island);
    }
}

// Each net's points for the tree, by KiCad net code: KiCad's ratsnest clusters (read only), each cluster an
// island.
std::map<int, NetPoints> CollectNetPoints(const BOARD& board, CONNECTIVITY_DATA& connectivity,
                                          const model::Copper& copper, const CopperNets& nets)
{
    FillLookup fills{FillsByZone(copper), {}};
    static_cast<void>(ForEachCopperZone(
        board, [&fills](const ZONE& zone, const std::string& name) { fills.names.emplace(&zone, name); }));
    std::map<int, NetPoints> byNet;
    const CN_CONNECTIVITY_ALGO::CLUSTERS clusters =
        connectivity.GetConnectivityAlgo()->SearchClusters(CN_CONNECTIVITY_ALGO::CSM_RATSNEST);
    for (std::size_t c = 0; c < clusters.size(); ++c) {
        const std::shared_ptr<CN_CLUSTER>& cluster = clusters[c];
        // KiCad leaves out a pour's island that touches nothing
        // (CONNECTIVITY_DATA::internalRecalculateRatsnest).
        if (cluster->OriginNet() <= 0 || (cluster->IsOrphaned() && cluster->Size() == 1 &&
                                          dynamic_cast<CN_ZONE_LAYER*>(*cluster->begin()) != nullptr)) {
            continue;
        }
        NetPoints& net = byNet[cluster->OriginNet()];
        for (CN_ITEM* item : *cluster) {
            AddAnchors(*item, static_cast<std::uint32_t>(c), copper, nets, fills, net);
        }
    }
    return byNet;
}

// The model's net indices with a copper zone, and with tracks, arcs or vias.
struct NetKinds
{
    std::set<std::uint32_t> withZone;
    std::set<std::uint32_t> routed;
};

NetKinds KindsOfNets(const model::Copper& copper)
{
    NetKinds kinds;
    const auto add = [](std::set<std::uint32_t>& to, const std::optional<model::NetIndex>& net) {
        if (net) {
            to.insert(net->value);
        }
    };
    for (const model::CopperZone& zone : copper.GetZones()) {
        add(kinds.withZone, zone.net);
    }
    for (const model::CopperSegment& segment : copper.GetSegments()) {
        add(kinds.routed, segment.net);
    }
    for (const model::CopperArc& arc : copper.GetArcs()) {
        add(kinds.routed, arc.net);
    }
    for (const model::CopperVia& via : copper.GetVias()) {
        add(kinds.routed, via.net);
    }
    return kinds;
}

// One net's tree against KiCad's ratsnest length, counted by its kind.
void CompareNet(const std::string& name, const std::int64_t ours, const std::int64_t theirs,
                const bool hasZone, const bool isRouted, CopperCheck& check)
{
    if (hasZone) {
        ++check.zoneNets;
        check.zoneNetsEqual += ours == theirs ? 1 : 0;
        check.zoneNetsShorterInKicad += ours > theirs ? 1 : 0;
        if (ours < theirs) {
            ++check.netMismatches;
            Note(check,
                 std::format("net '{}' (with a zone): tree {} nm by the copper, shorter than KiCad's {} nm",
                             name, ours, theirs));
        }
        return;
    }
    check.routedNets += isRouted ? 1 : 0;
    if (ours == theirs) {
        check.routedNetsEqual += isRouted ? 1 : 0;
        return;
    }
    ++check.netMismatches;
    Note(check,
         std::format("net '{}': tree {} nm by the copper, {} nm in KiCad's ratsnest", name, ours, theirs));
}

// B56: each net's tree over KiCad's copper islands, from the copper, against KiCad's ratsnest.
void CheckNets(BOARD& board, const model::Board& model, const model::Copper& copper, const CopperNets& nets,
               CopperCheck& check)
{
    const std::shared_ptr<CONNECTIVITY_DATA> connectivity = board.GetConnectivity();
    connectivity->RecalculateRatsnest();
    std::map<int, NetPoints> byNet = CollectNetPoints(board, *connectivity, copper, nets);
    const NetKinds kinds = KindsOfNets(copper);
    const std::vector<std::string>& names = model.GetDesignConst().netNames;
    for (const NETINFO_ITEM* info : board.GetNetInfo()) {
        const int code = info->GetNetCode();
        const RN_NET* ratsnest = connectivity->GetRatsnestForNet(code);
        if (code <= 0 || ratsnest == nullptr) {
            continue;
        }
        ++check.netsChecked;
        const NetPoints& net = byNet[code];
        check.netsWithOtherCopper += net.hasOtherCopper ? 1 : 0;
        check.netsWithIslands +=
            std::set<std::uint32_t>(net.islands.begin(), net.islands.end()).size() > 1 ? 1 : 0;
        const std::string name = ToText(info->GetNetname());
        const auto index = static_cast<std::uint32_t>(std::ranges::lower_bound(names, name) - names.begin());
        CompareNet(name, model::IslandSpanningTreeLength(net.points, net.islands).GetValue(),
                   ratsnest->GetTotalAirlineLength(), kinds.withZone.contains(index),
                   kinds.routed.contains(index), check);
    }
}

// Per net (by name) and copper layer, the sum of width times length; per net, the vias' count, diameters and
// drills: one side read straight from KiCad's items, the other from the copper.
struct CopperSums
{
    std::map<std::pair<std::string, std::int32_t>, std::pair<double, double>> tracks; // sum, tolerance (nm²)
    std::map<std::string, std::tuple<std::int64_t, std::int64_t, std::int64_t>>
        vias; // count, diameters, drills
};

CopperSums SumsFromKicad(const BOARD& board)
{
    CopperSums sums;
    for (const PCB_TRACK* track : board.Tracks()) {
        const std::string net = track->GetNetCode() > 0 ? ToText(track->GetNetname()) : std::string();
        if (track->Type() == PCB_VIA_T) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked as KiCad does
            const auto& via = static_cast<const PCB_VIA&>(*track);
            auto& [count, diameters, drills] = sums.vias[net];
            ++count;
            diameters += via.GetWidth(via.TopLayer());
            drills += via.GetDrillValue();
        } else {
            auto& [sumNm2, toleranceNm2] = sums.tracks[{net, static_cast<std::int32_t>(track->GetLayer())}];
            sumNm2 += static_cast<double>(track->GetWidth()) * track->GetLength();
            toleranceNm2 += static_cast<double>(track->GetWidth()) * k_lengthToleranceNm;
        }
    }
    return sums;
}

CopperSums SumsFromCopper(const model::Board& model, const model::Copper& copper)
{
    const auto name = [&model](const std::optional<model::NetIndex>& net) {
        return net ? model.GetDesignConst().netNames[net->value] : std::string();
    };
    CopperSums sums;
    for (const model::CopperSegment& segment : copper.GetSegments()) {
        sums.tracks[{name(segment.net), segment.layer}].first +=
            static_cast<double>(segment.width.GetValue()) *
            static_cast<double>(model::SegmentLength(segment).GetValue());
    }
    for (const model::CopperArc& arc : copper.GetArcs()) {
        sums.tracks[{name(arc.net), arc.layer}].first +=
            static_cast<double>(arc.width.GetValue()) * model::ArcLengthNm(arc);
    }
    for (const model::CopperVia& via : copper.GetVias()) {
        auto& [count, diameters, drills] = sums.vias[name(via.net)];
        ++count;
        diameters += via.diameter.GetValue();
        drills += via.drill.GetValue();
    }
    return sums;
}

// What is only copied (model/Copper.hpp) checked a second way: the sums by net and layer.
void CheckSums(const BOARD& board, const model::Board& model, const model::Copper& copper, CopperCheck& check)
{
    const CopperSums theirs = SumsFromKicad(board);
    const CopperSums ours = SumsFromCopper(model, copper);
    for (const auto& [key, sum] : theirs.tracks) {
        const auto found = ours.tracks.find(key);
        const double oursNm2 = found == ours.tracks.end() ? 0.0 : found->second.first;
        if (std::abs(oursNm2 - sum.first) > sum.second + 1e-9 * std::abs(sum.first)) {
            ++check.sumMismatches;
            Note(check,
                 std::format(
                     "net '{}' on layer {}: width times length {:.0f} nm² in the copper, {:.0f} in KiCad",
                     key.first, key.second, oursNm2, sum.first));
        }
    }
    for (const auto& [key, sum] : ours.tracks) {
        check.sumMismatches += theirs.tracks.contains(key) ? 0 : 1;
    }
    if (theirs.vias != ours.vias) {
        for (const auto& [net, sum] : theirs.vias) {
            const auto found = ours.vias.find(net);
            if (found == ours.vias.end() || found->second != sum) {
                ++check.sumMismatches;
                Note(check,
                     std::format("net '{}': the vias' count, diameters or drills differ from KiCad's", net));
            }
        }
        check.sumMismatches += ours.vias.size() > theirs.vias.size() ? 1 : 0;
    }
}

} // namespace

CopperCheck CheckCopper(BOARD& board, const model::Board& model, const model::Copper& copper)
{
    const CopperNets nets(model);
    CopperCheck check;
    CheckItems(board, copper, nets, check);
    CheckSums(board, model, copper, check);
    CheckArcs(board, copper, nets, check);
    CheckVias(board, copper, nets, check);
    CheckFills(board, copper, check);
    CheckStackup(board, copper, check);
    CheckNets(board, model, copper, nets, check);
    return check;
}

} // namespace perfboard::kicad
