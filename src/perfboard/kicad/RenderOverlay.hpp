// RenderOverlay (D1-T15): what BoardRenderer draws on top of the board (RenderMarks): highlighted nets, then
// outlines, lines and DRC findings, with the plotter's own shapes after the board's layers and before the
// picture ends. Colours are fixed here, never the user's settings, so a picture has the same bytes every
// time.
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/BoardRenderer.hpp"

#include <cstdint>
#include <lseq.h>
#include <math/box2.h>
#include <memory>
#include <settings/color_settings.h>
#include <string>
#include <vector>

class BOARD;
class PLOTTER;

namespace perfboard::kicad {

// `theme` with every colour but the background's pulled two thirds of the way to the background: the board
// under highlighted nets.
[[nodiscard]] std::unique_ptr<COLOR_SETTINGS> DimmedTheme(const COLOR_SETTINGS& theme);

// The nets' KiCad codes, in the order given. Throws core::EngineException k_InvalidArgument for more than
// BoardRenderer::k_maxHighlightNets names, a name given twice, or a net the board doesn't have.
[[nodiscard]] std::vector<int> HighlightNetCodes(const BOARD& board, const std::vector<std::string>& names);

// Draws `marks` over what is plotted so far: each highlighted net's copper (`netCodes`, from
// HighlightNetCodes) on the chosen copper layers, then the outlines, the lines, and the findings inside
// `region` (the first BoardRenderer::k_maxFindingMarks of them). Mark sizes follow the region, so a mark
// looks the same on a small board and a large one. Returns how many findings it drew.
std::int32_t DrawOverlay(const BOARD& board, PLOTTER& plotter, const LSEQ& layers, const RenderMarks& marks,
                         const std::vector<int>& netCodes, const BOX2I& region);

} // namespace perfboard::kicad
