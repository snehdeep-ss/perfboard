// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/SchematicSheets.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/KicadSchText.hpp"
#include "perfboard/kicad_sch/SchematicNetlist.hpp"

#include <algorithm>
#include <base_units.h>
#include <cmath>
#include <core/typeinfo.h>
#include <cstdio>
#include <drawing_sheet/ds_data_model.h>
#include <eeschema_settings.h>
#include <filesystem>
#include <font/kicad_font_name.h>
#include <format>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <page_info.h>
#include <plotters/plotter_png.h>
#include <project.h>
#include <reporter.h>
#include <sch_label.h>
#include <sch_plotter.h>
#include <sch_render_settings.h>
#include <sch_screen.h>
#include <sch_sheet.h>
#include <sch_sheet_path.h>
#include <sch_symbol.h>
#include <schematic.h>
#include <schematic_settings.h>
#include <set>
#include <settings/color_settings.h>
#include <settings/settings_manager.h>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <widgets/report_severity.h>

namespace perfboard::kicad_sch {

namespace {

constexpr double k_milsPerInch = 1'000.0;
// The plot job's smallest pen width (common/jobs/job_export_sch_plot.cpp: m_minPenWidth).
constexpr int k_minPenWidth = 847;

// "power" or "/power" as KiCad writes a sheet's path: "/power/"; "" and "/" are the root.
std::string AsPath(const std::string& sheet)
{
    if (sheet.empty() || sheet == "/") {
        return "/";
    }
    std::string path = sheet.front() == '/' ? sheet : "/" + sheet;
    if (path.back() != '/') {
        path += '/';
    }
    return path;
}

// Every sheet path of the project as KiCad writes it, sorted.
std::vector<std::string> SheetPaths(const SCH_SHEET_LIST& hierarchy)
{
    std::vector<std::string> paths;
    for (const SCH_SHEET_PATH& path : hierarchy) {
        paths.push_back(ToText(path.PathHumanReadable()));
    }
    std::ranges::sort(paths);
    return paths;
}

// The sheet named `sheet` (see the header).
SCH_SHEET_PATH FindSheet(const SCH_SHEET_LIST& hierarchy, const std::string& sheet)
{
    const std::string wanted = AsPath(sheet);
    std::vector<const SCH_SHEET_PATH*> byName;
    for (const SCH_SHEET_PATH& path : hierarchy) {
        if (ToText(path.PathHumanReadable()) == wanted) {
            return path;
        }
        if (path.size() > 1 && sheet.find('/') == std::string::npos &&
            ToText(path.Last()->GetName()) == sheet) {
            byName.push_back(&path);
        }
    }
    if (byName.size() == 1) {
        return *byName.front();
    }
    std::string known;
    for (const std::string& path : SheetPaths(hierarchy)) {
        known += (known.empty() ? "" : ", ") + path;
    }
    throw core::EngineException(core::ErrorCode::k_NotFound,
                                std::format("{} sheet \"{}\" (the sheets: {})",
                                            byName.empty() ? "no" : "more than one", sheet, known));
}

// The labels and power symbols on the sheet's page.
std::vector<schematic::SheetLabel> ReadLabels(const SCH_SHEET_PATH& path)
{
    std::vector<schematic::SheetLabel> labels;
    for (SCH_ITEM* item : path.LastScreen()->Items()) {
        schematic::SheetLabel label;
        switch (item->Type()) {
        case SCH_GLOBAL_LABEL_T:
            label.kind = "global";
            break;
        case SCH_LABEL_T:
            label.kind = "local";
            break;
        case SCH_HIER_LABEL_T:
            label.kind = "hierarchical";
            break;
        case SCH_SYMBOL_T: {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad type checked by Type().
            const auto& symbol = static_cast<const SCH_SYMBOL&>(*item);
            if (!symbol.IsPower()) {
                continue;
            }
            label.kind = "power";
            label.text = ToText(symbol.GetValue(&path, RAW_VALUE));
            break;
        }
        default:
            continue;
        }
        if (label.text.empty()) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): one of the label types above.
            label.text = ToText(static_cast<const SCH_LABEL_BASE&>(*item).GetText());
        }
        label.xNm = schIUScale.IUToNm(item->GetPosition().x);
        label.yNm = schIUScale.IUToNm(item->GetPosition().y);
        labels.push_back(std::move(label));
    }
    return labels;
}

