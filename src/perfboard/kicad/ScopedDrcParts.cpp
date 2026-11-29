// License: GPL-3.0-or-later (links KiCad).
//
// ScopedDrc's check of parts named (M5-T8b: RunDrc's items and region scope): which parts an ID or a box
// names, and the check of those parts where they stand. The check itself is ScopedDrc::Check (ScopedDrc.cpp).

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/ScopedDrc.hpp"
#include "perfboard/kicad/ScopedDrcView.hpp"

#include <algorithm>
#include <board.h>
#include <board_connected_item.h>
#include <board_item.h>
#include <cstddef>
#include <cstdint>
#include <drc/drc_item.h>
#include <footprint.h>
#include <kiid.h>
#include <limits>
#include <math/box2.h>
#include <math/vector2d.h>
#include <set>
#include <string>
#include <vector>

namespace perfboard::kicad {

namespace {

PointNm ToPointNm(const VECTOR2I& point)
{
    return {.x = core::Nm(point.x), .y = core::Nm(point.y)};
}

bool IsTrackOrVia(const KICAD_T type)
{
    return type == PCB_TRACE_T || type == PCB_ARC_T || type == PCB_VIA_T;
}

} // namespace

PartsFilter PartsFilterOf(const std::vector<FOOTPRINT*>& parts, const std::vector<std::string>& placeScope,
                          const std::set<int>& nets)
{
    PartsFilter filter{.ids = {placeScope.begin(), placeScope.end()}, .nets = nets};
    for (const FOOTPRINT* footprint : parts) {
        filter.ids.insert(IdText(footprint->m_Uuid));
        footprint->RunOnChildren(
            [&filter](const BOARD_ITEM* child) { filter.ids.insert(IdText(child->m_Uuid)); },
            RECURSE_MODE::RECURSE);
    }
    return filter;
}

bool IsKeptByParts(const BOARD& board, const DRC_ITEM& item, const PartsFilter& filter)
{
    const std::vector<KIID> ids = item.GetIDs();
    if (std::ranges::any_of(ids, [&filter](const KIID& id) { return filter.ids.contains(IdText(id)); })) {
        return true;
    }
    return item.GetErrorCode() == DRCE_UNCONNECTED_ITEMS &&
           std::ranges::any_of(ids, [&board, &filter](const KIID& id) {
               const BOARD_ITEM* found = board.ResolveItem(id, /* aAllowNullptrReturn */ true);
               if (found == nullptr || !found->IsConnected()) {
                   return false;
               }
               // IsConnected() checked above, KiCad's own test (§9.1).
               // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): checked above
               const auto* connected = static_cast<const BOARD_CONNECTED_ITEM*>(found);
               return filter.nets.contains(connected->GetNetCode());
           });
}

ScopedDrcResult ScopedDrc::RunOnParts(const std::vector<std::string>& partIds) const
{
    ScopedDrcEdit edit;
    for (const std::string& id : partIds) {
        edit.movedParts.push_back({.footprintId = id, .min = {}, .max = {}});
    }
    // Each part's box as it is now stands for its place before and after: the parts where they stand.
    const std::vector<FOOTPRINT*> parts = FindParts(*m_board, edit.movedParts);
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const BOX2I box = parts[i]->GetBoundingBox();
        edit.movedParts[i].min = ToPointNm(box.GetOrigin());
        edit.movedParts[i].max = ToPointNm(box.GetEnd());
    }
    return Check(edit, /* isPartsCheck */ true);
}

ScopeItem ScopedDrc::FindScopeItem(const std::string& id) const
{
    // KiCad gives a text it can't read a new random ID (KIID's constructor), and drawing one would move this
    // thread's ID generator (B447): only a well-formed ID is looked up.
    if (!IsWellFormedId(id)) {
        return {};
    }
    const BOARD_ITEM* item = m_board->ResolveItem(IdOf(id), /* aAllowNullptrReturn */ true);
    if (item == nullptr) {
        return {};
    }
    if (item->Type() == PCB_FOOTPRINT_T) {
        return {.kind = ScopeItemKind::k_Part, .partId = IdText(item->m_Uuid)};
    }
    if (IsTrackOrVia(item->Type())) {
        return {.kind = ScopeItemKind::k_TrackOrVia, .partId = {}};
    }
    if (const FOOTPRINT* footprint = item->GetParentFootprint()) {
        return {.kind = ScopeItemKind::k_Part, .partId = IdText(footprint->m_Uuid)};
    }
    return {.kind = ScopeItemKind::k_Other, .partId = {}};
}

std::vector<std::string> ScopedDrc::FindPartsMeeting(const PointNm& min, const PointNm& max) const
{
    PB_PRECONDITION(min.x <= max.x && min.y <= max.y, "ScopedDrc::FindPartsMeeting: min above max");
    // KiCad's coordinates are 32-bit: a box past them is clamped to them, which meets the same parts.
    const auto clamp = [](const core::Nm value) {
        return static_cast<int>(std::clamp<std::int64_t>(
            value.GetValue(), std::numeric_limits<int>::min() / 2, std::numeric_limits<int>::max() / 2));
    };
    const VECTOR2I origin(clamp(min.x), clamp(min.y));
    const VECTOR2I end(clamp(max.x), clamp(max.y));
    const BOX2I area(origin, end - origin);
    std::vector<std::string> ids;
    for (const FOOTPRINT* footprint : m_board->Footprints()) {
        if (footprint->GetBoundingBox().Intersects(area)) {
            ids.push_back(IdText(footprint->m_Uuid));
        }
    }
    std::ranges::sort(ids);
    return ids;
}

} // namespace perfboard::kicad
