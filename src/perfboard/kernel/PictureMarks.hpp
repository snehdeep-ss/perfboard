// PictureMarks (D1-T15): what the Session marks on a picture of the board (the proto's RenderRequest marks),
// worked out on our model and from KiCad's DRC as plain marks for kicad::BoardRenderer, and how many of each
// a picture marked. The user's answers (D1-T15): DRC errors only, inside the picture, at most 100; decoupling
// lines green up to 3 mm, amber up to 10 mm, red beyond, a guessed pair dashed; fixed parts as a placement
// job keeps them by default, a guess dashed.
//
// No KiCad: part of perfboard_kernel.

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardRenderer.hpp"
#include "perfboard/model/Board.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace perfboard::kernel {

// Up to this length a decoupling line is green; up to analysis::k_farNm (10 mm) amber; beyond it red.
inline constexpr core::Nm k_decouplingNearNm{3'000'000};

// What to mark, each costing only what it needs: DRC marks run a full DRC first.
struct PictureMarks
{
    // KiCad's net names, at most kicad::BoardRenderer::k_maxHighlightNets.
    std::vector<std::string> highlightNets;
    bool annotateFindings = false; // DRC errors: a ring and the rule's name
    bool markDecoupling = false;
    bool markFixedParts = false;
};

// What a picture marked.
struct PictureCounts
{
    std::string drcFailure;          // why KiCad's DRC stopped early (then its counts are partial), or empty
    std::int64_t drcErrors = 0;      // the errors on the whole board
    std::int32_t findingsMarked = 0; // of them, inside the picture (at most k_maxFindingMarks)
    // Error types KiCad stopped counting (199 or more, BACKLOG B3): which of their items it reports can
    // change between runs, so none of them is marked and the same board always gives the same picture.
    std::vector<std::string> unmarkedTypes;
    std::int32_t pairsGreen = 0;
    std::int32_t pairsAmber = 0;
    std::int32_t pairsRed = 0;
    std::int32_t fixedParts = 0;
    std::int32_t fixedByGuess = 0; // of them, kept by a good guess (dashed)
};

struct Picture
{
    kicad::RenderedImage image;
    PictureCounts counts;
};

// The DRC's errors as findings to mark, ordered by rule, then position (KiCad reports them in its threads'
// order), without the types KiCad stopped counting and without the ones the board excludes (M5-T5).
void AddFindingMarks(const kicad::BoardInspector::DrcResult& drc, kicad::RenderMarks& marks,
                     PictureCounts& counts);

// Each decoupling pair (analysis::FindDecoupling, the board as opened in `asOpened`) as a line from the
// capacitor's power pad to its IC power pin where they are now.
void AddDecouplingMarks(const model::Board& board, const model::Board& asOpened, kicad::RenderMarks& marks,
                        PictureCounts& counts);

// Each part a placement job with no lists keeps in place (solvers::FixedParts) as its courtyard where it is
// now; dashed when kept by a guess, not a firm reason.
void AddFixedPartMarks(const model::Board& board, kicad::RenderMarks& marks, PictureCounts& counts);

} // namespace perfboard::kernel
