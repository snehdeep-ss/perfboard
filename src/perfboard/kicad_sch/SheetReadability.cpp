// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/SheetReadability.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/SchematicItems.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicNetlist.hpp"
#include "perfboard/schematic/BoxOverlaps.hpp"
#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/ReadabilityReport.hpp"
#include "perfboard/schematic/ReadabilityWires.hpp"

#include <algorithm>
#include <connection_graph.h>
#include <filesystem>
#include <format>
#include <map>
#include <math/box2.h>
#include <sch_field.h>
#include <sch_junction.h>
#include <sch_label.h>
#include <sch_line.h>
#include <sch_no_connect.h>
#include <sch_pin.h>
#include <sch_screen.h>
#include <sch_sheet.h>
#include <sch_sheet_path.h>
#include <sch_symbol.h>
#include <sch_text.h>
#include <schematic.h>
#include <set>
#include <string>
#include <vector>

namespace perfboard::kicad_sch {

namespace {

using schematic::PinRef;
using schematic::PointNm;
using schematic::ScoredBoxNm;

constexpr std::int64_t k_nmPerKicadUnit = 100; // schIUScale: the schematic's unit is 100 nm

PointNm Nm(const VECTOR2I& point)
{
    return {point.x * k_nmPerKicadUnit, point.y * k_nmPerKicadUnit};
}

ScoredBoxNm BoxNm(const BOX2I& box)
{
    return {Nm(box.GetOrigin()), Nm(box.GetEnd())};
}

std::string Text(const wxString& text)
{
    return text.ToStdString(wxConvUTF8);
}

std::string OwnerOf(const SCH_ITEM& item)
{
    return Text(item.m_Uuid.AsString());
}

// A power symbol or PWR_FLAG, not a part (the spike's choice 2).
bool IsPowerLike(const SCH_SYMBOL& symbol, const std::string& reference)
{
    return symbol.IsPower() || reference.starts_with('#');
}

bool IsPwrFlag(const SCH_SYMBOL& symbol, const std::string& reference)
{
    return Text(symbol.GetLibId().Format().wx_str()).find("PWR_FLAG") != std::string::npos ||
           Text(symbol.GetField(FIELD_T::VALUE)->GetText()) == "PWR_FLAG" || reference.starts_with("#FLG");
}

// The pins of the placed unit (and unit 0) and the placed body style (and 0), hidden ones too.
std::vector<SCH_PIN*> PlacedPins(SCH_SYMBOL& symbol, const SCH_SHEET_PATH& path)
{
    std::vector<SCH_PIN*> pins;
    for (SCH_PIN* pin : symbol.GetPins(&path)) {
        if (pin->GetBodyStyle() == 0 || pin->GetBodyStyle() == symbol.GetBodyStyle()) {
            pins.push_back(pin);
        }
    }
    return pins;
}

// The box round both ends of the pins, rounded out to the grid (part 1's BoxOf; the spike's choice 9).
ScoredBoxNm UnitBox(const std::vector<SCH_PIN*>& pins, const VECTOR2I& origin)
{
    if (pins.empty()) {
        return {Nm(origin), Nm(origin)};
    }
    PointNm low = Nm(pins.front()->GetPosition());
    PointNm high = low;
    for (const SCH_PIN* pin : pins) {
        for (const PointNm point : {Nm(pin->GetPosition()), Nm(pin->GetPinRoot())}) {
            low = {std::min(low.xNm, point.xNm), std::min(low.yNm, point.yNm)};
            high = {std::max(high.xNm, point.xNm), std::max(high.yNm, point.yNm)};
        }
    }
    return {{schematic::RoundDownToGrid(low.xNm), schematic::RoundDownToGrid(low.yNm)},
            {schematic::RoundUpToGrid(high.xNm), schematic::RoundUpToGrid(high.yNm)}};
}

struct ReadSheet
{
    schematic::ScoredSheet sheet;
    std::map<PinRef, std::vector<SCH_PIN*>> kicadPins; // for the subgraph check
    std::vector<schematic::OverlapBox> overlapBoxes;
    PowerSymbolBox powerBox = PowerSymbolBox::k_BodyAndValueApart; // how a power symbol's H1 box is read
};

// A power symbol's or PWR_FLAG's H1 boxes: its body and pins and its shown Value apart (T2.5 rule 5), or its
// whole box (shown only).
void AddPowerBoxes(const SCH_SYMBOL& symbol, const std::string& reference, const std::string& owner,
                   ReadSheet& read)
{
    if (read.powerBox == PowerSymbolBox::k_Whole) {
        read.overlapBoxes.push_back(
            {"power " + reference, owner, BoxNm(symbol.GetBoundingBox()), Nm(symbol.GetPosition()), {}});
        return;
    }
    read.overlapBoxes.push_back({"power " + reference,
                                 owner,
                                 BoxNm(symbol.GetBodyAndPinsBoundingBox()),
                                 Nm(symbol.GetPosition()),
                                 {}});
    const SCH_FIELD* value = symbol.GetField(FIELD_T::VALUE);
    if (value != nullptr && value->IsVisible()) {
        read.overlapBoxes.push_back(
            {"power value " + reference, owner, BoxNm(value->GetBoundingBox()), std::nullopt, {}});
    }
}

void ReadSymbol(SCH_SYMBOL& symbol, const SCH_SHEET_PATH& path, const std::map<PinRef, std::string>& netOf,
                const std::set<std::string>& parts, ReadSheet& read,
                std::map<std::string, std::size_t>& partIndex)
{
    const std::string reference = Text(symbol.GetRef(&path, false));
    const std::string owner = OwnerOf(symbol);
    if (IsPowerLike(symbol, reference)) {
        if (IsPwrFlag(symbol, reference)) {
            ++read.sheet.pwrFlags;
        } else if (symbol.IsPower()) {
            read.sheet.powerSymbolsNm.push_back(Nm(symbol.GetPosition()));
        }
        AddPowerBoxes(symbol, reference, owner, read);
        return;
    }
    if (!parts.contains(reference)) {
        return; // not in KiCad's netlist (on_board no): left out, as the script does
    }
    const std::vector<SCH_PIN*> pins = PlacedPins(symbol, path);
    const auto [found, isNew] = partIndex.emplace(reference, read.sheet.parts.size());
    if (isNew) {
        read.sheet.parts.push_back({reference, {}});
    }
    read.sheet.parts[found->second].boxesNm.push_back(UnitBox(pins, symbol.GetPosition()));
    schematic::OverlapBox body{
        "symbol " + reference, owner, BoxNm(symbol.GetBodyAndPinsBoundingBox()), std::nullopt, {}};
    for (SCH_PIN* pin : pins) {
        const PinRef ref{reference, Text(pin->GetNumber())};
        const auto net = netOf.find(ref);
        read.sheet.pins.push_back(
            {ref, net == netOf.end() ? std::string() : net->second, Nm(pin->GetPosition())});
        read.kicadPins[ref].push_back(pin);
        body.pinEndsNm.push_back(Nm(pin->GetPosition()));
    }
    read.overlapBoxes.push_back(std::move(body));
    for (const SCH_FIELD& field : symbol.GetFields()) {
        if (field.IsVisible() && !field.GetShownText(&path, INTERNAL).IsEmpty()) {
            read.overlapBoxes.push_back({std::format("field {} {}", reference, Text(field.GetName())),
                                         owner,
                                         BoxNm(field.GetBoundingBox()),
                                         std::nullopt,
                                         {}});
        }
    }
}

schematic::ScoredLabelKind LabelKindOf(const KICAD_T type) noexcept
{
    if (type == SCH_LABEL_T) {
        return schematic::ScoredLabelKind::k_Local;
    }
    return type == SCH_GLOBAL_LABEL_T ? schematic::ScoredLabelKind::k_Global
                                      : schematic::ScoredLabelKind::k_Hierarchical;
}

// Wires, junctions, labels, sheet symbols, no-connect flags and texts of the page.
void ReadOtherItems(const SCH_SCREEN& screen, ReadSheet& read)
{
    for (SCH_ITEM* item : screen.Items().OfType(SCH_LINE_T)) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad type checked (OfType)
        if (const auto& line = static_cast<const SCH_LINE&>(*item); line.IsWire()) {
            read.sheet.wires.push_back({Nm(line.GetStartPoint()), Nm(line.GetEndPoint())});
        }
    }
    for (SCH_ITEM* item : screen.Items().OfType(SCH_JUNCTION_T)) {
        read.sheet.junctions.push_back(Nm(item->GetPosition()));
    }
    for (const KICAD_T type : {SCH_LABEL_T, SCH_GLOBAL_LABEL_T, SCH_HIER_LABEL_T}) {
        for (SCH_ITEM* item : screen.Items().OfType(type)) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad type checked (OfType)
            const auto& label = static_cast<const SCH_LABEL_BASE&>(*item);
            const std::string text = Text(label.GetText());
            read.sheet.labels.push_back({LabelKindOf(type), text, Nm(label.GetPosition())});
            read.overlapBoxes.push_back({"label " + text,
                                         OwnerOf(label),
                                         BoxNm(label.GetBoundingBox()),
                                         Nm(label.GetPosition()),
                                         {}});
        }
    }
    for (SCH_ITEM* item : screen.Items().OfType(SCH_SHEET_T)) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad type checked (OfType)
        const auto& sheet = static_cast<const SCH_SHEET&>(*item);
        read.sheet.sheetSymbolsNm.push_back(BoxNm(sheet.GetBodyBoundingBox()));
        read.overlapBoxes.push_back({"sheet " + Text(sheet.GetName()),
                                     OwnerOf(sheet),
                                     BoxNm(sheet.GetBoundingBox()),
                                     std::nullopt,
                                     {}});
    }
    for (SCH_ITEM* item : screen.Items().OfType(SCH_NO_CONNECT_T)) {
        read.overlapBoxes.push_back(
            {"no_connect", OwnerOf(*item), BoxNm(item->GetBoundingBox()), Nm(item->GetPosition()), {}});
    }
    for (SCH_ITEM* item : screen.Items().OfType(SCH_TEXT_T)) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad type checked (OfType)
        const auto& text = static_cast<const SCH_TEXT&>(*item);
        read.overlapBoxes.push_back(
            {"text " + Text(text.GetText()), OwnerOf(text), BoxNm(text.GetBoundingBox()), std::nullopt, {}});
    }
}

