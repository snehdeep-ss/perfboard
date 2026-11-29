// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/SchematicNetlist.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/KicadSchText.hpp"
#include "perfboard/schematic/KicadNetlist.hpp"

#include <algorithm>
#include <ki_exception.h>
#include <map>
#include <netlist_exporter_kicad.h>
#include <richio.h>
#include <sch_field.h>
#include <sch_screen.h>
#include <sch_sheet_path.h>
#include <sch_symbol.h>
#include <schematic.h>
#include <set>
#include <string>

namespace perfboard::kicad_sch {

namespace {

// What a part's placed symbols show (D3): the Value, and the user fields by name, each shown on any unit.
struct ShownOnPage
{
    bool isValueShown = false;
    std::set<std::string> userFields;
};

std::map<std::string, ShownOnPage> ShownByReference(SCHEMATIC& kicadSchematic)
{
    std::map<std::string, ShownOnPage> shown;
    for (const SCH_SHEET_PATH& path : kicadSchematic.Hierarchy()) {
        for (const SCH_ITEM* item : path.LastScreen()->Items().OfType(SCH_SYMBOL_T)) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked (OfType)
            const auto& symbol = static_cast<const SCH_SYMBOL&>(*item);
            ShownOnPage& part = shown[ToText(symbol.GetRef(&path))];
            for (const SCH_FIELD& field : symbol.GetFields()) {
                if (!field.IsVisible()) {
                    continue;
                }
                if (field.GetId() == FIELD_T::VALUE) {
                    part.isValueShown = true;
                } else if (field.GetId() == FIELD_T::USER) {
                    part.userFields.insert(ToText(field.GetName()));
                }
            }
        }
    }
    return shown;
}

} // namespace

std::string ExportKicadNetlist(SCHEMATIC& kicadSchematic)
{
    // No KIWAY: no footprint service, so no pin is left out (see the header).
    NETLIST_EXPORTER_KICAD exporter(&kicadSchematic, /* aKiway */ nullptr);
    STRING_FORMATTER formatter;
    try {
        // The options `kicad-cli` and KiCad's own writer use (netlist_exporter_kicad.cpp, writeNetlist).
        exporter.Format(&formatter, GNL_ALL | GNL_OPT_KICAD);
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "KiCad's netlist export failed: " + ErrorText(error));
    }
    return formatter.GetString();
}

schematic::Design ReadDesign(SCHEMATIC& kicadSchematic)
{
    schematic::Design design = schematic::ReadKicadNetlist(ExportKicadNetlist(kicadSchematic));
    const std::map<std::string, ShownOnPage> shown = ShownByReference(kicadSchematic);
    for (schematic::Part& part : design.parts) {
        const auto found = shown.find(part.refdes);
        if (found == shown.end()) {
            continue; // not drawn on a page: the netlist's default marks stay
        }
        part.isValueShown = found->second.isValueShown;
        for (schematic::Field& field : part.fields) {
            field.isShown = found->second.userFields.contains(field.name);
        }
        // A drawing that shows other than the default (the Value hidden, a user field shown) is marked.
        part.hasShownMarks =
            !part.isValueShown || std::ranges::any_of(part.fields, &schematic::Field::isShown);
    }
    return design;
}

} // namespace perfboard::kicad_sch
