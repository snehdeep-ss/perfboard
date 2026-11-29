// License: GPL-3.0-or-later (links KiCad).
//
// SchematicPush.hpp's checks after a push: the census of every page's items (K8's guard, B533) and the
// needed-junction guard (M8b2-T6b, T2.10 rule 2).

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/KicadSchText.hpp"
#include "perfboard/kicad_sch/SchematicPush.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <base_units.h>
#include <cstddef>
#include <deque>
#include <format>
#include <ranges>
#include <sch_line.h>
#include <sch_pin.h>
#include <sch_screen.h>
#include <sch_symbol.h>
#include <schematic.h>
#include <set>
#include <tuple>

namespace perfboard::kicad_sch::push_detail {

namespace {

using schematic::DrawnItem;
using schematic::DrawnKind;

constexpr std::size_t k_censusItemsInMessage = 6;

std::string DescribeItem(const SCH_ITEM& item)
{
    const VECTOR2I at = item.GetPosition();
    return std::format("{} {} at ({}, {}) nm", ToText(item.GetClass()), item.m_Uuid.AsStdString(),
                       schIUScale.IUToNm(at.x), schIUScale.IUToNm(at.y));
}

CensusItem CensusOf(const SCH_ITEM& item)
{
    CensusItem entry{DescribeItem(item), false, {}, {}};
    if (item.Type() == SCH_LINE_T) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked
        const auto& line = static_cast<const SCH_LINE&>(item);
        entry.isWire = line.IsWire();
        entry.start = line.GetStartPoint();
        entry.end = line.GetEndPoint();
    }
    return entry;
}

// The ends of a layout wire both on the KiCad segment from `start` to `end` (its nets of a merge).
bool LiesOn(const DrawnItem& wire, const VECTOR2I& start, const VECTOR2I& end)
{
    const schematic::WireNm segment{{schIUScale.IUToNm(start.x), schIUScale.IUToNm(start.y)},
                                    {schIUScale.IUToNm(end.x), schIUScale.IUToNm(end.y)}};
    return schematic::IsOnWire(segment, wire.aNm) && schematic::IsOnWire(segment, wire.bNm);
}

// The nets of the drawn wires that lie on the census' wires `ids` names.
std::set<std::string> NetsOfWires(const ItemCensus& census, const std::set<KIID>& ids,
                                  const std::vector<DrawnItem>& drawn)
{
    std::set<std::string> nets;
    for (const KIID& id : ids) {
        const CensusItem& entry = census.at(id);
        if (!entry.isWire) {
            continue;
        }
        for (const DrawnItem& item : drawn) {
            if (item.kind == DrawnKind::k_Wire && LiesOn(item, entry.start, entry.end)) {
                nets.insert(item.text);
            }
        }
    }
    return nets;
}

// The items `census` has and `other` has not.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the census read, then the one it is set against
std::set<KIID> Missing(const ItemCensus& census, const ItemCensus& other)
{
    std::set<KIID> missing;
    for (const auto& [id, entry] : census) {
        if (!other.contains(id)) {
            missing.insert(id);
        }
    }
    return missing;
}

// The wires both censuses hold whose ends differ (M8b2-T6b: a merge can keep one wire and move its end).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the census before, then the one after
std::set<KIID> MovedWires(const ItemCensus& expected, const ItemCensus& actual)
{
    std::set<KIID> moved;
    for (const auto& [id, entry] : expected) {
        const auto after = actual.find(id);
        if (entry.isWire && after != actual.end() &&
            (after->second.start != entry.start || after->second.end != entry.end)) {
            moved.insert(id);
        }
    }
    return moved;
}

// The first few of `ids` as text.
std::string Describe(const ItemCensus& census, const std::set<KIID>& ids)
{
    std::string text;
    std::size_t count = 0;
    for (const KIID& id : ids) {
        if (count < k_censusItemsInMessage) {
            text += (count == 0 ? "" : "; ") + census.at(id).description;
        }
        ++count;
    }
    if (count > k_censusItemsInMessage) {
        text += std::format("; and {} more", count - k_censusItemsInMessage);
    }
    return count == 0 ? std::string("none") : text;
}

// The drawn items a push knows: the layout's after it, and the edits' added items (a test's planted item is
// in the edits only).
std::vector<DrawnItem> KnownItems(const schematic::SchematicLayout& layout,
                                  const std::vector<schematic::DrawEdit>& edits)
{
    std::vector<DrawnItem> items = layout.items;
    for (const schematic::DrawEdit& edit : edits) {
        if (edit.action == schematic::DrawEdit::Action::k_Add) {
            items.push_back(edit.item);
        }
    }
    return items;
}

// "A", "A and B", "A, B and C".
std::string NetList(const std::set<std::string>& nets)
{
    std::string text;
    std::size_t index = 0;
    for (const std::string& net : nets) {
        if (index > 0) {
            text += index + 1 == nets.size() ? " and " : ", ";
        }
        text += net;
        ++index;
    }
    return text;
}

} // namespace

ItemCensus TakeCensus(SCHEMATIC& schematic)
{
    ItemCensus census;
    SCH_SCREENS screens(schematic.Root());
    for (SCH_SCREEN* screen = screens.GetFirst(); screen != nullptr; screen = screens.GetNext()) {
        for (const SCH_ITEM* item : screen->Items()) {
            census.emplace(item->m_Uuid, CensusOf(*item));
        }
    }
    return census;
}

ItemCensus ExpectedAfterPush(ItemCensus before, const StagedPush& staged)
{
    for (const OnPage& item : staged.toRemove) {
        before.erase(item.item->m_Uuid);
    }
    for (const OnPage& item : staged.added) {
        before.emplace(item.item->m_Uuid, CensusOf(*item.item));
    }
    return before;
}

