// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/BoardRenderer.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/RenderOverlay.hpp"
#include "perfboard/kicad/ScratchFolder.hpp"

#include <algorithm>
#include <board.h>
#include <chrono>
#include <cmath>
#include <footprint.h>
#include <fstream>
#include <geometry/shape_poly_set.h>
#include <jobs/job_export_pcb_png.h>
#include <ki_exception.h>
#include <layer_ids.h>
#include <limits>
#include <lset.h>
#include <memory>
#include <pcb_painter.h>
#include <pcb_plot_params.h>
#include <pcb_plotter.h>
#include <pcbplot.h>
#include <plotters/plotter_png.h>
#include <plotters/plotters_pslike.h>
#include <reporter.h>
#include <settings/color_settings.h>
#include <settings/settings_manager.h>
#include <sstream>
#include <string>
#include <utility>

namespace perfboard::kicad {

namespace {

using Clock = std::chrono::steady_clock;

// Around the default view: the board's edge lines are drawn half outside the outline.
constexpr std::int64_t k_marginNm = 1'000'000;
constexpr double k_nmPerInch = 25.4e6;

std::string ToText(const wxString& text)
{
    return text.utf8_string();
}

std::string ReadBytes(const std::filesystem::path& path)
{
    const std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw core::EngineException(core::ErrorCode::k_Internal, "KiCad wrote no picture: " + path.string());
    }
    std::ostringstream bytes;
    bytes << in.rdbuf();
    return bytes.str();
}

// The layers to draw, checked against the board.
LSEQ PlotLayers(const BOARD& board, const std::vector<int>& requested)
{
    if (requested.empty()) {
        return {B_Cu, F_Cu, F_SilkS, Edge_Cuts}; // the first at the bottom: a view from the top
    }
    LSEQ layers;
    for (const int number : requested) {
        if (number < 0 || number >= PCB_LAYER_ID_COUNT ||
            !board.IsLayerEnabled(static_cast<PCB_LAYER_ID>(number))) {
            std::string known;
            for (const PCB_LAYER_ID layer : board.GetEnabledLayers().UIOrder()) {
                known += (known.empty() ? "" : ", ") + std::to_string(layer) + " " +
                         ToText(board.GetLayerName(layer));
            }
            throw core::EngineException(core::ErrorCode::k_InvalidArgument, "the board has no layer " +
                                                                                std::to_string(number) +
                                                                                "; its layers: " + known);
        }
        const auto layer = static_cast<PCB_LAYER_ID>(number);
        if (std::find(layers.begin(), layers.end(), layer) == layers.end()) {
            layers.push_back(layer);
        }
    }
    return layers;
}

// The board outline's box joined with every footprint's box (parts off the board, such as a heap waiting to
// be placed, must show), with a margin. Outline corners, not BBox(): KiCad's BBox() of the outline adds its
// line width (ModelBuilder does the same). With no closed outline and no footprints, the whole board's box.
BOX2I DefaultRegion(BOARD& board)
{
    std::optional<BOX2I> box;
    const auto merge = [&box](const BOX2I& more) {
        if (box) {
            box->Merge(more);
        } else {
            box = more;
        }
    };
    SHAPE_POLY_SET outlines;
    if (board.GetBoardPolygonOutlines(outlines, /* aInferOutlineIfNecessary */ false)) {
        for (int i = 0; i < outlines.OutlineCount(); ++i) {
            const SHAPE_LINE_CHAIN& outline = outlines.COutline(i);
            for (int k = 0; k < outline.PointCount(); ++k) {
                merge(BOX2I(outline.CPoint(k), VECTOR2I(0, 0)));
            }
        }
    }
    for (const FOOTPRINT* footprint : board.Footprints()) {
        merge(footprint->GetBoundingBox(/* aIncludeText */ false));
    }
    BOX2I region =
        box ? *box : board.ComputeBoundingBox(/* aBoardEdgesOnly */ false, /* aPhysicalLayersOnly */ false);
    region.Inflate(static_cast<int>(k_marginNm));
    return region;
}

BOX2I ToBox(const RenderBox& region)
{
    if (region.maxXNm <= region.minXNm || region.maxYNm <= region.minYNm) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "the region is empty (max must exceed min)");
    }
    constexpr std::int64_t k_limit = std::numeric_limits<int>::max() / 2; // KiCad's coordinates are 32-bit
    for (const std::int64_t value : {region.minXNm, region.minYNm, region.maxXNm, region.maxYNm}) {
        if (value < -k_limit || value > k_limit) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        "the region is outside KiCad's range");
        }
    }
    return {VECTOR2I(static_cast<int>(region.minXNm), static_cast<int>(region.minYNm)),
            VECTOR2I(static_cast<int>(region.maxXNm - region.minXNm),
                     static_cast<int>(region.maxYNm - region.minYNm))};
}