// The plot job's render settings (EESCHEMA_JOBS_HANDLER::InitRenderSettings and JobExportPlot), the default
// theme and drawing sheet, then every cached text box measured again with the default font.
void InitRenderSettings(SCH_RENDER_SETTINGS& settings, SCHEMATIC& schematic)
{
    settings.LoadColors(::GetColorSettings(wxEmptyString));
    settings.m_ShowHiddenPins = false;
    settings.m_ShowHiddenFields = false;
    settings.m_ShowPinAltIcons = false;
    const SCHEMATIC_SETTINGS& own = schematic.Settings();
    settings.SetDefaultPenWidth(own.m_DefaultLineWidth);
    settings.m_LabelSizeRatio = own.m_LabelSizeRatio;
    settings.m_TextOffsetRatio = own.m_TextOffsetRatio;
    settings.m_PinSymbolSize = own.m_PinSymbolSize;
    settings.m_ShowDNPMarkers = own.m_ShowDNPMarkers;
    settings.SetDashLengthRatio(own.m_DashedLineDashRatio);
    settings.SetGapLengthRatio(own.m_DashedLineGapRatio);
    if (own.m_SchDrawingSheetFileName == wxS("empty.kicad_wks")) {
        DS_DATA_MODEL::GetTheInstance().SetEmptyLayout();
    } else {
        wxString message;
        // A relative drawing sheet is the project's: never the engine's working folder (kicad-cli runs in
        // the user's own folder, which the worker never is).
        if (!DS_DATA_MODEL::GetTheInstance().LoadFromName(
                own.m_SchDrawingSheetFileName, schematic.Project().GetProjectPath(), &schematic.Project(),
                {schematic.GetEmbeddedFiles()}, &message)) {
            // As kicad-cli: the error is told (here on the worker's standard error) and the picture is made
            // anyway, with KiCad's default frame.
            static_cast<void>(
                std::fputs(("note: KiCad could not load the project's drawing sheet, so the default "
                            "is drawn: " +
                            ToText(message) + "\n")
                               .c_str(),
                           stderr));
            DS_DATA_MODEL::GetTheInstance().SetDefaultLayout();
        }
    }
    const auto* appSettings = GetAppSettings<EESCHEMA_SETTINGS>("eeschema");
    settings.SetDefaultFont(appSettings != nullptr ? appSettings->m_Appearance.default_font
                                                   : wxString(KICAD_FONT_NAME));
    settings.SetMinPenWidth(k_minPenWidth);
    SCH_SCREENS screens(schematic.Root());
    for (SCH_SCREEN* screen = screens.GetFirst(); screen != nullptr; screen = screens.GetNext()) {
        for (SCH_ITEM* item : screen->Items()) {
            item->ClearCaches();
        }
        for (const auto& [name, librarySymbol] : screen->GetLibSymbols()) {
            librarySymbol->ClearCaches();
        }
    }
}

std::string ReadBytes(const std::filesystem::path& file)
{
    const std::ifstream in(file, std::ios::binary);
    std::ostringstream bytes;
    bytes << in.rdbuf();
    if (!in || !bytes) {
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    "KiCad's plotter wrote no file " + file.string());
    }
    return bytes.str();
}

// KiCad's SVG title holds the date and time (SVG_plotter.cpp); the same picture must give the same bytes.
void TakeOutSvgDate(std::string& svg)
{
    const std::size_t begin = svg.find("<title>");
    const std::size_t end = svg.find("</title>", begin);
    if (begin != std::string::npos && end != std::string::npos) {
        svg.replace(begin, end - begin, "<title>SVG Image created as sheet.svg ");
    }
}

// Removes the scratch folder when it goes (nothing is left behind, on a throw too).
class ScratchRemover
{
public:
    explicit ScratchRemover(std::filesystem::path folder) : m_folder(std::move(folder)) {}
    ~ScratchRemover()
    {
        std::error_code ignored;
        std::filesystem::remove_all(m_folder, ignored);
    }
    ScratchRemover(const ScratchRemover&) = delete;
    ScratchRemover& operator=(const ScratchRemover&) = delete;
    ScratchRemover(ScratchRemover&&) = delete;
    ScratchRemover& operator=(ScratchRemover&&) = delete;

private:
    std::filesystem::path m_folder;
};

} // namespace

schematic::SheetView ViewSheet(SCHEMATIC& schematic, const std::string& sheet)
{
    const SCH_SHEET_LIST hierarchy = schematic.Hierarchy();
    const SCH_SHEET_PATH path = FindSheet(hierarchy, sheet);
    return schematic::MakeSheetView(ReadDesign(schematic), ToText(path.PathHumanReadable()),
                                    SheetPaths(hierarchy), ReadLabels(path));
}

