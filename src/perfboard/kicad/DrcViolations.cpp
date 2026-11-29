// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/DrcViolations.hpp"

#include "perfboard/kicad/FootprintLibraries.hpp"
#include "perfboard/kicad/KicadIds.hpp"

#include <algorithm>
#include <base_units.h>
#include <board.h>
#include <board_connected_item.h>
#include <board_design_settings.h>
#include <board_item.h>
#include <cstdint>
#include <cstdlib>
#include <drc/drc_engine.h>
#include <drc/drc_exclusion.h>
#include <drc/drc_item.h>
#include <drc/drc_rule.h>
#include <eda_units.h>
#include <footprint.h>
#include <functional>
#include <kiid.h>
#include <layer_ids.h>
#include <map>
#include <memory>
#include <optional>
#include <pcb_field.h>
#include <pcb_marker.h>
#include <string>
#include <units_provider.h>
#include <utility>
#include <vector>
#include <zone.h>

namespace perfboard::kicad {

namespace {

using ViolationItem = BoardInspector::ViolationItem;

// The footprint the item is or belongs to, or null.
const FOOTPRINT* FootprintOf(const BOARD_ITEM& item)
{
    if (item.Type() != PCB_FOOTPRINT_T) {
        return item.GetParentFootprint();
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad's Type() checked above (§9.1).
    return static_cast<const FOOTPRINT*>(&item);
}

// The item's net, or empty: KiCad's own test for an item that carries a net, then static_cast (§9.1). Net 0
// ("no net") has an empty name.
std::string NetOf(const BOARD_ITEM& item)
{
    if (!item.IsConnected()) {
        return {};
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): IsConnected() checked above.
    return ToText(static_cast<const BOARD_CONNECTED_ITEM&>(item).GetNetname());
}

// The finding's type, text, place and every item ID KiCad gives (none left out: a solder mask bridge has
// three), in ID order. Refdes, nets and part IDs stay empty: NameItems fills them. Reads only `item`, so it
// is safe on KiCad's DRC threads.
BoardInspector::DrcViolation MakeViolation(const DRC_ITEM& item, const VECTOR2I& pos, const int layer,
                                           const bool isError)
{
    BoardInspector::DrcViolation violation{.type = ToText(item.GetSettingsKey()),
                                           .message = ToText(item.GetErrorMessage(/* aTranslate */ false)),
                                           .isError = isError,
                                           .items = {},
                                           .xNm = pos.x,
                                           .yNm = pos.y,
                                           .layer = layer,
                                           .isExcluded = false,
                                           .exclusionComment = {},
                                           .uncheckedLibrary = {}};
    for (const KIID& id : item.GetIDs()) { // KiCad keeps "no item" in some places: left out
        if (id != niluuid) {
            violation.items.push_back({.id = IdText(id), .refdes = {}, .net = {}, .partId = {}});
        }
    }
    std::ranges::sort(violation.items, {}, &ViolationItem::id); // ID order (B188)
    return violation;
}

using ItemKind = BoardInspector::ItemKind;

// A zone's kind: a rule area, a teardrop, or any other zone (a pour, mostly).
ItemKind ZoneKind(const ZONE& zone)
{
    if (zone.GetIsRuleArea()) {
        return ItemKind::k_RuleArea;
    }
    return zone.IsTeardropArea() ? ItemKind::k_Teardrop : ItemKind::k_Zone;
}

// A part's field: its reference, its value, or another.
ItemKind FieldKind(const PCB_FIELD& field)
{
    if (field.IsReference()) {
        return ItemKind::k_ReferenceText;
    }
    return field.IsValue() ? ItemKind::k_ValueText : ItemKind::k_FootprintText;
}

// What `item` is, by KiCad's type (B723), then static_cast where a type needs a closer look (§9.1).
ItemKind KindOf(const BOARD_ITEM& item)
{
    switch (item.Type()) {
    case PCB_PAD_T:
        return ItemKind::k_Pad;
    case PCB_TRACE_T:
        return ItemKind::k_Track;
    case PCB_ARC_T:
        return ItemKind::k_ArcTrack;
    case PCB_VIA_T:
        return ItemKind::k_Via;
    case PCB_ZONE_T:
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad's Type() checked above.
        return ZoneKind(static_cast<const ZONE&>(item));
    case PCB_FOOTPRINT_T:
        return ItemKind::k_Footprint;
    case PCB_FIELD_T:
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad's Type() checked above.
        return FieldKind(static_cast<const PCB_FIELD&>(item));
    case PCB_TEXT_T:
    case PCB_TEXTBOX_T:
    case PCB_TABLECELL_T: // B848: a table's cell is a text box; its part, if any, is its table's
        return item.GetParentFootprint() != nullptr ? ItemKind::k_FootprintText : ItemKind::k_BoardText;
    case PCB_SHAPE_T:
        return item.GetLayer() == Edge_Cuts ? ItemKind::k_BoardEdge : ItemKind::k_GraphicShape;
    case PCB_BOARD_OUTLINE_T:
        return ItemKind::k_BoardEdge;
    case PCB_DIMENSION_T:
    case PCB_DIM_ALIGNED_T:
    case PCB_DIM_LEADER_T:
    case PCB_DIM_CENTER_T:
    case PCB_DIM_RADIAL_T:
    case PCB_DIM_ORTHOGONAL_T:
        return ItemKind::k_Dimension;
    default:
        // On purpose (B848, checked against KiCad's DRC at our pin): a table as a whole and the tables made
        // from it (a drill chart, a stackup table), a barcode, a target, a reference image, a group, a
        // generator and a point. None of them needs telling apart in a finding; KiCad's words (`description`)
        // name it.
        return ItemKind::k_Other;
    }
}

// Whether `item` is a pour (IsPour), then static_cast (§9.1).
bool IsPourItem(const BOARD_ITEM& item)
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad's Type() checked first.
    return item.Type() == PCB_ZONE_T && IsPour(static_cast<const ZONE&>(item));
}

// Fills each item's refdes, part ID, net, kind, KiCad's words for it, its lock and whether it is a pour, from
// the board as it is now (B723: the one place a finding's items are looked up). An item the board no longer
// has keeps its ID only (kind k_Unknown). KiCad's item lookup isn't safe from its DRC threads: call this on
// the board's own thread, after the checks.
void NameItems(const BOARD& board, BoardInspector::DrcViolation& violation)
{
    for (ViolationItem& named : violation.items) {
        if (const BOARD_ITEM* item = board.ResolveItem(IdOf(named.id), /* aAllowNullptrReturn */ true)) {
            const FOOTPRINT* footprint = FootprintOf(*item);
            named.refdes = footprint == nullptr ? std::string() : ToText(footprint->GetReference());
            named.partId = footprint == nullptr ? std::string() : IdText(footprint->m_Uuid);
            named.net = NetOf(*item);
            named.kind = KindOf(*item);
            named.description = DescribeItem(*item);
            named.isLocked = item->IsLocked();
            named.isPour = IsPourItem(*item);
        }
    }
}

} // namespace

bool IsPour(const ZONE& zone)
{
    return !zone.GetIsRuleArea();
}

std::string DescribeItem(const BOARD_ITEM& item)
{
    UNITS_PROVIDER units(pcbIUScale, EDA_UNITS::MM); // as kicad-cli's report, in the engine's units
    return ToText(item.GetItemDescription(&units, /* aFull */ true));
}

SEVERITY FindingSeverity(const DRC_ITEM& item, const BOARD_DESIGN_SETTINGS& settings)
{
    if (item.GetErrorCode() == DRCE_GENERIC_WARNING) {
        return RPT_SEVERITY_WARNING;
    }
    if (item.GetErrorCode() == DRCE_GENERIC_ERROR) {
        return RPT_SEVERITY_ERROR;
    }
    if (const DRC_RULE* rule = item.GetViolatingRule();
        rule != nullptr && rule->m_Severity != RPT_SEVERITY_UNDEFINED) {
        return rule->m_Severity;
    }
    return settings.GetSeverity(item.GetErrorCode());
}

DrcExclusions ReadExclusions(const BOARD& board)
{
    DrcExclusions exclusions;
    for (const PCB_MARKER* marker : board.Markers()) {
        // As KiCad: FromMarker reads the marker's DRC item, so a marker with none is skipped.
        if (marker->GetRCItem() != nullptr && marker->IsExcluded()) {
            exclusions.commentByKey.emplace(DRC_EXCLUSION::FromMarker(*marker).GetSortKey(),
                                            ToText(marker->GetComment()));
            exclusions.codes.insert(marker->GetRCItem()->GetErrorCode());
        }
    }
    return exclusions;
}

std::optional<std::string> FindExclusion(const DrcExclusions& exclusions,
                                         const std::shared_ptr<DRC_ITEM>& item, const VECTOR2I& pos,
                                         const int layer)
{
    if (!exclusions.codes.contains(item->GetErrorCode())) {
        return std::nullopt;
    }
    // The marker gets a nil ID, so KiCad's seeded ID generator isn't moved on (BoardLoader): later items get
    // the same IDs whether a DRC ran or not. The marker sets itself as the item's parent, and unsets it when
    // it goes.
    const KIID_NIL_SET_RESET nilIds;
    const PCB_MARKER marker(item, pos, layer);
    const auto found = exclusions.commentByKey.find(DRC_EXCLUSION::FromMarker(marker).GetSortKey());
    return found == exclusions.commentByKey.end() ? std::nullopt : std::optional<std::string>(found->second);
}

CollectingHandler::CollectingHandler(DRC_ENGINE& drc, const BOARD_DESIGN_SETTINGS& settings,
                                     std::vector<ReportedFinding>& into)
    : m_drc(&drc)
{
    drc.SetViolationHandler([&into, &settings](const std::shared_ptr<DRC_ITEM>& item, const VECTOR2I& pos,
                                               const int layer,
                                               const std::function<void(PCB_MARKER*)>& /*addMarker*/) {
        const SEVERITY severity = FindingSeverity(*item, settings);
        if (severity != RPT_SEVERITY_IGNORE) {
            into.push_back({.item = item, .pos = pos, .layer = layer, .severity = severity});
        }
    });
}

CollectingHandler::~CollectingHandler()
{
    m_drc->ClearViolationHandler(); // only empties a std::function
}

namespace {

// KiCad's per-type DRC cut-off (pcbnew/drc/drc_engine.cpp: ERROR_LIMIT 199, EXTENDED_ERROR_LIMIT 499 for
// clearance and unconnected items; enforced exactly when counting).
constexpr std::int64_t k_drcLimit = 199;
constexpr std::int64_t k_drcExtendedLimit = 499;

// The finding as plain data, excluded or not. An excluded one carries the board's severity for its code, as
// kicad-cli's report gives it (DRC_REPORT); a rule may also set "exclusion" as its own severity.
BoardInspector::DrcViolation ToViolation(const BOARD_DESIGN_SETTINGS& settings,
                                         const ReportedFinding& reported, const DrcExclusions& exclusions)
{
    const std::optional<std::string> comment =
        FindExclusion(exclusions, reported.item, reported.pos, reported.layer);
    const bool isExcluded = comment.has_value() || reported.severity == RPT_SEVERITY_EXCLUSION;
    const SEVERITY severity =
        isExcluded ? settings.GetSeverity(reported.item->GetErrorCode()) : reported.severity;
    BoardInspector::DrcViolation violation =
        MakeViolation(*reported.item, reported.pos, reported.layer, severity == RPT_SEVERITY_ERROR);
    violation.isExcluded = isExcluded;
    violation.exclusionComment = comment.value_or(std::string());
    return violation;
}

// Counts one finding where it belongs: a part not checked (M5-T6) under its library, an excluded one by type,
// else as an error or a warning.
void Count(const BoardInspector::DrcViolation& violation, std::map<std::string, std::int64_t>& partsByLibrary,
           BoardInspector::DrcResult& result)
{
    if (!violation.uncheckedLibrary.empty()) {
        ++partsByLibrary[violation.uncheckedLibrary];
        return;
    }
    if (violation.isExcluded) {
        ++result.excludedByType[violation.type];
        return;
    }
    ++(violation.isError ? result.errors : result.warnings);
    ++result.countByType[violation.type];
}

} // namespace

void AddViolations(const BOARD& board, const BOARD_DESIGN_SETTINGS& settings,
                   const std::vector<ReportedFinding>& reported, const bool isComplete,
                   BoardInspector::DrcResult& result)
{
    const DrcExclusions exclusions = isComplete ? ReadExclusions(board) : DrcExclusions();
    std::map<std::string, std::int64_t> partsByLibrary;
    std::map<std::string, UncheckedLibrary> whyByLibrary;
    result.violations.reserve(result.violations.size() + reported.size());
    for (const ReportedFinding& one : reported) {
        BoardInspector::DrcViolation violation = ToViolation(settings, one, exclusions);
        if (isComplete) {
            NameItems(board, violation);
            if (const std::optional<UncheckedLibrary> unchecked = FindUncheckedLibrary(board, *one.item)) {
                violation.uncheckedLibrary = unchecked->library;
                whyByLibrary.emplace(unchecked->library, *unchecked);
            }
        }
        Count(violation, partsByLibrary, result);
        result.violations.push_back(std::move(violation));
    }
    for (const auto& [library, parts] : partsByLibrary) { // sorted by name
        const UncheckedLibrary& why = whyByLibrary.at(library);
        result.librariesNotChecked.push_back(
            {.library = library, .reason = why.reason, .parts = parts, .kicadMessage = why.kicadMessage});
    }
}

std::vector<std::string> CappedTypes(const std::map<std::string, std::int64_t>& countByType)
{
    const char* lifted =
        std::getenv("KICAD_DRC_VIOLATION_LIMIT"); // NOLINT(concurrency-mt-unsafe): no thread sets it
    const std::int64_t limit = lifted != nullptr ? std::strtoll(lifted, nullptr, 10) : 0;
    std::vector<std::string> capped;
    for (const auto& [type, count] : countByType) {
        const bool isExtended = type == "clearance" || type == "unconnected_items";
        const std::int64_t kicadLimit = isExtended ? k_drcExtendedLimit : k_drcLimit;
        if (count >= (limit > 0 ? limit : kicadLimit)) {
            capped.push_back(type);
        }
    }
    return capped;
}

std::vector<std::string> IgnoredTypes(BOARD_DESIGN_SETTINGS& settings)
{
    std::vector<std::string> ignored;
    for (int code = DRCE_FIRST; code <= DRCE_LAST; ++code) {
        if (settings.GetSeverity(code) != RPT_SEVERITY_IGNORE) {
            continue;
        }
        if (const std::shared_ptr<DRC_ITEM> item = DRC_ITEM::Create(code)) {
            ignored.push_back(ToText(item->GetSettingsKey()));
        }
    }
    std::ranges::sort(ignored);
    ignored.erase(std::unique(ignored.begin(), ignored.end()), ignored.end());
    return ignored;
}

} // namespace perfboard::kicad
