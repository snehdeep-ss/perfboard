// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/ZoneTies.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kicad/KicadIds.hpp"

#include <advanced_config.h>
#include <algorithm>
#include <base_units.h>
#include <board.h>
#include <board_design_settings.h>
#include <drc/drc_engine.h>
#include <drc/drc_rule.h>
#include <geometry/shape_poly_set.h>
#include <lset.h>
#include <set>
#include <string>
#include <zone.h>

namespace perfboard::kicad {

namespace {

// The copper zones a refill fills (as ZoneFills' CopperZones, here for a const board).
bool IsFilledCopper(const ZONE& zone)
{
    return !zone.GetIsRuleArea() && zone.IsOnCopperLayer() && zone.GetNumCorners() > 2;
}

std::string NetText(const ZONE& zone)
{
    return zone.GetNetname().ToStdString();
}

// Whether `lower`'s fill must keep clear of `higher` on `layer`, as KiCad's zone fill knocks it out
// (ZONE_FILLER's knockout of a higher-priority zone of another net, zone_filler.cpp): the gap is the larger
// of the clearance and the physical clearance KiCad's DRC gives between the two (a rule that sets neither
// counts as -1, and a gap below 0 lets the zones meet: no knockout), plus KiCad's extra clearance
// (m_ExtraClearance). `higher`'s outline grown by that gap must meet `lower`'s outline. The outlines, not the
// fills: before a fill, the fill can only be smaller. NOLINTNEXTLINE(bugprone-easily-swappable-parameters):
// the pour that waits, then the one filled first, as KiCad's knockout takes them
bool KeepsClearOf(const BOARD& board, const ZONE& lower, const ZONE& higher, const PCB_LAYER_ID layer)
{
    const BOARD_DESIGN_SETTINGS& settings = board.GetDesignSettings();
    if (settings.m_DRCEngine == nullptr) {
        return false; // no rules read: the fill has no gap to keep either
    }
    int gap = -1;
    for (const DRC_CONSTRAINT_T type : {PHYSICAL_CLEARANCE_CONSTRAINT, CLEARANCE_CONSTRAINT}) {
        const DRC_CONSTRAINT constraint = settings.m_DRCEngine->EvalRules(type, &lower, &higher, layer);
        gap = std::max(gap, constraint.IsNull() ? -1 : constraint.GetValue().Min());
    }
    if (gap < 0) {
        return false;
    }
    gap += pcbIUScale.mmToIU(ADVANCED_CFG::GetCfg().m_ExtraClearance);
    if (!higher.GetBoundingBox().GetInflated(gap).Intersects(lower.GetBoundingBox())) {
        return false;
    }
    SHAPE_POLY_SET reach;
    higher.TransformSmoothedOutlineToPolygon(reach, layer, gap, settings.m_MaxError, ERROR_OUTSIDE, nullptr);
    reach.BooleanIntersection(*lower.Outline());
    return !reach.IsEmpty();
}

} // namespace

std::vector<ZoneTie> FindZoneTies(const BOARD& board)
{
    std::vector<const ZONE*> zones;
    for (const ZONE* zone : board.Zones()) {
        if (IsFilledCopper(*zone)) {
            zones.push_back(zone);
        }
    }
    std::vector<ZoneTie> ties;
    for (std::size_t i = 0; i < zones.size(); ++i) {
        for (std::size_t j = i + 1; j < zones.size(); ++j) {
            const ZONE& first = *zones[i];
            const ZONE& second = *zones[j];
            if (first.SameNet(&second) || first.HigherPriority(&second) || second.HigherPriority(&first)) {
                continue;
            }
            const LSET shared = first.GetLayerSet() & second.GetLayerSet() & LSET::AllCuMask();
            for (const PCB_LAYER_ID layer : shared.Seq()) {
                ties.push_back({IdText(first.m_Uuid), IdText(second.m_Uuid), NetText(first), NetText(second),
                                board.GetLayerName(layer).ToStdString()});
            }
        }
    }
    return ties;
}

std::vector<PourOrder> FindPourOrdersChosenAtLoad(const BOARD& board,
                                                  const std::vector<std::string>& givenIds)
{
    const std::set<std::string> given(givenIds.begin(), givenIds.end());
    std::vector<const ZONE*> zones;
    for (const ZONE* zone : board.Zones()) {
        if (IsFilledCopper(*zone) && !zone->IsTeardropArea()) {
            zones.push_back(zone);
        }
    }
    std::vector<PourOrder> orders;
    for (std::size_t i = 0; i < zones.size(); ++i) {
        for (std::size_t j = i + 1; j < zones.size(); ++j) {
            const ZONE& a = *zones[i];
            const ZONE& b = *zones[j];
            if (a.SameNet(&b) || a.GetAssignedPriority() != b.GetAssignedPriority() ||
                (!given.contains(IdText(a.m_Uuid)) && !given.contains(IdText(b.m_Uuid)))) {
                continue;
            }
            const ZONE& first = a.HigherPriority(&b) ? a : b;
            const ZONE& second = &first == &a ? b : a;
            const LSET shared = a.GetLayerSet() & b.GetLayerSet() & LSET::AllCuMask();
            for (const PCB_LAYER_ID layer : shared.Seq()) {
                if (KeepsClearOf(board, second, first, layer)) {
                    orders.push_back(
                        {NetText(first), NetText(second), board.GetLayerName(layer).ToStdString()});
                }
            }
        }
    }
    return orders;
}

std::string ZoneTiesText(const std::vector<ZoneTie>& ties)
{
    std::string text;
    for (const ZoneTie& tie : ties) {
        text += (text.empty() ? "" : "; ") + tie.firstNet + " zone " + tie.firstId + " and " + tie.secondNet +
                " zone " + tie.secondId + " on " + tie.layer;
    }
    return text;
}

std::vector<ZoneIdFact> ListZoneIds(BOARD& board)
{
    std::vector<ZoneIdFact> facts;
    for (const ZONE* zone : board.Zones()) {
        facts.push_back({IdText(zone->m_Uuid), board.IsItemIndexedById(zone)});
    }
    return facts;
}

void CopyZoneIdForTest(BOARD& board, const std::size_t from, const std::size_t to)
{
    PB_PRECONDITION(from < board.Zones().size() && to < board.Zones().size(),
                    "CopyZoneIdForTest: no such zone");
    board.Zones()[to]->SetUuidDirect(board.Zones()[from]->m_Uuid);
}

} // namespace perfboard::kicad
