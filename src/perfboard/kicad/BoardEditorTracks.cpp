// License: GPL-3.0-or-later (links KiCad).
//
// BoardEditor's tracks as plain data (M7-T3, BACKLOG B84 part 2). ListTracks reads the board's tracks, arcs
// and vias as TrackData; ImportTracks takes TrackData in as one routing edit, the way ImportRouting takes a
// session in (both go through ImportStaged, BoardEditorRouting.cpp): one commit with engine IDs, the removed
// items kept as text, the zones refilled. RestoreRouting undoes it exactly. Our router (Loom) hands its
// tracks over this way, with no Specctra file in between (ADR-0020).
// CountStackedVias (M7b-T4) counts the vias whose hole overlaps a via hole of their own net, for a route's
// report.
//
// The board items are made with KiCad's own setters, as KiCad's PNS interface makes them
// (PNS_KICAD_IFACE::createBoardItem, pns_kicad_iface.cpp): width, layer and net for tracks and arcs;
// position, one width on every layer, drill, net, through type, layer pair and the "free" flag for vias.
// Everything else is KiCad's default for a new item (solder mask, tenting, copper on unused layers, the
// board's via protection), and ListTracks refuses an item where any of those comes out otherwise: what it
// reads is all the item is.

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/RecordingCommit.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <algorithm>
#include <board.h>
#include <board_commit.h>
#include <board_design_settings.h>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <geometry/shape_arc.h>
#include <layer_ids.h>
#include <lset.h>
#include <map>
#include <memory>
#include <netinfo.h>
#include <padstack.h>
#include <pcb_track.h>
#include <string>
#include <vector>

