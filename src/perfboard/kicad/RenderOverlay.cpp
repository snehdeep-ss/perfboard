// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/RenderOverlay.hpp"

#include "perfboard/core/EngineException.hpp"

#include <algorithm>
#include <array>
#include <board.h>
#include <board_design_settings.h>
#include <font/font.h>
#include <font/text_attributes.h>
#include <footprint.h>
#include <gal/color4d.h>
#include <geometry/shape_poly_set.h>
#include <layer_ids.h>
#include <netinfo.h>
#include <pad.h>
#include <pcb_track.h>
#include <plotters/plotter.h>
#include <utility>
#include <zone.h>

namespace perfboard::kicad {

namespace {

using KIGFX::COLOR4D;

// How much of a dimmed colour is left; the rest is the background.
constexpr double k_keptShare = 1.0 / 3.0;

constexpr std::uint32_t k_findingColour = 0xFF00FF; // magenta
constexpr std::uint32_t k_outlineColour = 0xFFFFFF;
constexpr std::uint32_t k_greenColour = 0x00D000;
constexpr std::uint32_t k_amberColour = 0xFFB000;
constexpr std::uint32_t k_redColour = 0xFF3030;

COLOR4D Rgb(const std::uint32_t rgb)
{
    const auto part = [rgb](const int shift) { return static_cast<double>((rgb >> shift) & 0xFFU) / 255.0; };
    return {part(16), part(8), part(0), 1.0};
}

COLOR4D LineColourOf(const LineColour colour)
{
    switch (colour) {
    case LineColour::k_Green:
        return Rgb(k_greenColour);
    case LineColour::k_Amber:
        return Rgb(k_amberColour);
    case LineColour::k_Red:
        return Rgb(k_redColour);
    }
    return Rgb(k_redColour);
}

// Mark sizes as shares of the picture's longer side.
struct MarkSizes
{
    int ringDiameterNm = 0;
    int lineWidthNm = 0;
    int textHeightNm = 0;
};

MarkSizes SizesFor(const BOX2I& region)
{
    const auto sideNm =
        static_cast<int>(std::max(region.GetWidth(), region.GetHeight())); // within KiCad's range
    return {sideNm / 40, std::max(sideNm / 700, 1), sideNm / 90};
}

VECTOR2I ToKicad(const RenderPoint& point)
{
    return {static_cast<int>(point.xNm), static_cast<int>(point.yNm)};
}

void PlotFilled(PLOTTER& plotter, SHAPE_POLY_SET& polygon)
{
    if (polygon.HasHoles()) {
        polygon.Fracture(); // one outline per piece, the holes joined to it: what PlotPoly can fill
    }
    for (int i = 0; i < polygon.OutlineCount(); ++i) {
        plotter.PlotPoly(polygon.COutline(i), FILL_T::FILLED_SHAPE, 0, nullptr);
    }
}

// One net's zone fills, tracks, arcs, vias and pads on one copper layer, filled in the plotter's colour.
void DrawNetCopper(const BOARD& board, PLOTTER& plotter, const PCB_LAYER_ID layer, const int netCode)
{
    const int maxError = board.GetDesignSettings().m_MaxError;
    for (const ZONE* zone : board.Zones()) {
        if (zone->GetNetCode() == netCode && !zone->GetIsRuleArea() && zone->HasFilledPolysForLayer(layer)) {
            SHAPE_POLY_SET fill = *zone->GetFilledPolysList(layer);
            PlotFilled(plotter, fill);
        }
    }
    for (const PCB_TRACK* track : board.Tracks()) {
        if (track->GetNetCode() == netCode && track->IsOnLayer(layer)) {
            SHAPE_POLY_SET shape;
            track->TransformShapeToPolygon(shape, layer, 0, maxError, ERROR_INSIDE);
            PlotFilled(plotter, shape);
        }
    }
    for (const FOOTPRINT* footprint : board.Footprints()) {
        for (const PAD* pad : footprint->Pads()) {
            if (pad->GetNetCode() == netCode && pad->IsOnLayer(layer)) {
                SHAPE_POLY_SET shape;
                pad->TransformShapeToPolygon(shape, layer, 0, maxError, ERROR_INSIDE);
                PlotFilled(plotter, shape);
            }
        }
    }
}

void SetLineStyle(PLOTTER& plotter, const int width, const bool isDashed)
{
    plotter.SetDash(width, isDashed ? LINE_STYLE::DASH : LINE_STYLE::SOLID);
}

// Findings of one rule close together share one ring, labelled with their count.
struct Ring
{
    VECTOR2I centre;
    const std::string* label = nullptr; // the rule's name, in the marks
    std::int32_t count = 0;
};

bool IsInside(const RenderPoint& at, const BOX2I& region)
{
    return at.xNm >= region.GetLeft() && at.xNm <= region.GetRight() && at.yNm >= region.GetTop() &&
           at.yNm <= region.GetBottom();
}

// The rings for the first k_maxFindingMarks findings inside `region`; `marked` gets how many findings they
// hold.
std::vector<Ring> GroupFindings(const std::vector<FindingMark>& findings, const BOX2I& region,
                                const MarkSizes& sizes, std::int32_t& marked)
{
    std::vector<Ring> rings;
    marked = 0;
    for (const FindingMark& finding : findings) {
        if (marked == BoardRenderer::k_maxFindingMarks) {
            break;
        }
        if (!IsInside(finding.at, region)) {
            continue;
        }
        const VECTOR2I at = ToKicad(finding.at);
        const auto near = std::ranges::find_if(rings, [&](const Ring& ring) {
            return *ring.label == finding.label &&
                   (ring.centre - at).EuclideanNorm() <= sizes.ringDiameterNm / 2;
        });
        if (near != rings.end()) {
            ++near->count;
        } else {
            rings.push_back({at, &finding.label, 1});
        }
        ++marked;
    }
    return rings;
}

std::int32_t DrawFindings(PLOTTER& plotter, const std::vector<FindingMark>& findings, const BOX2I& region,
                          const MarkSizes& sizes)
{
    std::int32_t marked = 0;
    const std::vector<Ring> rings = GroupFindings(findings, region, sizes, marked);
    SetLineStyle(plotter, sizes.lineWidthNm, false);
    TEXT_ATTRIBUTES attributes;
    attributes.m_Size = VECTOR2I(sizes.textHeightNm, sizes.textHeightNm);
    attributes.m_StrokeWidth = std::max(sizes.textHeightNm / 8, 1);
    attributes.m_Valign = GR_TEXT_V_ALIGN_CENTER;
    const KIFONT::FONT* font = KIFONT::FONT::GetFont(); // the default stroke font, as PlotText's
    const COLOR4D colour = Rgb(k_findingColour);
    plotter.SetColor(colour);
    for (const Ring& ring : rings) { // every ring before any label, so no ring covers a label
        plotter.Circle(ring.centre, sizes.ringDiameterNm, FILL_T::NO_FILL, 2 * sizes.lineWidthNm);
    }
    // A label is left out (its ring stays) where it would touch another, or where the same text is already
    // close by: a cluster of one rule's findings reads as one label.
    std::vector<std::pair<BOX2I, wxString>> labels;
    const int sameTextReachNm = 4 * sizes.ringDiameterNm;
    for (const Ring& ring : rings) {
        const wxString text = wxString::FromUTF8(*ring.label) +
                              (ring.count > 1 ? wxString::Format(wxT(" \u00D7%d"), ring.count) : wxString());
        const VECTOR2I size = font->StringBoundaryLimits(text, attributes.m_Size, attributes.m_StrokeWidth,
                                                         false, false, KIFONT::METRICS::Default());
        const int gapNm = sizes.ringDiameterNm / 2 + sizes.textHeightNm / 2;
        // To the right of the ring, or to its left where it would leave the picture.
        const bool isLeft = ring.centre.x + gapNm + size.x > region.GetRight();
        attributes.m_Halign = isLeft ? GR_TEXT_H_ALIGN_RIGHT : GR_TEXT_H_ALIGN_LEFT;
        const VECTOR2I anchor = ring.centre + VECTOR2I(isLeft ? -gapNm : gapNm, 0);
        BOX2I box(VECTOR2I(isLeft ? anchor.x - size.x : anchor.x, anchor.y - size.y / 2), size);
        box.Inflate(sizes.textHeightNm / 4);
        const auto isInTheWay = [&](const std::pair<BOX2I, wxString>& other) {
            return other.first.Intersects(box) ||
                   (other.second == text && other.first.Distance(ring.centre) <= sameTextReachNm);
        };
        if (std::ranges::any_of(labels, isInTheWay)) {
            continue;
        }
        labels.emplace_back(box, text);
        plotter.PlotText(anchor, colour, text, attributes);
    }
    return marked;
}

} // namespace

std::unique_ptr<COLOR_SETTINGS> DimmedTheme(const COLOR_SETTINGS& theme)
{
    auto dimmed = std::make_unique<COLOR_SETTINGS>(theme);
    const COLOR4D background = theme.GetColor(LAYER_PCB_BACKGROUND);
    for (int layer = 0; layer < GAL_LAYER_ID_END; ++layer) {
        const COLOR4D colour = theme.GetColor(layer);
        if (layer != LAYER_PCB_BACKGROUND && colour != COLOR4D::UNSPECIFIED) {
            dimmed->SetColor(layer, colour.Mix(background, k_keptShare));
        }
    }
    return dimmed;
}

std::vector<int> HighlightNetCodes(const BOARD& board, const std::vector<std::string>& names)
{
    if (names.size() > BoardRenderer::k_maxHighlightNets) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "at most " + std::to_string(BoardRenderer::k_maxHighlightNets) +
                                        " highlighted nets, one colour each");
    }
    std::vector<int> codes;
    for (const std::string& name : names) {
        const NETINFO_ITEM* net = board.FindNet(wxString::FromUTF8(name));
        if (net == nullptr || net->GetNetCode() <= 0) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        "the board has no net '" + name + "'");
        }
        if (std::ranges::find(codes, net->GetNetCode()) != codes.end()) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        "the net '" + name + "' is highlighted twice");
        }
        codes.push_back(net->GetNetCode());
    }
    return codes;
}