RenderBox ToRenderBox(const BOX2I& box)
{
    return {box.GetLeft(), box.GetTop(), box.GetRight(), box.GetBottom()};
}

// The plot options `kicad-cli pcb export png --theme _builtin_default` uses with its other options at their
// defaults (command_pcb_export_png.cpp), made by KiCad's own PlotJobToPlotOpts. Throws if KiCad reports a
// problem (such as a missing theme: it would then fall back to the user's PCB editor theme).
PCB_PLOT_PARAMS KicadCliOptions(const LSEQ& layers)
{
    JOB_EXPORT_PCB_PNG job;
    job.m_genMode = JOB_EXPORT_PCB_PNG::GEN_MODE::SINGLE;
    job.m_colorTheme = COLOR_SETTINGS::COLOR_BUILTIN_DEFAULT;
    // The command line's flags, which default to off (the job's own defaults differ for these two).
    job.m_sketchDNPFPsOnFabLayers = false;
    job.m_useBackgroundColor = false;
    job.m_plotLayerSequence = layers;
    WX_STRING_REPORTER reporter;
    PCB_PLOT_PARAMS options;
    PCB_PLOTTER::PlotJobToPlotOpts(options, &job, reporter);
    if (reporter.HasMessage()) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "KiCad's plot options: " + ToText(reporter.GetMessages()));
    }
    return options;
}

// For our own pictures: kicad-cli's options, with the theme's background and no page frame.
PCB_PLOT_PARAMS PictureOptions(const LSEQ& layers, const ImageFormat format)
{
    PCB_PLOT_PARAMS options = KicadCliOptions(layers);
    options.SetPlotFrameRef(false);
    options.SetBackgroundColor(options.ColorSettings()->GetColor(LAYER_PCB_BACKGROUND));
    if (format == ImageFormat::k_Svg) {
        options.SetFormat(PLOT_FORMAT::SVG);
    }
    return options;
}

// What StartPlotBoard gives every plotter (plot_board_layers.cpp): colours, hairline width, dash ratios.
std::unique_ptr<KIGFX::PCB_RENDER_SETTINGS> MakeRenderSettings(const PCB_PLOT_PARAMS& options,
                                                               const wxString& layerName)
{
    auto settings = std::make_unique<KIGFX::PCB_RENDER_SETTINGS>();
    settings->LoadColors(options.ColorSettings());
    settings->SetDefaultPenWidth(pcbIUScale.mmToIU(0.0212)); // hairline at 1200 dpi, as KiCad
    settings->SetLayerName(layerName);
    settings->SetDashLengthRatio(options.GetDashedLineDashRatio());
    settings->SetGapLengthRatio(options.GetDashedLineGapRatio());
    return settings;
}

// Our own picture: the part of the board drawn, and what goes on top (D1-T15).
struct Drawing
{
    BOX2I region;
    const RenderMarks* marks = nullptr; // never null
    std::vector<int> netCodes;          // the highlighted nets', checked
};

// With highlighted nets, the board under them is drawn in a dimmed copy of the theme, which must outlive the
// plot (`options` points to it).
std::unique_ptr<COLOR_SETTINGS> DimForHighlights(PCB_PLOT_PARAMS& options, const Drawing& drawing)
{
    if (drawing.netCodes.empty()) {
        return nullptr;
    }
    std::unique_ptr<COLOR_SETTINGS> dimmed = DimmedTheme(*options.ColorSettings());
    options.SetColorSettings(dimmed.get());
    return dimmed;
}

// The drawing, after the plotter has started: the way PCB_PLOTTER::Plot does it after StartPlotBoard
// (pcb_plotter.cpp), without its changes to the board, then our marks on top (`drawing`, if not null). Any
// failure inside KiCad becomes our exception. Returns how many findings were marked.
std::int32_t DrawAndFinish(BOARD& board, PLOTTER& plotter, const LSEQ& layers, const PCB_PLOT_PARAMS& options,
                           const Drawing* drawing)
{
    plotter.SetLayer(layers.front());
    std::int32_t findingsMarked = 0;
    try {
        PlotBoardLayers(&board, &plotter, layers, options);
        if (drawing != nullptr) {
            findingsMarked =
                DrawOverlay(board, plotter, layers, *drawing->marks, drawing->netCodes, drawing->region);
        }
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "KiCad failed to draw: " + KicadErrorText(error));
    } catch (const std::exception& error) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    std::string("KiCad failed to draw: ") + error.what());
    }
    if (!plotter.EndPlot()) {
        throw core::EngineException(core::ErrorCode::k_Internal, "KiCad's plotter didn't finish the picture");
    }
    return findingsMarked;
}

