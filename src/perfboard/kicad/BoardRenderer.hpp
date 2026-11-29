// BoardRenderer: pictures of the board, PNG or SVG, drawn by KiCad's own plotters with no window (D1-T3,
// BACKLOG B42). The same drawing code as KiCad's "Plot" and `kicad-cli pcb export png/svg`.
//
// What it does NOT do (and why): it never calls PCB_PLOTTER::Plot, which changes the board outside a commit
// (it rebuilds generated tables in place and, for SVG, changes the page and the aux origin) and yields to the
// GUI. It sets up the plotter itself, with its own page and viewport for the crop, so the board is never
// touched: the fingerprint before and after a render is the same.
//
// Files: KiCad's PNG plotter only writes to a file (its image is private), so every render writes into a
// fresh folder inside the engine's data folder (EngineDataFolder()/render/<process>/<n>), reads the bytes
// back and deletes the folder. Nothing is written next to the board.
//
// Same bytes every time: colours from KiCad's built-in theme (never the user's settings), a fixed file name,
// and the SVG's date line taken out.
//
// On top of the board (D1-T15, RenderMarks): highlighted nets (the chosen layers dimmed, each net drawn again
// in its own bright colour), DRC findings (a ring and a label), lines (decoupling pairs) and outlines (fixed
// parts), drawn with the plotter's own shapes before the picture ends. The caller works out what to mark;
// this draws it. No KiCad patch.
//
// No KiCad types in this header. Not thread-safe: use it on the thread that loaded the board, never while DRC
// runs.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class BOARD;

namespace perfboard::kicad {

enum class ImageFormat : std::uint8_t {
    k_Png,
    k_Svg,
};

// A box on the board, in nanometres (KiCad's board coordinates: y grows downwards).
struct RenderBox
{
    std::int64_t minXNm = 0;
    std::int64_t minYNm = 0;
    std::int64_t maxXNm = 0;
    std::int64_t maxYNm = 0;

    bool operator==(const RenderBox&) const = default;
};

// A point on the board, in nanometres.
struct RenderPoint
{
    std::int64_t xNm = 0;
    std::int64_t yNm = 0;

    bool operator==(const RenderPoint&) const = default;
};

// A DRC finding: a ring at `at` and `label` beside it.
struct FindingMark
{
    RenderPoint at;
    std::string label;

    bool operator==(const FindingMark&) const = default;
};

// A highlighted net's colour and its plain name (for the AI's summary).
struct HighlightColour
{
    std::uint32_t rgb = 0;
    std::string_view name;
};

// Highlighted nets' colours, in the order asked: bright on KiCad's dark background, and none close to a
// mark's (magenta findings, white outlines, green, amber and red lines). The most distinct first.
inline constexpr std::array<HighlightColour, 8> k_highlightColours = {{{0xFFE600, "yellow"},
                                                                       {0x00E5FF, "cyan"},
                                                                       {0xB07CFF, "violet"},
                                                                       {0xA6FF00, "lime"},
                                                                       {0x3D6BFF, "blue"},
                                                                       {0x00FFB3, "teal"},
                                                                       {0xE6CFA0, "sand"},
                                                                       {0xA8D8FF, "pale blue"}}};

enum class LineColour : std::uint8_t {
    k_Green,
    k_Amber,
    k_Red,
};

// A straight line, such as a decoupling capacitor's pad to its IC pin.
struct LineMark
{
    RenderPoint from;
    RenderPoint to;
    LineColour colour = LineColour::k_Green;
    bool isDashed = false;

    bool operator==(const LineMark&) const = default;
};

// A closed outline, such as a fixed part's courtyard.
struct OutlineMark
{
    std::vector<RenderPoint> corners;
    bool isDashed = false;

    bool operator==(const OutlineMark&) const = default;
};

// What to draw on top of the board (D1-T15). Not for KiCad's page.
struct RenderMarks
{
    // Net names as KiCad has them, at most BoardRenderer::k_maxHighlightNets, each in its own colour in this
    // order; the rest of the chosen layers is drawn dimmed. Each net's pads, tracks, vias and zone fills on
    // the chosen copper layers are drawn again on top.
    std::vector<std::string> highlightNets;
    // Only those inside the picture are drawn, the first BoardRenderer::k_maxFindingMarks of them in this
    // order.
    std::vector<FindingMark> findings;
    std::vector<LineMark> lines;
    std::vector<OutlineMark> outlines;

    [[nodiscard]] bool IsEmpty() const noexcept
    {
        return highlightNets.empty() && findings.empty() && lines.empty() && outlines.empty();
    }
};

struct RenderSpec
{
    ImageFormat format = ImageFormat::k_Png;
    // KiCad's layer numbers (as in DRC findings), drawn in this order, the first one on the bottom. Empty:
    // the default set, a view from the top: B.Cu, F.Cu, F.Silkscreen, Edge.Cuts.
    std::vector<int> layers;
    // The part of the board to draw. Empty: the board outline's box joined with every footprint's box (so
    // parts off the board show too), with a 1 mm margin.
    std::optional<RenderBox> region;
    // PNG: the width to aim for, in pixels; 0 means k_defaultWidthPx. The resolution follows from it, a whole
    // number of dots per inch within KiCad's 72-2400, so the real width can differ by a few pixels: it is
    // reported. SVG: ignored (a vector image is sized in millimetres).
    std::int32_t widthPx = 0;
    // KiCad's own page and placement instead of a crop: exactly what `kicad-cli pcb export png` draws (the
    // board where it sits on its page, at 1:1). Only for PNG, with no marks; used to check our drawing
    // against kicad-cli's.
    bool isKicadPage = false;
    RenderMarks marks;
};

struct RenderedImage
{
    std::string bytes;         // the PNG or SVG file's contents
    std::int32_t widthPx = 0;  // PNG only (0 for SVG)
    std::int32_t heightPx = 0; // PNG only
    std::int32_t dpi = 0;      // PNG only
    std::vector<int> layers;   // what was drawn, in order
    std::vector<std::string> layerNames;
    RenderBox region;                // what was drawn
    std::int32_t findingsMarked = 0; // the findings inside the picture that were drawn (D1-T15)
    double durationMs = 0.0;
};

class BoardRenderer
{
public:
    static constexpr std::int32_t k_defaultWidthPx = 1600;
    static constexpr std::int32_t k_maxWidthPx = 8000;
    static constexpr std::int32_t k_maxHeightPx = 16000;
    static constexpr std::int64_t k_maxPixels =
        40'000'000; // width x height: a 160 MB drawing surface at most
    static constexpr std::size_t k_maxHighlightNets = k_highlightColours.size(); // one colour each (D1-T15)
    static constexpr std::int32_t k_maxFindingMarks = 100;

    explicit BoardRenderer(BOARD& board) noexcept : m_board(&board) {}

    // Throws core::EngineException: k_InvalidArgument (a layer the board doesn't have, an empty region, a
    // width out of range or a picture over k_maxHeightPx or k_maxPixels, a net the board doesn't have or more
    // than k_maxHighlightNets, marks on KiCad's page), k_IoError (the scratch folder), k_Internal (KiCad
    // failed to draw).
    [[nodiscard]] RenderedImage Render(const RenderSpec& spec);

    // This process's folder for scratch files, EngineDataFolder()/render/<process ID>: each render makes a
    // numbered folder in it and deletes it, and the process folder too once it is empty.
    [[nodiscard]] static std::filesystem::path ScratchRoot();

private:
    BOARD* m_board; // never null
};

} // namespace perfboard::kicad