std::int32_t DrawOverlay(const BOARD& board, PLOTTER& plotter, const LSEQ& layers, const RenderMarks& marks,
                         const std::vector<int>& netCodes, const BOX2I& region)
{
    for (std::size_t i = 0; i < netCodes.size(); ++i) {
        plotter.SetColor(Rgb(k_highlightColours.at(i).rgb));
        for (const PCB_LAYER_ID layer : layers) {
            if (IsCopperLayer(layer)) {
                DrawNetCopper(board, plotter, layer, netCodes[i]);
            }
        }
    }
    const MarkSizes sizes = SizesFor(region);
    plotter.SetColor(Rgb(k_outlineColour));
    for (const OutlineMark& outline : marks.outlines) {
        std::vector<VECTOR2I> corners;
        corners.reserve(outline.corners.size() + 1);
        for (const RenderPoint& corner : outline.corners) {
            corners.push_back(ToKicad(corner));
        }
        if (corners.size() < 2) {
            continue;
        }
        corners.push_back(corners.front()); // closed
        SetLineStyle(plotter, sizes.lineWidthNm, outline.isDashed);
        plotter.PlotPoly(corners, FILL_T::NO_FILL, sizes.lineWidthNm, nullptr);
    }
    for (const LineMark& line : marks.lines) {
        plotter.SetColor(LineColourOf(line.colour));
        SetLineStyle(plotter, 2 * sizes.lineWidthNm, line.isDashed);
        plotter.PlotPoly(std::vector<VECTOR2I>{ToKicad(line.from), ToKicad(line.to)}, FILL_T::NO_FILL,
                         2 * sizes.lineWidthNm, nullptr);
    }
    return DrawFindings(plotter, marks.findings, region, sizes);
}

} // namespace perfboard::kicad