namespace perfboard::kicad {

namespace {

// A via's hole as CountStackedVias compares it: centre, drill radius, copper layers.
struct ViaHole
{
    VECTOR2I centre;
    std::int64_t radius = 0;
    LSET layers;
};

// Whether two via holes overlap (centres nearer than the two radii added up; the same centre always) and
// share a copper layer: like KiCad's own check (drc_test_provider_hole_to_hole.cpp), a blind and a buried via
// that share no layer don't count.
bool HolesOverlap(const ViaHole& a, const ViaHole& b)
{
    if ((a.layers & b.layers).none()) {
        return false;
    }
    const std::int64_t reach = a.radius + b.radius;
    const std::int64_t dx = std::abs(static_cast<std::int64_t>(a.centre.x) - b.centre.x);
    const std::int64_t dy = std::abs(static_cast<std::int64_t>(a.centre.y) - b.centre.y);
    if (dx == 0 && dy == 0) {
        return true;
    }
    return dx < reach && dy < reach &&
           (dx * dx) + (dy * dy) < reach * reach; // small numbers here: no overflow
}

PointNm PointOf(const VECTOR2I& point)
{
    return {core::Nm{point.x}, core::Nm{point.y}};
}

// Only called after the range check, so both values fit KiCad's 32-bit coordinates.
VECTOR2I VectorOf(const PointNm& point)
{
    return {static_cast<int>(point.x.GetValue()), static_cast<int>(point.y.GetValue())};
}

std::string ItemName(const std::size_t index)
{
    return "track " + std::to_string(index) + ": ";
}

[[noreturn]] void Refuse(const core::ErrorCode code, const std::size_t index, const std::string& why)
{
    throw core::EngineException(code, ItemName(index) + why);
}

// True if a via's own fabrication options (IPC-4761 covering, plugging, capping, filling) come out other than
// the board's: a new via takes the board's (FROM_BOARD), so only a via whose choices resolve the same is
// read. KiCad writes "no" for these on many boards; that is the board's choice too unless the board's
// settings say yes.
bool HasOwnProtection(const PCB_VIA& via, const BOARD_DESIGN_SETTINGS& settings)
{
    const auto differs = [](const bool isOnBoard, const auto resolved, const auto on) {
        return (resolved == on) != isOnBoard;
    };
    return differs(settings.m_CoverViasFront, via.ResolveFrontCoveringMode(), COVERING_MODE::COVERED) ||
           differs(settings.m_CoverViasBack, via.ResolveBackCoveringMode(), COVERING_MODE::COVERED) ||
           differs(settings.m_PlugViasFront, via.ResolveFrontPluggingMode(), PLUGGING_MODE::PLUGGED) ||
           differs(settings.m_PlugViasBack, via.ResolveBackPluggingMode(), PLUGGING_MODE::PLUGGED) ||
           differs(settings.m_CapVias, via.ResolveCappingMode(), CAPPING_MODE::CAPPED) ||
           differs(settings.m_FillVias, via.ResolveFillingMode(), FILLING_MODE::FILLED);
}

// Why `track` can't be read as TrackData (it holds only what a router makes), or "" if it can.
std::string Unreadable(const PCB_TRACK& track, const BOARD_DESIGN_SETTINGS& settings)
{
    if (track.Type() != PCB_VIA_T) {
        return track.HasSolderMask() || track.GetLocalSolderMaskMargin().has_value()
                   ? "it has a solder mask opening"
                   : "";
    }
    // The type is checked first, as KiCad does (CODING_STANDARD §9.1).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
    const auto& via = static_cast<const PCB_VIA&>(track);
    if (via.GetViaType() != VIATYPE::THROUGH) {
        return "it isn't a through via";
    }
    if (via.Padstack().Mode() != PADSTACK::MODE::NORMAL) {
        return "its copper differs between layers";
    }
    if (via.Padstack().UnconnectedLayerMode() != UNCONNECTED_LAYER_MODE::KEEP_ALL) {
        return "it leaves out its copper on unused layers";
    }
    if (via.GetSecondaryDrillSize().has_value() || via.GetFrontPostMachining().has_value() ||
        via.GetBackPostMachining().has_value()) {
        return "it is drilled twice or post-machined";
    }
    if (via.GetFrontTentingMode() != TENTING_MODE::FROM_BOARD ||
        via.GetBackTentingMode() != TENTING_MODE::FROM_BOARD) {
        return "it has its own tenting";
    }
    if (HasOwnProtection(via, settings)) {
        return "it has its own covering, plugging, capping or filling";
    }
    return "";
}

// One board track, arc or via as plain data. KiCad's own idiom: the type is read with Type(), then
// static_cast (CODING_STANDARD §9.1).
TrackData ToTrackData(const PCB_TRACK& track, const BOARD_DESIGN_SETTINGS& settings)
{
    if (const std::string why = Unreadable(track, settings); !why.empty()) {
        throw core::EngineException(core::ErrorCode::k_OutOfRange,
                                    "item " + IdText(track.m_Uuid) + " can't be read as plain data: " + why);
    }
    TrackData data;
    data.net = ToText(track.GetNetname());
    data.layer = static_cast<std::int32_t>(track.GetLayer());
    data.endLayer = data.layer;
    data.start = PointOf(track.GetStart());
    data.end = PointOf(track.GetEnd());
    data.isLocked = track.IsLocked();
    // NOLINTBEGIN(cppcoreguidelines-pro-type-static-cast-downcast): the type is checked first, as KiCad does.
    switch (track.Type()) {
    case PCB_ARC_T:
        data.kind = TrackKind::k_Arc;
        data.mid = PointOf(static_cast<const PCB_ARC&>(track).GetMid());
        data.width = core::Nm{track.GetWidth()};
        return data;
    case PCB_VIA_T: {
        const auto& via = static_cast<const PCB_VIA&>(track);
        data.kind = TrackKind::k_Via;
        data.layer = static_cast<std::int32_t>(via.TopLayer());
        data.endLayer = static_cast<std::int32_t>(via.BottomLayer());
        data.end = data.start;
        data.width =
            core::Nm{via.GetWidth(PADSTACK::ALL_LAYERS)}; // a via's width needs a layer (pcb_track.cpp)
        data.drill = core::Nm{via.GetDrillValue()};
        data.isFree = via.GetIsFree();
        return data;
    }
    default:
        data.kind = TrackKind::k_Segment;
        data.width = core::Nm{track.GetWidth()};
        return data;
    }
    // NOLINTEND(cppcoreguidelines-pro-type-static-cast-downcast)
}

bool IsOrigin(const PointNm& point)
{
    return point.x.GetValue() == 0 && point.y.GetValue() == 0;
}

// The layers, the points and the sizes of one item: within the board and KiCad's 32-bit range.
void CheckLayersPointsSizes(const TrackData& track, const std::size_t index, const LSET& copperLayers)
{
    for (const std::int32_t layer : {track.layer, track.endLayer}) {
        if (layer < 0 || layer >= PCB_LAYER_ID_COUNT ||
            !copperLayers.Contains(static_cast<PCB_LAYER_ID>(layer))) {
            Refuse(core::ErrorCode::k_OutOfRange, index,
                   "layer " + std::to_string(layer) + " isn't one of the board's copper layers");
        }
    }
    const std::int64_t limit = BoardEditor::k_maxReachNm.GetValue();
    const std::string limitMm = std::to_string(limit / core::k_nmPerMm) + " mm";
    for (const PointNm& point : {track.start, track.mid, track.end}) {
        if (std::llabs(point.x.GetValue()) > limit || std::llabs(point.y.GetValue()) > limit) {
            Refuse(core::ErrorCode::k_OutOfRange, index,
                   "a point is more than " + limitMm + " from the origin");
        }
    }
    if (track.width.GetValue() <= 0) {
        Refuse(core::ErrorCode::k_InvalidArgument, index, "the width must be positive");
    }
    if (track.width.GetValue() > limit || track.drill.GetValue() > limit) {
        Refuse(core::ErrorCode::k_OutOfRange, index, "a width or drill is over " + limitMm);
    }
    if (track.isLocked) {
        Refuse(core::ErrorCode::k_InvalidArgument, index, "ImportTracks makes unlocked copper only");
    }
}

// An arc's three points must lie on a circle whose centre KiCad can hold. The points are kept within 1,000 mm
// of the start, so the products below stay under 10^18 (int64 holds 9.2 * 10^18).
void CheckArc(const TrackData& track, const std::size_t index)
{
    constexpr std::int64_t k_maxSpanNm = 1'000 * core::k_nmPerMm;
    const std::int64_t bx = track.mid.x.GetValue() - track.start.x.GetValue();
    const std::int64_t by = track.mid.y.GetValue() - track.start.y.GetValue();
    const std::int64_t cx = track.end.x.GetValue() - track.start.x.GetValue();
    const std::int64_t cy = track.end.y.GetValue() - track.start.y.GetValue();
    if (std::llabs(bx) > k_maxSpanNm || std::llabs(by) > k_maxSpanNm || std::llabs(cx) > k_maxSpanNm ||
        std::llabs(cy) > k_maxSpanNm) {
        Refuse(core::ErrorCode::k_OutOfRange, index, "an arc's points must be within 1000 mm of each other");
    }
    const std::int64_t twiceArea = (bx * cy) - (by * cx); // 0 when the three points lie on one line
    if (twiceArea == 0) {
        Refuse(core::ErrorCode::k_InvalidArgument, index, "an arc's three points must make a circle");
    }
    // The circle's centre, from the start (the circumcentre formula, in double: only its size is judged).
    const double b2 = (static_cast<double>(bx) * static_cast<double>(bx)) +
                      (static_cast<double>(by) * static_cast<double>(by));
    const double c2 = (static_cast<double>(cx) * static_cast<double>(cx)) +
                      (static_cast<double>(cy) * static_cast<double>(cy));
    const double d = 2.0 * static_cast<double>(twiceArea);
    const double centreX = static_cast<double>(track.start.x.GetValue()) +
                           (((static_cast<double>(cy) * b2) - (static_cast<double>(by) * c2)) / d);
    const double centreY = static_cast<double>(track.start.y.GetValue()) +
                           (((static_cast<double>(bx) * c2) - (static_cast<double>(cx) * b2)) / d);
    const auto limit = static_cast<double>(BoardEditor::k_maxReachNm.GetValue());
    if (std::abs(centreX) > limit || std::abs(centreY) > limit) {
        Refuse(core::ErrorCode::k_OutOfRange, index,
               "an arc is so nearly straight that its centre is out of range");
    }
}

// What each kind needs, and that the fields a kind doesn't use are empty. Throws as ImportTracks says.
void CheckKind(const TrackData& track, const std::size_t index)
{
    if (track.kind == TrackKind::k_Via) {
        if (track.layer != F_Cu || track.endLayer != B_Cu) {
            Refuse(core::ErrorCode::k_InvalidArgument, index, "a via must go from F.Cu to B.Cu");
        }
        if (track.end != track.start || !IsOrigin(track.mid)) {
            Refuse(core::ErrorCode::k_InvalidArgument, index,
                   "a via's end must be its start, and it has no middle");
        }
        if (track.drill.GetValue() <= 0 || track.drill.GetValue() >= track.width.GetValue()) {
            Refuse(core::ErrorCode::k_InvalidArgument, index,
                   "a via's drill must be positive and smaller than its diameter");
        }
        return;
    }
    if (track.endLayer != track.layer) {
        Refuse(core::ErrorCode::k_InvalidArgument, index, "a track's end layer must be its layer");
    }
    if (track.drill.GetValue() != 0 || track.isFree) {
        Refuse(core::ErrorCode::k_InvalidArgument, index, "only a via has a drill or is free");
    }
    if (track.kind == TrackKind::k_Arc) {
        CheckArc(track, index);
        return;
    }
    if (!IsOrigin(track.mid)) {
        Refuse(core::ErrorCode::k_InvalidArgument, index, "a segment has no middle point");
    }
    if (track.start == track.end) {
        Refuse(core::ErrorCode::k_InvalidArgument, index, "a segment must have a length");
    }
}

// The board item for one checked TrackData, with KiCad's own setters (see the top of this file).
std::unique_ptr<PCB_TRACK> MakeItem(BOARD& board, const TrackData& track, NETINFO_ITEM* net)
{
    switch (track.kind) {
    case TrackKind::k_Via: {
        auto via = std::make_unique<PCB_VIA>(&board);
        via->SetPosition(VectorOf(track.start));
        via->SetWidth(PADSTACK::ALL_LAYERS, static_cast<int>(track.width.GetValue()));
        via->SetDrill(static_cast<int>(track.drill.GetValue()));
        via->SetNet(net);
        via->SetViaType(VIATYPE::THROUGH); // before SetLayerPair, as KiCad does
        via->SetLayerPair(F_Cu, B_Cu);
        via->SetIsFree(track.isFree);
        return via;
    }
    case TrackKind::k_Arc: {
        const SHAPE_ARC shape(VectorOf(track.start), VectorOf(track.mid), VectorOf(track.end),
                              static_cast<int>(track.width.GetValue()));
        auto arc = std::make_unique<PCB_ARC>(&board, &shape);
        arc->SetWidth(static_cast<int>(track.width.GetValue()));
        arc->SetLayer(static_cast<PCB_LAYER_ID>(track.layer));
        arc->SetNet(net);
        return arc;
    }
    case TrackKind::k_Segment:
        break;
    }
    auto segment = std::make_unique<PCB_TRACK>(&board);
    segment->SetStart(VectorOf(track.start));
    segment->SetEnd(VectorOf(track.end));
    segment->SetWidth(static_cast<int>(track.width.GetValue()));
    segment->SetLayer(static_cast<PCB_LAYER_ID>(track.layer));
    segment->SetNet(net);
    return segment;
}

} // namespace

std::string KicadLayerName(const std::int32_t layer)
{
    return ToText(LSET::Name(static_cast<PCB_LAYER_ID>(layer)));
}

std::vector<TrackData> BoardEditor::ListTracks() const
{
    std::vector<TrackData> tracks;
    tracks.reserve(m_board->Tracks().size());
    const BOARD_DESIGN_SETTINGS& settings = m_board->GetDesignSettings();
    for (const PCB_TRACK* track : m_board->Tracks()) {
        tracks.push_back(ToTrackData(*track, settings));
    }
    return tracks;
}

std::int64_t BoardEditor::CountStackedVias() const
{
    std::map<int, std::vector<ViaHole>> byNet; // each net's via holes so far, in board order
    std::int64_t stacked = 0;
    for (const PCB_TRACK* track : m_board->Tracks()) {
        if (track->Type() != PCB_VIA_T) {
            continue;
        }
        // The type is checked first, as KiCad does (CODING_STANDARD §9.1).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
        const auto& via = static_cast<const PCB_VIA&>(*track);
        const ViaHole hole{via.GetPosition(), via.GetDrillValue() / 2, via.GetLayerSet() & LSET::AllCuMask()};
        std::vector<ViaHole>& earlier = byNet[via.GetNetCode()];
        if (std::ranges::any_of(earlier, [&](const ViaHole& other) { return HolesOverlap(hole, other); })) {
            ++stacked;
        }
        earlier.push_back(hole);
    }
    return stacked;
}

RoutingResult BoardEditor::ImportTracks(const std::vector<TrackData>& tracks,
                                        const std::uint64_t loadFingerprint, const std::uint64_t revision,
                                        const ExistingTracks existing)
{
    CheckUsable();
    // Every item checked before anything is made or staged: a bad one changes nothing (not even KiCad's
    // item-ID generator, which making an item draws from).
    const LSET copperLayers = m_board->GetEnabledLayers() & LSET::AllCuMask();
    std::vector<NETINFO_ITEM*> nets;
    nets.reserve(tracks.size());
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        CheckLayersPointsSizes(tracks[i], i, copperLayers);
        CheckKind(tracks[i], i);
        NETINFO_ITEM* net = m_board->FindNet(wxString::FromUTF8(tracks[i].net));
        if (net == nullptr) {
            Refuse(core::ErrorCode::k_NotFound, i, "the board has no net '" + tracks[i].net + "'");
        }
        nets.push_back(net);
    }
    return ImportStaged(loadFingerprint, revision, [&](RecordingCommit& commit) {
        if (existing != ExistingTracks::k_Keep) {
            std::vector<PCB_TRACK*> unlocked;
            for (PCB_TRACK* track : m_board->Tracks()) {
                if (!track->IsLocked()) {
                    unlocked.push_back(track);
                }
            }
            for (PCB_TRACK* track : unlocked) {
                commit.Remove(track);
            }
        }
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            commit.Add(
                MakeItem(*m_board, tracks[i], nets[i]).release()); // the commit's board owns it from here
        }
    });
}

} // namespace perfboard::kicad