schematic::RenderedSheet PlotSheet(SCHEMATIC& schematic, const std::string& sheet, const bool isSvg,
                                   const std::int32_t widthPx, const std::filesystem::path& scratchFolder)
{
    if (widthPx < 0 || widthPx > k_maxSheetWidthPx) {
        throw core::EngineException(
            core::ErrorCode::k_InvalidArgument,
            std::format("width_px {} is out of range (0 or 1 to {})", widthPx, k_maxSheetWidthPx));
    }
    const SCH_SHEET_LIST hierarchy = schematic.Hierarchy();
    const SCH_SHEET_PATH path = FindSheet(hierarchy, sheet);
    const PAGE_INFO& page = path.LastScreen()->GetPageSettings();
    schematic::RenderedSheet rendered;
    rendered.sheetPath = ToText(path.PathHumanReadable());
    rendered.isSvg = isSvg;
    rendered.pageWidthNm = schIUScale.IUToNm(page.GetWidthIU(schIUScale.IU_PER_MILS));
    rendered.pageHeightNm = schIUScale.IUToNm(page.GetHeightIU(schIUScale.IU_PER_MILS));

    std::filesystem::create_directories(scratchFolder);
    const ScratchRemover remover(scratchFolder);
    const std::filesystem::path file = scratchFolder / (isSvg ? "sheet.svg" : "sheet.png");
    SCH_RENDER_SETTINGS settings;
    InitRenderSettings(settings, schematic);
    SCH_PLOT_OPTS options;
    options.m_plotAll = false;
    options.m_plotDrawingSheet = true;
    options.m_sheetPath = path;
    options.m_outputDirectory = wxEmptyString;
    options.m_outputFile = ToWx(file);
    options.m_pageSizeSelect = PAGE_SIZE_AUTO;
    if (!isSvg) {
        const double inches = page.GetWidthMils() / k_milsPerInch;
        const std::int32_t wanted = widthPx == 0 ? k_defaultSheetWidthPx : widthPx;
        rendered.dpi = static_cast<std::int32_t>(
            std::lround(std::clamp(wanted / inches, double{MIN_PNG_DPI}, double{MAX_PNG_DPI})));
        options.m_pngDPI = rendered.dpi;
        // As SCH_PLOTTER::plotOneSheetPNG works out its pixels.
        rendered.widthPx =
            static_cast<std::int32_t>(std::lround(page.GetWidthMils() * rendered.dpi / k_milsPerInch));
        rendered.heightPx =
            static_cast<std::int32_t>(std::lround(page.GetHeightMils() * rendered.dpi / k_milsPerInch));
    }
    // The plotter sets KiCad's current sheet back to the one it found when it ends; it must be a real one.
    if (schematic.CurrentSheet().empty()) {
        schematic.SetCurrentSheet(FindSheet(hierarchy, "/"));
    }
    WX_STRING_REPORTER reporter;
    SCH_PLOTTER plotter(&schematic);
    plotter.Plot(isSvg ? PLOT_FORMAT::SVG : PLOT_FORMAT::PNG, options, &settings, &reporter);
    if (reporter.HasMessageOfSeverity(RPT_SEVERITY_ERROR) || !std::filesystem::exists(file)) {
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    "KiCad's plotter failed: " + ToText(reporter.GetMessages()));
    }
    rendered.bytes = ReadBytes(file);
    if (isSvg) {
        TakeOutSvgDate(rendered.bytes);
    }
    return rendered;
}

namespace {

// KiCad's paper of the same name (common/page_info.cpp: every standard page is landscape).
PAGE_SIZE_TYPE PaperOf(const schematic::PageSize page) noexcept
{
    switch (page) {
    case schematic::PageSize::k_A3:
        return PAGE_SIZE_TYPE::A3;
    case schematic::PageSize::k_A2:
        return PAGE_SIZE_TYPE::A2;
    case schematic::PageSize::k_A1:
        return PAGE_SIZE_TYPE::A1;
    }
    return PAGE_SIZE_TYPE::A3;
}

} // namespace

void SetSheetPages(SCHEMATIC& schematic, const schematic::SchematicLayout& before,
                   const schematic::SchematicLayout& after)
{
    std::set<std::string> sheets;
    for (const auto* layout : {&before, &after}) {
        for (const schematic::SheetPage& page : layout->pages) {
            sheets.insert(page.sheet);
        }
    }
    const SCH_SHEET_LIST hierarchy = schematic.Hierarchy();
    const std::vector<std::string> known = SheetPaths(hierarchy);
    for (const std::string& sheet : sheets) {
        const schematic::PageSize page = schematic::PageOfSheet(after, sheet);
        if (page == schematic::PageOfSheet(before, sheet)) {
            continue;
        }
        // B873 item 3 (M8b2-T7): a sheet with a page only in the layout before, which the schematic no longer
        // has, is gone with its page: nothing to set. One the layout after names must be there (a throw).
        const bool isNamedAfter =
            std::ranges::find(after.pages, sheet, &schematic::SheetPage::sheet) != after.pages.end();
        if (!isNamedAfter && std::ranges::find(known, AsPath(sheet)) == known.end() && !sheet.empty()) {
            continue;
        }
        PAGE_INFO paper;
        static_cast<void>(paper.SetType(PaperOf(page)));
        FindSheet(hierarchy, sheet).LastScreen()->SetPageSettings(paper);
    }
}

} // namespace perfboard::kicad_sch