ReadSheet ReadScoredSheet(const SCH_SHEET_PATH& path, const schematic::Design& design,
                          const PowerSymbolBox powerBox = PowerSymbolBox::k_BodyAndValueApart)
{
    std::map<PinRef, std::string> netOf;
    for (const schematic::Net& net : design.nets) {
        for (const PinRef& pin : net.pins) {
            netOf.emplace(pin, net.name);
        }
    }
    std::set<std::string> parts;
    for (const schematic::Part& part : design.parts) {
        parts.insert(part.refdes);
    }
    ReadSheet read;
    read.powerBox = powerBox;
    std::map<std::string, std::size_t> partIndex;
    for (SCH_ITEM* item : path.LastScreen()->Items().OfType(SCH_SYMBOL_T)) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad type checked (OfType)
        ReadSymbol(static_cast<SCH_SYMBOL&>(*item), path, netOf, parts, read, partIndex);
    }
    ReadOtherItems(*path.LastScreen(), read);
    return read;
}

// Pieces whose pins KiCad's connection graph puts in more than one subgraph (must be none).
std::int64_t CountSplitPieces(const ReadSheet& read, const SCH_SHEET_PATH& path,
                              const CONNECTION_GRAPH& graph)
{
    std::map<PinRef, std::vector<PointNm>> points;
    for (const schematic::ScoredPin& pin : read.sheet.pins) {
        points[pin.pin].push_back(pin.atNm);
    }
    std::int64_t split = 0;
    for (const schematic::WiredPiece& piece :
         schematic::FindWiredPieces(read.sheet.wires, read.sheet.junctions, points)) {
        std::set<const CONNECTION_SUBGRAPH*> subgraphs;
        for (const auto& [pin, at] : piece.pins) {
            for (SCH_PIN* kicadPin : read.kicadPins.at(pin)) {
                if (std::ranges::find(at, Nm(kicadPin->GetPosition())) != at.end()) {
                    subgraphs.insert(graph.GetSubgraphForItemOnSheet(kicadPin, path));
                }
            }
        }
        split += subgraphs.size() > 1 ? 1 : 0;
    }
    return split;
}

