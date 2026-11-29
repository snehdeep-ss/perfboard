// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/SchematicErc.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/KicadSchText.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"

#include <array>
#include <base_units.h>
#include <core/typeinfo.h>
#include <cstddef>
#include <drawing_sheet/ds_proxy_view_item.h>
#include <eda_units.h>
#include <erc/erc.h>
#include <erc/erc_item.h>
#include <erc/erc_settings.h>
#include <exception>
#include <functional>
#include <ki_exception.h>
#include <kiid.h>
#include <layer_ids.h>
#include <libraries/symbol_library_adapter.h>
#include <memory>
#include <optional>
#include <project_sch.h>
#include <rc_json_schema.h>
#include <sch_field.h>
#include <sch_label.h>
#include <sch_pin.h>
#include <sch_screen.h>
#include <sch_sheet.h>
#include <sch_sheet_path.h>
#include <sch_sheet_pin.h>
#include <sch_symbol.h>
#include <schematic.h>
#include <string>
#include <symbol.h>
#include <units_provider.h>
#include <utility>
#include <vector>
#include <widgets/report_severity.h>

namespace perfboard::kicad_sch {

namespace {

using schematic::ErcFinding;
using schematic::ErcItem;
using schematic::ErcItemKind;
using schematic::ErcSeverity;
using schematic::ErcSkippedCheck;

// The drawing sheet as kicad-cli makes it for ERC: a copy of EESCHEMA_JOBS_HANDLER::getDrawingSheetProxyView
// (eeschema_jobs_handler.cpp, a private member, so its body is copied). ERC checks its text variables.
std::unique_ptr<DS_PROXY_VIEW_ITEM> MakeDrawingSheet(SCHEMATIC& sch)
{
    auto drawingSheet =
        std::make_unique<DS_PROXY_VIEW_ITEM>(schIUScale, &sch.RootScreen()->GetPageSettings(), &sch.Project(),
                                             &sch.RootScreen()->GetTitleBlock(), sch.GetProperties());
    drawingSheet->SetPageNumber(TO_UTF8(sch.RootScreen()->GetPageNumber()));
    drawingSheet->SetSheetCount(sch.RootScreen()->GetPageCount());
    drawingSheet->SetFileName(TO_UTF8(sch.RootScreen()->GetFileName()));
    drawingSheet->SetColorLayer(LAYER_SCHEMATIC_DRAWINGSHEET);
    drawingSheet->SetPageBorderColorLayer(LAYER_SCHEMATIC_PAGE_LIMITS);
    drawingSheet->SetIsFirstPage(sch.RootScreen()->GetVirtualPageNumber() == 1);
    const wxString currentVariant = sch.GetCurrentVariant();
    const wxString variantDesc = sch.GetVariantDescription(currentVariant);
    drawingSheet->SetVariantName(TO_UTF8(currentVariant));
    drawingSheet->SetVariantDesc(TO_UTF8(variantDesc));
    drawingSheet->SetSheetName("");
    drawingSheet->SetSheetPath("");
    return drawingSheet;
}

// Why each check that needs the footprint service can't run in the worker (the header).
constexpr const char* k_footprintLinkReason =
    "needs the footprint libraries; the schematic worker does not load them yet (B513)";
constexpr const char* k_pinMapPadReason =
    "needs the footprints' pads; the schematic worker does not load them yet (B513)";

// The checks that need the footprint service, which the worker doesn't have (the header), each only when the
// project has it on.
std::vector<ErcSkippedCheck> SkippedChecks(const ERC_SETTINGS& settings)
{
    struct Check
    {
        int code;
        const char* type;
        const char* reason;
    };
    const std::vector<Check> checks = {
        {ERCE_FOOTPRINT_LINK_ISSUES, "footprint_link_issues", k_footprintLinkReason},
        {ERCE_PIN_MAP_BAD_PAD, "pin_map_bad_pad", k_pinMapPadReason},
        {ERCE_PIN_MAP_UNMAPPED_PIN, "pin_map_unmapped_pin", k_pinMapPadReason},
    };
    std::vector<ErcSkippedCheck> skipped;
    for (const Check& check : checks) {
        if (settings.IsTestEnabled(check.code)) {
            skipped.push_back({check.type, check.reason, std::string(schematic::k_needsFootprintsKey)});
        }
    }
    return skipped;
}

// The checks the project switches off, by KiCad's key (as kicad-cli's report lists its "ignored_checks").
std::vector<std::string> DisabledChecks(const ERC_SETTINGS& settings)
{
    std::vector<std::string> disabled;
    for (const std::reference_wrapper<RC_ITEM>& item : ERC_ITEM::GetItemsWithSeverities()) {
        const int code = item.get().GetErrorCode();
        if (code > 0 && settings.GetSeverity(code) == RPT_SEVERITY_IGNORE) {
            disabled.push_back(ToText(item.get().GetSettingsKey()));
        }
    }
    return disabled;
}

ErcSeverity ToOurSeverity(const SEVERITY severity, const wxString& type)
{
    if (severity == RPT_SEVERITY_ERROR) {
        return ErcSeverity::k_Error;
    }
    if (severity == RPT_SEVERITY_WARNING) {
        return ErcSeverity::k_Warning;
    }
    throw core::EngineException(core::ErrorCode::k_Internal, "KiCad's ERC gave a finding of " + ToText(type) +
                                                                 " a severity that is neither "
                                                                 "error nor warning");
}

// Fills in what a symbol's item is (a pin, the symbol, one of its fields) and its symbol's reference on
// `sheet`. False if the item is none of these.
bool DescribeSymbolItem(const EDA_ITEM& item, const SCH_SHEET_PATH& sheet, ErcItem& out)
{
    switch (item.Type()) {
    case SCH_PIN_T: {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad type checked by Type().
        const auto& pin = static_cast<const SCH_PIN&>(item);
        out.kind = ErcItemKind::k_Pin;
        out.pin = ToText(pin.GetNumber());
        if (const SYMBOL* symbol = pin.GetParentSymbol(); symbol != nullptr) {
            out.ref = ToText(symbol->GetRef(&sheet));
        }
        return true;
    }
    case SCH_SYMBOL_T:
        out.kind = ErcItemKind::k_Symbol;
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad type checked by Type().
        out.ref = ToText(static_cast<const SCH_SYMBOL&>(item).GetRef(&sheet));
        return true;
    case SCH_FIELD_T: {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad type checked by Type().
        const auto& field = static_cast<const SCH_FIELD&>(item);
        out.kind = ErcItemKind::k_Field;
        out.text = ToText(field.GetName());
        if (const EDA_ITEM* parent = field.GetParent(); parent != nullptr && parent->Type() == SCH_SYMBOL_T) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked via Type().
            out.ref = ToText(static_cast<const SCH_SYMBOL*>(parent)->GetRef(&sheet));
        }
        return true;
    }
    default:
        return false;
    }
}

// Fills in what a label, a sheet pin or a sheet is, by its text and its sheet's name. False if the item is
// none of these.
bool DescribeTextItem(const EDA_ITEM& item, ErcItem& out)
{
    switch (item.Type()) {
    case SCH_LABEL_T:
    case SCH_GLOBAL_LABEL_T:
    case SCH_HIER_LABEL_T:
    case SCH_DIRECTIVE_LABEL_T:
        out.kind = ErcItemKind::k_Label;
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad type checked by Type().
        out.text = ToText(static_cast<const SCH_LABEL_BASE&>(item).GetText());
        return true;
    case SCH_SHEET_PIN_T: {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad type checked by Type().
        const auto& sheetPin = static_cast<const SCH_SHEET_PIN&>(item);
        out.kind = ErcItemKind::k_SheetPin;
        out.text = ToText(sheetPin.GetText());
        if (const SCH_SHEET* parent = sheetPin.GetParent(); parent != nullptr) {
            out.sheetName = ToText(parent->GetName());
        }
        return true;
    }
    case SCH_SHEET_T:
        out.kind = ErcItemKind::k_Sheet;
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad type checked by Type().
        out.sheetName = ToText(static_cast<const SCH_SHEET&>(item).GetName());
        return true;
    default:
        return false;
    }
}

// One item a finding names: what it is, and its symbol's reference on `sheet`; anything else by its place.
ErcItem DescribeItem(const EDA_ITEM& item, const SCH_SHEET_PATH& sheet, std::string description)
{
    ErcItem out;
    out.xNm = schIUScale.IUToNm(item.GetPosition().x);
    out.yNm = schIUScale.IUToNm(item.GetPosition().y);
    out.description = std::move(description);
    out.uuid = ToText(item.m_Uuid.AsString());
    if (!DescribeSymbolItem(item, sheet, out) && !DescribeTextItem(item, out)) {
        out.kind = ErcItemKind::k_Other; // a wire, a junction, a no-connect mark, a text, ...: its place
    }
    return out;
}

// One of KiCad's findings, read as kicad-cli's JSON report reads it (ERC_REPORT::WriteJsonReport): the sheet
// it is filed under, then RC_ITEM::GetJsonViolation for the type, text, severity, exclusion and the items'
// descriptions; the items themselves (the main one, then the other) by reference and pin, text or place.
ErcFinding ReadFinding(ERC_ITEM& ercItem, const SCH_SHEET_LIST& sheets, const SCH_RC_ITEM_RESOLVER& resolver,
                       const ERC_SETTINGS& settings, UNITS_PROVIDER& units)
{
    SCH_SHEET_PATH sheet = sheets[0];
    if (ercItem.MainItemHasSheetPath()) {
        sheet = ercItem.GetMainItemSheetPath();
    } else if (ercItem.IsSheetSpecific()) {
        sheet = ercItem.GetSpecificSheetPath();
    }
    const SEVERITY severity = settings.GetSeverity(ercItem.GetErrorCode());
    RC_JSON::VIOLATION violation;
    ercItem.GetJsonViolation(violation, &units, severity, resolver);

    ErcFinding finding;
    finding.type = ToText(violation.type);
    finding.severity = ToOurSeverity(severity, violation.type);
    finding.message = ToText(violation.description);
    finding.sheetPath = ToText(sheet.PathHumanReadable());
    finding.sheetUuidPath = ToText(sheet.Path().AsString());
    if (const MARKER_BASE* marker = ercItem.GetParent(); marker != nullptr) {
        finding.xNm = schIUScale.IUToNm(marker->GetPos().x);
        finding.yNm = schIUScale.IUToNm(marker->GetPos().y);
    }
    finding.isExcluded = violation.excluded;
    if (finding.isExcluded) {
        finding.exclusionComment = ToText(violation.comment);
    }

    // The items GetJsonViolation named, in its order: each ID that names an item of the schematic.
    const std::optional<SCH_SHEET_PATH> mainSheet =
        ercItem.MainItemHasSheetPath() ? std::optional(ercItem.GetMainItemSheetPath()) : std::nullopt;
    const std::optional<SCH_SHEET_PATH> auxSheet =
        ercItem.AuxItemHasSheetPath() ? std::optional(ercItem.GetAuxItemSheetPath()) : std::nullopt;
    const std::array<std::pair<KIID, std::optional<SCH_SHEET_PATH>>, 2> ids = {
        std::pair{ercItem.GetMainItemID(), mainSheet}, std::pair{ercItem.GetAuxItemID(), auxSheet}};
    for (const auto& [id, itemSheet] : ids) {
        const EDA_ITEM* item = resolver.ResolveItemById(id);
        if (item == nullptr) {
            continue;
        }
        const std::size_t index = finding.items.size();
        if (index >= violation.items.size()) {
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        "KiCad's ERC report names fewer items than the finding of " +
                                            finding.type + " has");
        }
        finding.items.push_back(
            DescribeItem(*item, itemSheet.value_or(sheet), ToText(violation.items[index].description)));
    }
    return finding;
}

} // namespace