std::int32_t Draw(BOARD& board, PLOTTER& plotter, const LSEQ& layers, const PCB_PLOT_PARAMS& options,
                  const Drawing& drawing, const std::filesystem::path& file)
{
    if (!plotter.OpenFile(wxString::FromUTF8(file.string())) || !plotter.StartPlot(wxT("1"))) {
        throw core::EngineException(core::ErrorCode::k_Internal, "KiCad's plotter didn't start");
    }
    return DrawAndFinish(board, plotter, layers, options, &drawing);
}

void SetUpPlotter(PLOTTER& plotter, const BOARD& board, const PCB_PLOT_PARAMS& options,
                  const VECTOR2I& offset)
{
    plotter.SetPageSettings(board.GetPageSettings());
    plotter.SetViewport(offset, pcbIUScale.IU_PER_MILS / 10, /* aScale */ 1.0, /* aMirror */ false);
    plotter.SetCreator(wxT("PCBNEW"));
    plotter.SetColorMode(!options.GetBlackAndWhite());
    plotter.SetTextMode(options.GetTextMode());
}

std::int32_t PixelsFor(const std::int64_t lengthNm, const std::int32_t dpi)
{
    return static_cast<std::int32_t>(std::llround(static_cast<double>(lengthNm) * dpi / k_nmPerInch));
}

void RenderPng(BOARD& board, const LSEQ& layers, const Drawing& drawing, const std::int32_t widthPx,
               const std::filesystem::path& file, RenderedImage& image)
{
    const BOX2I& region = drawing.region;
    if (widthPx < 1 || widthPx > BoardRenderer::k_maxWidthPx) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "width_px must be 1-" + std::to_string(BoardRenderer::k_maxWidthPx));
    }
    const double inches = static_cast<double>(region.GetWidth()) / k_nmPerInch;
    image.dpi = static_cast<std::int32_t>(
        std::lround(std::clamp(widthPx / inches, double{MIN_PNG_DPI}, double{MAX_PNG_DPI})));
    image.widthPx = PixelsFor(region.GetWidth(), image.dpi);
    image.heightPx = PixelsFor(region.GetHeight(), image.dpi);
    const std::int64_t pixels = std::int64_t{image.widthPx} * image.heightPx;
    if (image.widthPx < 1 || image.heightPx < 1 || image.widthPx > BoardRenderer::k_maxWidthPx ||
        image.heightPx > BoardRenderer::k_maxHeightPx || pixels > BoardRenderer::k_maxPixels) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "the picture would be " + std::to_string(image.widthPx) + " x " +
                                        std::to_string(image.heightPx) +
                                        " px: pick a smaller width or region");
    }
    PCB_PLOT_PARAMS options = PictureOptions(layers, ImageFormat::k_Png);
    const std::unique_ptr<COLOR_SETTINGS> dimmed = DimForHighlights(options, drawing);
    const std::unique_ptr<KIGFX::PCB_RENDER_SETTINGS> settings = // before the plotter, which points to it
        MakeRenderSettings(options, board.GetLayerName(layers.front()));
    PNG_PLOTTER plotter;
    plotter.SetResolution(image.dpi); // before SetViewport, which reads it
    plotter.SetPixelSize(image.widthPx, image.heightPx);
    plotter.SetAntialias(options.GetPngAntialias());
    plotter.SetBackgroundColor(options.GetBackgroundColor());
    plotter.SetRenderSettings(settings.get());
    SetUpPlotter(plotter, board, options, region.GetOrigin());
    image.findingsMarked = Draw(board, plotter, layers, options, drawing, file);
}