// Each page at its first instance (the lowest sheet path), by its file name without ".kicad_sch". Throws
// core::EngineException (k_InvalidArgument) when two files of the project share that name (B566).
std::map<std::string, SCH_SHEET_PATH> FirstInstances(SCHEMATIC& kicadSchematic)
{
    std::map<std::string, SCH_SHEET_PATH> pages; // by file name without ".kicad_sch"
    std::map<std::string, std::string> fileOf;   // the page's file, to refuse two files of one name
    std::map<std::string, std::string> pathOf;
    for (const SCH_SHEET_PATH& path : kicadSchematic.Hierarchy()) {
        const std::string file = Text(path.LastScreen()->GetFileName());
        const std::string name = std::filesystem::path(file).stem().string();
        const std::string pathText = Text(path.PathAsString());
        if (const auto other = fileOf.find(name); other != fileOf.end() && other->second != file) {
            throw core::EngineException(
                core::ErrorCode::k_InvalidArgument,
                std::format("two pages share the name {}: {} and {}; the score names a "
                            "page by its file name (BACKLOG B566)",
                            name, other->second, file));
        }
        fileOf.emplace(name, file);
        if (!pages.contains(name) || pathText < pathOf.at(name)) {
            pages.insert_or_assign(name, path);
            pathOf.insert_or_assign(name, pathText);
        }
    }
    return pages;
}

} // namespace