void CheckCleanUpChangedNothing(const ItemCensus& expected, const ItemCensus& actual,
                                const schematic::SchematicLayout& layoutAfter,
                                const std::vector<schematic::DrawEdit>& edits)
{
    const std::set<KIID> gone = Missing(expected, actual);
    const std::set<KIID> made = Missing(actual, expected);
    const std::set<KIID> moved = MovedWires(expected, actual);
    if (gone.empty() && made.empty() && moved.empty()) {
        return;
    }
    const std::vector<DrawnItem> drawn = KnownItems(layoutAfter, edits);
    std::set<std::string> nets = NetsOfWires(expected, gone, drawn);
    nets.merge(NetsOfWires(actual, made, drawn));
    nets.merge(NetsOfWires(expected, moved, drawn)); // a wire the merge grew: its ends before
    nets.merge(NetsOfWires(actual, moved, drawn));
    throw core::EngineException(
        core::ErrorCode::k_Internal,
        std::format(
            "KiCad's clean-up changed the drawing's push ({} items expected on the pages, {} there): "
            "gone: {}; new: {}; changed: {}{}. The push can't be undone exactly, so the schematic no longer "
            "matches the design (BACKLOG B533: the drawing's own checks should have prevented this)",
            expected.size(), actual.size(), Describe(expected, gone), Describe(actual, made),
            Describe(actual, moved),
            nets.empty() ? std::string() : "; the clean-up merged wires of nets " + NetList(nets)));
}

namespace {

// The nets at `at` on a page: the layout's items there and the design's nets of KiCad's pins there.
std::vector<std::string> NetsAt(const schematic::PointNm at, const std::string& sheet, SCH_SCREEN& screen,
                                const SCH_SHEET_PATH& path, const schematic::Design& intended,
                                const std::vector<DrawnItem>& drawn)
{
    std::set<std::string> nets;
    for (const DrawnItem& item : drawn) {
        if (item.sheet != sheet) {
            continue;
        }
        const bool isWireThere =
            item.kind == DrawnKind::k_Wire && schematic::IsOnWire(schematic::WireNm{item.aNm, item.bNm}, at);
        const bool isPointThere =
            (item.kind == DrawnKind::k_LocalLabel || item.kind == DrawnKind::k_GlobalLabel ||
             item.kind == DrawnKind::k_Junction || item.kind == DrawnKind::k_PowerSymbol) &&
            item.aNm == at;
        if (isWireThere || isPointThere) {
            nets.insert(item.text);
        }
    }
    std::map<schematic::PinRef, std::string> netOf;
    for (const schematic::Net& net : intended.nets) {
        for (const schematic::PinRef& pin : net.pins) {
            netOf.emplace(pin, net.name);
        }
    }
    for (SCH_ITEM* item : screen.Items().OfType(SCH_SYMBOL_T)) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked (OfType)
        auto& symbol = static_cast<SCH_SYMBOL&>(*item);
        for (SCH_PIN* pin : symbol.GetPins(&path)) {
            const VECTOR2I end = pin->GetPosition();
            if (schIUScale.IUToNm(end.x) == at.xNm && schIUScale.IUToNm(end.y) == at.yNm) {
                const auto net = netOf.find({ToText(symbol.GetRef(&path, false)), ToText(pin->GetNumber())});
                nets.insert(net == netOf.end() ? "(no net) " + ToText(symbol.GetRef(&path, false)) + "." +
                                                     ToText(pin->GetNumber())
                                               : net->second);
            }
        }
    }
    return {nets.begin(), nets.end()};
}

} // namespace

std::vector<WouldJoin> FindNeededJunctions(SCHEMATIC& schematic, const StagedPush& staged,
                                           const schematic::Design& intended,
                                           const schematic::SchematicLayout& layoutAfter,
                                           const std::vector<schematic::DrawEdit>& edits)
{
    const std::vector<DrawnItem> drawn = KnownItems(layoutAfter, edits);
    // B885 (M8b2-T7): every page the push touches: items added or removed, a label's text, a symbol's fields,
    // a sheet symbol moved.
    std::set<SCH_SCREEN*> changed;
    for (const auto* list : {&staged.added, &staged.removed}) {
        for (const OnPage& item : *list) {
            changed.insert(item.screen);
        }
    }
    for (const TextChange& text : staged.texts) {
        changed.insert(text.screen);
    }
    for (const FieldChange& field : staged.fields) {
        changed.insert(field.screen);
    }
    for (const SheetMove& move : staged.sheetMoves) {
        changed.insert(move.screen);
    }
    const items::Pages pages(schematic);
    std::vector<WouldJoin> points;
    for (SCH_SCREEN* screen : changed) {
        std::deque<EDA_ITEM*> all;
        for (SCH_ITEM* item : screen->Items()) {
            all.push_back(item);
        }
        const std::string sheet = pages.SheetOf(screen);
        for (const VECTOR2I& point : screen->GetNeededJunctions(all)) {
            const schematic::PointNm at{schIUScale.IUToNm(point.x), schIUScale.IUToNm(point.y)};
            points.push_back(
                WouldJoin{sheet, at, NetsAt(at, sheet, *screen, pages.GetPathConst(sheet), intended, drawn)});
        }
    }
    std::ranges::sort(points, [](const WouldJoin& a, const WouldJoin& b) {
        return std::tie(a.sheet, a.atNm.yNm, a.atNm.xNm) < std::tie(b.sheet, b.atNm.yNm, b.atNm.xNm);
    });
    return points;
}

} // namespace perfboard::kicad_sch::push_detail
