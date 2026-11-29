// RenderBench: pictures of a board for perfboard-bench --render <folder> (D1-T3, exit check 9).
//
// On one board, in this process: draws a fixed set of pictures with kicad::BoardRenderer, each
// k_renderRepeats times, and writes one copy of each into <folder> (<name>.png / .svg):
// - board.png (the whole board, 1,600 px wide), board.svg, layer-fcu.png and layer-fcu.svg (F.Cu only);
// - region.png and region.svg (a 10 mm square at the board's centre);
// - kicad-page.png (KiCad's own page, as `kicad-cli pcb export png` draws it; scripts/render-crosscheck.sh
//   compares the two);
// - marked.png and marked.svg (D1-T15, through the Session): the two nets without a zone with the most pads
//   highlighted, DRC errors, decoupling pairs and fixed parts marked.
// Checks, each reported: every repeat gave the same bytes; the board's fingerprint is the same before and
// after all the renders; the board's folder (names, sizes, times) is the same before and after; the
// renderer's scratch folder is empty after. Times: the median of the repeats, in ms.
//
// Program code of perfboard-bench (it loads KiCad boards).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace perfboard::bench {

inline constexpr int k_renderRepeats = 5;

struct RenderBenchImage
{
    std::string name; // e.g. "board.png"
    std::int32_t widthPx = 0;
    std::int32_t heightPx = 0;
    std::int32_t dpi = 0;
    std::int64_t bytes = 0;
    std::uint64_t bytesDigest = 0; // FNV-1a of the file's bytes
    bool isRepeatable = false;     // every repeat gave the same bytes
    double medianMs = 0.0;
    std::int32_t findingsMarked = 0; // the marked pictures' counts (D1-T15)
    std::int32_t decouplingPairs = 0;
    std::int32_t fixedParts = 0;
};

struct RenderBenchResult
{
    std::vector<RenderBenchImage> images;
    bool isFingerprintUnchanged = false;
    bool isBoardFolderUnchanged = false;
    bool isScratchEmpty = false;
};

// Needs a running HeadlessProgram and no other loaded board. Throws core::EngineException if the board can't
// be loaded or a picture can't be drawn or written.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the board, then the folder, as on the command line
[[nodiscard]] RenderBenchResult RunRenderBench(const std::filesystem::path& boardPath,
                                               const std::filesystem::path& outFolder);

} // namespace perfboard::bench
