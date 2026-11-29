// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/DesignReader.hpp"

#include "perfboard/core/NaturalOrder.hpp"

#include <algorithm>
#include <board.h>
#include <footprint.h>
#include <lset.h>
#include <netclass.h>
#include <netinfo.h>
#include <optional>
#include <pcb_group.h>
#include <pcbexpr_evaluator.h>
#include <string>
#include <utility>
#include <zone.h>

namespace perfboard::kicad {

namespace {

std::string Text(const wxString& text)
{
    return text.utf8_string();
}

model::Point ToModelPoint(const VECTOR2I& v)
{
    return {core::Nm(v.x), core::Nm(v.y)};
}

void ReadGroups(const BOARD& board, const std::vector<FOOTPRINT*>& footprints, model::BoardBuilder& builder)
{
    std::map<const EDA_GROUP*, model::Group> groups; // the builder sorts them by name and ID
    for (const PCB_GROUP* group : board.Groups()) {
        groups[group] = {Text(group->m_Uuid.AsString()), Text(group->GetName()), true, group->IsLocked(), {}};
    }
    // A part belongs to its group and to every group around that one (as KiCad's memberOfGroup sees it).
    for (std::uint32_t part = 0; part < footprints.size(); ++part) {
        // KiCad's AsEdaItem() isn't const (as in FootprintRead's IsLockedByGroup); it only reads here.
        for (EDA_GROUP* group = footprints[part]->GetParentGroup(); group != nullptr;
             group = group->AsEdaItem()->GetParentGroup()) {
            if (const auto it = groups.find(group); it != groups.end()) {
                it->second.parts.push_back(part);
            }
        }
    }
    for (auto& [pointer, group] : groups) {
        builder.AddGroup(std::move(group));
    }
}

model::PlacementSource SourceOf(const PLACEMENT_SOURCE_T source)
{
    switch (source) {
    case PLACEMENT_SOURCE_T::SHEETNAME:
        return model::PlacementSource::k_Sheet;
    case PLACEMENT_SOURCE_T::COMPONENT_CLASS:
        return model::PlacementSource::k_ComponentClass;
    case PLACEMENT_SOURCE_T::GROUP_PLACEMENT:
        return model::PlacementSource::k_Group;
    case PLACEMENT_SOURCE_T::DESIGN_BLOCK:
        break;
    }
    return model::PlacementSource::k_DesignBlock;
}

// The parts KiCad's multichannel tool would place in `zone` (MULTICHANNEL_TOOL::findComponentsInRuleArea);
// nothing if they can't be known here (a design block, or a rule KiCad can't compile).
std::optional<std::vector<std::uint32_t>> PlacementParts(const ZONE& zone,
                                                         const std::vector<FOOTPRINT*>& footprints)
{
    wxString source = zone.GetPlacementAreaSource();
    source.Replace(wxT("'"), wxT("\\'"));
    wxString rule;
    switch (zone.GetPlacementAreaSourceType()) {
    case PLACEMENT_SOURCE_T::SHEETNAME:
        rule = wxT("A.memberOfSheetOrChildren('") + source + wxT("')");
        break;
    case PLACEMENT_SOURCE_T::COMPONENT_CLASS:
        rule = wxT("A.hasComponentClass('") + source + wxT("')");
        break;
    case PLACEMENT_SOURCE_T::GROUP_PLACEMENT:
        rule = wxT("A.memberOfGroup('") + source + wxT("')");
        break;
    case PLACEMENT_SOURCE_T::DESIGN_BLOCK:
        return std::nullopt; // KiCad knows these parts only while its tool runs
    }
    PCBEXPR_COMPILER compiler(new PCBEXPR_UNIT_RESOLVER);
    PCBEXPR_UCODE code;
    PCBEXPR_CONTEXT preflight;
    if (!compiler.Compile(rule, &code, &preflight)) {
        return std::nullopt;
    }
    std::vector<std::uint32_t> parts;
    for (std::uint32_t part = 0; part < footprints.size(); ++part) {
        PCBEXPR_CONTEXT context;
        context.SetItems(footprints[part], footprints[part]); // KiCad's context only reads them
        if (code.Run(&context)->AsDouble() != 0.0) {
            parts.push_back(part);
        }
    }
    return parts;
}

model::RuleArea ReadRuleArea(const ZONE& zone, const std::vector<FOOTPRINT*>& footprints)
{
    model::RuleArea area;
    area.id = Text(zone.m_Uuid.AsString());
    area.name = Text(zone.GetZoneName());
    for (const PCB_LAYER_ID layer : LSET(zone.GetLayerSet() & LSET::AllCuMask()).CuStack()) {
        area.layers.push_back(Text(LSET::Name(layer)));
    }
    const SHAPE_POLY_SET& outline = *zone.Outline();
    for (int i = 0; i < outline.OutlineCount(); ++i) {
        const SHAPE_LINE_CHAIN& chain = outline.COutline(i);
        std::vector<model::Point> points;
        points.reserve(static_cast<std::size_t>(chain.PointCount()));
        for (int k = 0; k < chain.PointCount(); ++k) {
            points.push_back(ToModelPoint(chain.CPoint(k)));
        }
        area.outlines.push_back(std::move(points));
    }
    const BOX2I box = outline.BBox();
    area.box = {ToModelPoint(box.GetOrigin()), ToModelPoint(box.GetEnd())};
    area.noFootprints = zone.GetDoNotAllowFootprints();
    area.noPads = zone.GetDoNotAllowPads();
    area.noTracks = zone.GetDoNotAllowTracks();
    area.noVias = zone.GetDoNotAllowVias();
    area.noZoneFills = zone.GetDoNotAllowZoneFills();
    area.isPlacementArea = zone.GetPlacementAreaEnabled();
    if (area.isPlacementArea) {
        area.source = SourceOf(zone.GetPlacementAreaSourceType());
        area.sourceName = Text(zone.GetPlacementAreaSource());
        std::optional<std::vector<std::uint32_t>> parts = PlacementParts(zone, footprints);
        area.arePartsKnown = parts.has_value();
        area.parts = std::move(parts).value_or(std::vector<std::uint32_t>{});
    }
    return area;
}

std::optional<core::Nm> Optional(const std::optional<int> value)
{
    return value ? std::optional(core::Nm(*value)) : std::nullopt;
}

// Each net's class as KiCad resolves it. A net without one (KiCad gives every net a class, so not expected)
// gets an explicit "Default" class with no values, never some other class.
void ReadNetClasses(const BOARD& board, const std::map<int, std::uint32_t>& indexOfNetCode,
                    model::BoardBuilder& builder)
{
    if (indexOfNetCode.empty()) {
        return;
    }
    std::map<std::string, model::NetClass> byName;
    std::vector<std::string> classOfNet(indexOfNetCode.size(), "Default");
    for (const NETINFO_ITEM* net : board.GetNetInfo()) {
        const auto index = indexOfNetCode.find(net->GetNetCode());
        if (index == indexOfNetCode.end() || net->GetNetClass() == nullptr) {
            continue;
        }
        const NETCLASS& netClass = *net->GetNetClass();
        const std::string name = Text(netClass.GetHumanReadableName());
        byName.try_emplace(name, model::NetClass{name, Optional(netClass.GetClearanceOpt()),
                                                 Optional(netClass.GetTrackWidthOpt())});
        classOfNet[index->second] = name;
    }
    for (const std::string& name : classOfNet) {
        byName.try_emplace(name, model::NetClass{name, std::nullopt, std::nullopt}); // only "Default", if any
    }
    std::vector<model::NetClass> classes;
    classes.reserve(byName.size());
    for (auto& [name, netClass] : byName) {
        classes.push_back(std::move(netClass));
    }
    std::ranges::sort(classes, [](const model::NetClass& a, const model::NetClass& b) {
        return core::NaturalLess(a.name, b.name);
    });
    std::vector<std::uint32_t> indices;
    indices.reserve(classOfNet.size());
    for (const std::string& name : classOfNet) {
        const auto found = std::ranges::find(classes, name, &model::NetClass::name);
        indices.push_back(static_cast<std::uint32_t>(found - classes.begin())); // always found: added above
    }
    builder.SetNetClasses(std::move(classes), std::move(indices));
}

} // namespace

void ReadDesign(const BOARD& board, const std::vector<FOOTPRINT*>& footprints,
                const std::map<int, std::uint32_t>& indexOfNetCode, model::BoardBuilder& builder)
{
    ReadGroups(board, footprints, builder);
    for (const ZONE* zone : board.Zones()) {
        if (zone->GetIsRuleArea()) {
            builder.AddRuleArea(ReadRuleArea(*zone, footprints));
        }
    }
    ReadNetClasses(board, indexOfNetCode, builder);
}

} // namespace perfboard::kicad