std::vector<PageReadability> ReadPagesReadability(SchematicLoader& loader, const ReadabilityOptions& options)
{
    SCHEMATIC& kicadSchematic = loader.GetSchematic();
    schematic::Design design = ReadDesign(kicadSchematic);
    // KiCad puts a pin with nothing joined to it alone in a net of its own, "unconnected-(...)"; our layout
    // has such a pin on no net. Taken out here, so the score and FindSheetRoles see what the layout fill
    // hands them. (Kept, a pin of Q98's list left open on a design our engine partly refused counted as a
    // signal net.)
    std::erase_if(design.nets,
                  [](const schematic::Net& net) { return net.name.starts_with("unconnected-("); });
    const std::map<std::string, SCH_SHEET_PATH> pages = FirstInstances(kicadSchematic);
    const schematic::SignalNetRule rule{options.signalNetPins};
    std::vector<PageReadability> read;
    for (const auto& [name, path] : pages) {
        ReadSheet sheet = ReadScoredSheet(path, design);
        sheet.sheet.name = name;
        // The page's parts by KiCad's sheet path, as its netlist names it (`sheetpath (names ...)`: the
        // exporter's PathHumanReadable with its defaults, netlist_exporter_xml.cpp:686).
        PageReadability page;
        page.name = name;
        page.sheet = path.size() <= 1 ? std::string() : Text(path.Last()->GetName());
        page.roles = schematic::FindSheetRoles(design, Text(path.PathHumanReadable()));
        const schematic::ScoredGroups groups = schematic::ToScoredGroups(page.roles);
        page.result = schematic::CountReadability(sheet.sheet, design, rule, &groups);
        page.result.shown.kicadSplitPieces = CountSplitPieces(sheet, path, *kicadSchematic.ConnectionGraph());
        page.overlaps = schematic::FindBoxOverlaps(sheet.overlapBoxes);
        std::ranges::sort(page.overlaps); // KiCad's item order is its own: the report's is by name
        if (options.withOverlaps) {
            page.overlapsWholePower = schematic::FindBoxOverlaps(
                ReadScoredSheet(path, design, PowerSymbolBox::k_Whole).overlapBoxes);
            std::ranges::sort(page.overlapsWholePower);
        }
        read.push_back(std::move(page));
    }
    return read;
}

std::string MeasureReadability(SchematicLoader& loader, const ReadabilityOptions& options)
{
    std::string out;
    for (const PageReadability& page : ReadPagesReadability(loader, options)) {
        const schematic::SheetOverlaps overlaps{page.overlaps, page.overlapsWholePower};
        out += schematic::ReadabilityJson(page.name, page.result, &page.roles,
                                          options.withOverlaps ? &overlaps : nullptr) +
               "\n";
    }
    return out;
}

std::vector<schematic::OverlapPair> FindKicadOverlaps(SCHEMATIC& kicadSchematic,
                                                      const schematic::Design& design,
                                                      const std::string& sheet, const PowerSymbolBox powerBox)
{
    const items::Pages pages(kicadSchematic);
    if (!pages.Has(sheet)) {
        return {};
    }
    const ReadSheet read = ReadScoredSheet(pages.GetPathConst(sheet), design, powerBox);
    std::vector<schematic::OverlapPair> overlaps = schematic::FindBoxOverlaps(read.overlapBoxes);
    std::ranges::sort(overlaps);
    return overlaps;
}

std::int64_t CountKicadOverlaps(SCHEMATIC& kicadSchematic, const schematic::Design& design,
                                const std::vector<std::string>& sheets)
{
    std::int64_t pairs = 0;
    for (const std::string& sheet : sheets) {
        pairs += static_cast<std::int64_t>(FindKicadOverlaps(kicadSchematic, design, sheet).size());
    }
    return pairs;
}

} // namespace perfboard::kicad_sch
