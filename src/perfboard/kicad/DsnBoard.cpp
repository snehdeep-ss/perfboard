// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/DsnBoard.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/RoutingText.hpp"

#include <algorithm>
#include <board.h>
#include <board_design_settings.h>
#include <footprint.h>
#include <format>
#include <geometry/shape_poly_set.h>
#include <lset.h>
#include <netclass.h>
#include <pcb_shape.h>
#include <project/net_settings.h>
#include <richio.h>

namespace perfboard::kicad::dsn {

namespace {

// A KiCad point as the DSN writes it: micrometres, y up (specctra_export.cpp mapPt).
std::string DsnPoint(const VECTOR2I& point)
{
    return std::format(" {:.1f} {:.1f}", static_cast<double>(point.x) / 1000.0,
                       static_cast<double>(point.y) / -1000.0);
}

// A closed ring as DSN coordinates, its first point again at the end (as KiCad's export closes it).
std::string DsnRing(const SHAPE_LINE_CHAIN& ring)
{
    std::string points;
    for (int i = 0; i < ring.PointCount(); ++i) {
        points += DsnPoint(ring.CPoint(i));
    }
    if (ring.PointCount() > 0) {
        points += DsnPoint(ring.CPoint(0));
    }
    return points;
}

// KiCad's own rule for when a DSN word needs quotes (OUTPUTFORMATTER::GetQuoteChar, protected there), made
// reachable. Never made into an object: only the static rule is used.
class DsnQuoteRule : public OUTPUTFORMATTER
{
public:
    using OUTPUTFORMATTER::GetQuoteChar;
};

// A layer's name as the DSN calls it: the board's own name, quoted exactly when KiCad's export quotes it.
std::string DsnLayer(const BOARD& board, const PCB_LAYER_ID layer)
{
    const std::string name = ToText(board.GetLayerName(layer));
    const std::string quote = DsnQuoteRule::GetQuoteChar(name.c_str(), "\"");
    return quote + name + quote;
}

// The largest clearance of any net class (and the board's minimum): what a keepout grows by, so every net's
// copper stays clear of it.
int LargestClearance(const BOARD& board)
{
    const BOARD_DESIGN_SETTINGS& settings = board.GetDesignSettings();
    int clearance =
        std::max(settings.m_MinClearance, settings.m_NetSettings->GetDefaultNetclass()->GetClearance());
    for (const auto& [name, netclass] : settings.m_NetSettings->GetNetclasses()) {
        if (netclass->HasClearance()) {
            clearance = std::max(clearance, netclass->GetClearance());
        }
    }
    return clearance;
}

// Puts `entries` (structure entries, each on its own line) right after the DSN's boundary.
void InsertAfterBoundary(std::string& text, const std::string& entries)
{
    const std::size_t boundary = text.find("(boundary");
    if (entries.empty() || boundary == std::string::npos) {
        return;
    }
    const std::size_t end = routing::SexprEnd(text, boundary);
    if (end == std::string::npos) {
        throw core::EngineException(core::ErrorCode::k_Internal, "unbalanced boundary in the DSN");
    }
    text.insert(end, entries);
}

// Erases the s-expression at `at` with the whitespace before it on its line; returns where it was.
std::size_t EraseEntry(std::string& text, const std::size_t at)
{
    const std::size_t end = routing::SexprEnd(text, at);
    if (end == std::string::npos) {
        throw core::EngineException(core::ErrorCode::k_Internal, "unbalanced entry in the DSN");
    }
    const std::size_t newline = text.rfind('\n', at);
    const std::size_t start = newline == std::string::npos ? at : newline;
    text.erase(start, end - start);
    return start;
}

} // namespace

Minimums ReadMinimums(BOARD& board)
{
    const BOARD_DESIGN_SETTINGS& settings = board.GetDesignSettings();
    const auto um = [](const int nm) { return static_cast<double>(nm) / 1000.0; };
    return {um(std::max(settings.m_TrackMinWidth, settings.m_MinConn)),
            um(settings.m_MinClearance),
            um(settings.m_ViasMinSize),
            um(settings.m_MinThroughDrill),
            um(settings.m_ViasMinAnnularWidth),
            um(settings.m_HoleClearance),
            um(settings.m_NetSettings->GetDefaultNetclass()->GetClearance()),
            um(settings.m_MaxError)};
}

// Shrunk by the whole edge clearance, multichannel lost 3 to 6 connections near its edges: Freerouting's own
// clearance from the boundary came on top. Hence the edge clearance less the default clearance.
std::string WithEdgeClearance(std::string text, BOARD& board, std::vector<std::string>& edits)
{
    const BOARD_DESIGN_SETTINGS& settings = board.GetDesignSettings();
    const int clearance =
        std::max(settings.m_MinClearance, settings.m_NetSettings->GetDefaultNetclass()->GetClearance());
    const int edge = settings.m_CopperEdgeClearance - clearance;
    SHAPE_POLY_SET outline;
    const std::size_t boundary = text.find("(boundary");
    if (edge <= 0 || boundary == std::string::npos ||
        !board.GetBoardPolygonOutlines(outline, /* aInferOutlineIfNecessary */ false)) {
        edits.emplace_back(
            "board edge left as it is (no edge clearance beyond the default clearance, or no closed "
            "outline)");
        return text;
    }
    outline.Deflate(edge, CORNER_STRATEGY::ROUND_ALL_CORNERS, settings.m_MaxError);
    std::string drawn = "(boundary";
    std::string cutOuts;
    std::int64_t holes = 0;
    for (int i = 0; i < outline.OutlineCount(); ++i) {
        drawn += "\n      (path pcb 0" + DsnRing(outline.Outline(i)) + ")";
        for (int h = 0; h < outline.HoleCount(i); ++h) {
            cutOuts += "\n    (keepout \"\" (polygon signal 0" + DsnRing(outline.Hole(i, h)) + "))";
            ++holes;
        }
    }
    drawn += ")";
    for (std::size_t at = text.find(R"((keepout "" (polygon signal )"); at != std::string::npos;
         at = text.find(R"((keepout "" (polygon signal )", at)) {
        at = EraseEntry(text, at); // KiCad's cut-outs, drawn again below grown by the edge clearance
    }
    const std::size_t at = text.find("(boundary");
    const std::size_t end = routing::SexprEnd(text, at);
    if (end == std::string::npos) {
        throw core::EngineException(core::ErrorCode::k_Internal, "unbalanced boundary in the DSN");
    }
    text.replace(at, end - at, drawn + cutOuts);
    edits.push_back(std::format("board edge clearance {:g} um: boundary shrunk by {:g} um, {} cut-outs grown",
                                static_cast<double>(settings.m_CopperEdgeClearance) / 1000.0,
                                static_cast<double>(edge) / 1000.0, holes));
    return text;
}

// One-Air-Max's solder jumpers JP2 and JP3 also draw copper, but they are net ties: left alone. Its copper
// rectangles beside the USB socket are drawn on the board itself, on the shield's net: 3 shorts without them.
std::string WithDrawnCopper(std::string text, BOARD& board, std::vector<std::string>& edits)
{
    const int clearance = LargestClearance(board);
    const int maxError = board.GetDesignSettings().m_MaxError;
    std::string keepouts;
    std::int64_t shapes = 0;
    const auto keepOut = [&](const BOARD_ITEM* item) {
        if (item->Type() != PCB_SHAPE_T || !item->IsOnCopperLayer()) {
            return; // copper text and text boxes aren't kept out yet (BACKLOG B160)
        }
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): Type() checked above (§9.1)
        const auto* shape = static_cast<const PCB_SHAPE*>(item);
        ++shapes;
        for (const PCB_LAYER_ID layer : LSET(shape->GetLayerSet() & LSET::AllCuMask()).CuStack()) {
            SHAPE_POLY_SET polygon;
            shape->TransformShapeToPolygon(polygon, layer, clearance, maxError, ERROR_OUTSIDE);
            polygon.Simplify();
            for (int i = 0; i < polygon.OutlineCount(); ++i) {
                keepouts += "\n    (keepout \"\" (polygon " + DsnLayer(board, layer) + " 0" +
                            DsnRing(polygon.Outline(i)) + "))";
            }
        }
    };
    for (const FOOTPRINT* footprint : board.Footprints()) {
        if (footprint->IsNetTie()) {
            continue; // its copper joins its pads' nets on purpose: a keepout would block them
        }
        for (const BOARD_ITEM* item : footprint->GraphicalItems()) {
            keepOut(item);
        }
    }
    for (const BOARD_ITEM* item : board.Drawings()) {
        keepOut(item);
    }
    InsertAfterBoundary(text, keepouts);
    edits.push_back(std::format("{} drawn copper shapes kept out, {:g} um around", shapes,
                                static_cast<double>(clearance) / 1000.0));
    return text;
}

// A wire keepout over each power layer blocked Freerouting's vias too (One-Air-Max: 0 vias, 81 % routed in
// 1,024 s), so the layers are switched off for its autorouter instead, which reads that from the DSN.
std::string WithPowerLayersClosed(std::string text, BOARD& board, std::vector<std::string>& edits)
{
    std::string rules;
    std::string names;
    for (const PCB_LAYER_ID layer : LSET(board.GetEnabledLayers() & LSET::AllCuMask()).CuStack()) {
        if (board.GetLayerType(layer) != LT_POWER) {
            continue;
        }
        rules += "\n      (layer_rule " + DsnLayer(board, layer) + " (active off))";
        names += (names.empty() ? "" : ", ") + ToText(board.GetLayerName(layer));
    }
    if (!rules.empty()) {
        InsertAfterBoundary(text, "\n    (autoroute_settings" + rules + "\n    )");
    }
    edits.push_back(names.empty() ? std::string("no power layers to close")
                                  : "power layers closed to tracks: " + names);
    return text;
}

} // namespace perfboard::kicad::dsn