schematic::ErcReport RunErc(SchematicLoader& loader)
{
    SCHEMATIC& sch = loader.GetSchematic();
    std::vector<ErcFinding> findings;
    std::vector<std::string> disabled;
    std::vector<ErcSkippedCheck> skipped;
    try {
        // The project's symbol libraries first, as kicad-cli loads them before ERC (JobSchErc).
        SYMBOL_LIBRARY_ADAPTER* adapter = PROJECT_SCH::SymbolLibAdapter(&sch.Project());
        if (adapter == nullptr) {
            // Never run without them: the library checks would compare with nothing.
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        "KiCad gave no symbol library adapter for the project, so ERC can't "
                                        "load the symbol libraries first as kicad-cli does");
        }
        adapter->AsyncLoad();
        adapter->BlockUntilLoaded();

        // kicad-cli's markers provider, made before the check as kicad-cli makes it.
        const auto markers = std::make_shared<SHEETLIST_ERC_ITEMS_PROVIDER>(&sch);
        ERC_TESTER tester(&sch);
        const std::unique_ptr<DS_PROXY_VIEW_ITEM> drawingSheet = MakeDrawingSheet(sch);
        tester.RunTests(drawingSheet.get(), /* aEditFrame */ nullptr, /* aCvPcb */ nullptr, &sch.Project(),
                        /* aProgressReporter */ nullptr);

        // As `kicad-cli sch erc --severity-all`: errors, warnings and the project's exclusions.
        markers->SetSeverities(RPT_SEVERITY_ERROR | RPT_SEVERITY_WARNING | RPT_SEVERITY_EXCLUSION);

        const ERC_SETTINGS& settings = sch.ErcSettings();
        const SCH_SHEET_LIST sheets = sch.Hierarchy();
        const SCH_RC_ITEM_RESOLVER resolver(sheets);
        UNITS_PROVIDER units(schIUScale, EDA_UNITS::MM);
        for (int i = 0; i < markers->GetCount(); ++i) {
            const std::shared_ptr<ERC_ITEM> ercItem = markers->GetERCItem(i);
            if (ercItem) {
                findings.push_back(ReadFinding(*ercItem, sheets, resolver, settings, units));
            }
        }
        disabled = DisabledChecks(settings);
        skipped = SkippedChecks(settings);
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_Internal, "KiCad's ERC failed: " + ErrorText(error));
    } catch (const core::EngineException&) {
        throw;
    } catch (const std::exception& error) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    std::string("KiCad's ERC failed: ") + error.what());
    }
    return schematic::MakeErcReport(std::move(findings), std::move(disabled), std::move(skipped));
}

void RemoveErcMarkers(SchematicLoader& loader)
{
    SCH_SCREENS screens(loader.GetSchematic().Root());
    screens.DeleteAllMarkers(MARKER_BASE::MARKER_ERC, /* aIncludeExclusions */ true);
}

} // namespace perfboard::kicad_sch