void RenderSvg(BOARD& board, const LSEQ& layers, const Drawing& drawing, const std::filesystem::path& file,
               RenderedImage& image)
{
    PCB_PLOT_PARAMS options = PictureOptions(layers, ImageFormat::k_Svg);
    const std::unique_ptr<COLOR_SETTINGS> dimmed = DimForHighlights(options, drawing);
    const std::unique_ptr<KIGFX::PCB_RENDER_SETTINGS> settings = // before the plotter, which points to it
        MakeRenderSettings(options, board.GetLayerName(layers.front()));
    SVG_PLOTTER plotter;
    plotter.SetRenderSettings(settings.get());
    SetUpPlotter(plotter, board, options, VECTOR2I(0, 0));
    plotter.SetPlotBBox(drawing.region); // the viewBox: the region (plotter.h)
    plotter.SetSvgCoordinatesFormat(options.GetSvgPrecision());
    image.findingsMarked = Draw(board, plotter, layers, options, drawing, file);
}

// kicad-cli's picture: StartPlotBoard with its options (the board's page, 1:1, the page frame).
void RenderKicadPage(BOARD& board, const LSEQ& layers, const std::filesystem::path& file,
                     RenderedImage& image)
{
    const PCB_PLOT_PARAMS options = KicadCliOptions(layers);
    const wxString layerName = board.GetLayerName(layers.front());
    std::unique_ptr<PLOTTER> plotter(StartPlotBoard(&board, &options, layers.front(), layerName,
                                                    wxString::FromUTF8(file.string()), layerName,
                                                    wxEmptyString, layerName, wxT("1"), /* aPageCount */ 1));
    if (plotter == nullptr) {
        throw core::EngineException(core::ErrorCode::k_Internal, "KiCad's plotter didn't start");
    }
    // StartPlotBoard made the render settings for us; they must outlive nothing but this function.
    const std::unique_ptr<KIGFX::RENDER_SETTINGS> settings(plotter->RenderSettings());
    static_cast<void>(DrawAndFinish(board, *plotter, layers, options, /* drawing */ nullptr));
    if (plotter->GetPlotterType() != PLOT_FORMAT::PNG) {
        throw core::EngineException(core::ErrorCode::k_Internal, "KiCad made no PNG plotter");
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): checked above, as KiCad does (§9.1)
    const auto& png = static_cast<const PNG_PLOTTER&>(*plotter);
    image.widthPx = png.GetPixelWidth();
    image.heightPx = png.GetPixelHeight();
    image.dpi = png.GetResolution();
}

// KiCad's SVG title holds the date and time (SVG_plotter.cpp); the same picture must give the same bytes.
void TakeOutSvgDate(std::string& svg)
{
    const std::size_t begin = svg.find("<title>");
    const std::size_t end = svg.find("</title>", begin);
    if (begin != std::string::npos && end != std::string::npos) {
        svg.replace(begin, end - begin, "<title>SVG Image created as image.svg ");
    }
}

} // namespace

std::filesystem::path BoardRenderer::ScratchRoot()
{
    return ScratchFolder::ProcessFolder("render");
}

RenderedImage BoardRenderer::Render(const RenderSpec& spec)
{
    const Clock::time_point start = Clock::now();
    RenderedImage image;
    const LSEQ layers = PlotLayers(*m_board, spec.layers);
    for (const PCB_LAYER_ID layer : layers) {
        image.layers.push_back(layer);
        image.layerNames.push_back(ToText(m_board->GetLayerName(layer)));
    }
    const ScratchFolder scratch("render");
    const bool isSvg = spec.format == ImageFormat::k_Svg;
    const std::filesystem::path file = scratch.GetPathConst() / (isSvg ? "image.svg" : "image.png");
    if (spec.isKicadPage) {
        if (isSvg || spec.region || !spec.marks.IsEmpty()) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        "KiCad's page is for a whole-board PNG with no marks only");
        }
        RenderKicadPage(*m_board, layers, file, image);
        const PAGE_INFO& page = m_board->GetPageSettings();
        image.region = {0, 0, page.GetWidthIU(pcbIUScale.IU_PER_MILS),
                        page.GetHeightIU(pcbIUScale.IU_PER_MILS)};
    } else {
        const Drawing drawing{spec.region ? ToBox(*spec.region) : DefaultRegion(*m_board), &spec.marks,
                              HighlightNetCodes(*m_board, spec.marks.highlightNets)};
        image.region = ToRenderBox(drawing.region);
        if (isSvg) {
            RenderSvg(*m_board, layers, drawing, file, image);
        } else {
            RenderPng(*m_board, layers, drawing, spec.widthPx == 0 ? k_defaultWidthPx : spec.widthPx, file,
                      image);
        }
    }
    image.bytes = ReadBytes(file);
    if (isSvg) {
        TakeOutSvgDate(image.bytes);
    }
    image.durationMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    return image;
}

} // namespace perfboard::kicad
