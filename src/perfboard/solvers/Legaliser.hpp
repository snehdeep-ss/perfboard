// Legaliser (D1-T6): makes a placement legal after the annealing, deterministically.
//
// "Legal" is each part's own business (model::Scorer::IsPartLegal): no overlap, on the board, inside its
// placement areas, touching no keepout, its edge rule met. In passes over the movable parts in part order (ID
// order for a board from KiCad), each illegal part tries spots around where it is: first its four turns in
// place, then rings of growing radius (k_gridNm steps up to 1 mm, then a quarter more each ring, to the
// search area's size), 16 directions each, in its four turns; an edge-ruled part keeps its angle and every
// spot is put back on its edge, so it slides along it. On the first ring where some spot is legal, it takes
// the legal spot with the smallest cost change (the job's weights) and stops. The passes end when every
// movable part is legal or a pass moves nothing.
//
// A part the legaliser can't place, and a fixed part that breaks a rule (the search can't move it), are named
// in the result, which is never called legal while a movable part breaks a rule.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Score.hpp"
#include "perfboard/solvers/FixedParts.hpp"
#include "perfboard/solvers/PlacementJob.hpp"

#include <cstdint>
#include <vector>

namespace perfboard::solvers {

struct LegaliseResult
{
    bool isLegal = false;                            // every movable part legal
    std::vector<model::PartIndex> illegalParts;      // movable parts still breaking a rule
    std::vector<model::PartIndex> illegalFixedParts; // fixed parts breaking a rule (not the search's to fix)
    std::int64_t moves = 0;                          // parts moved
    std::int32_t passes = 0;
};

inline constexpr std::int32_t k_maxLegalisePasses = 10;

class Legaliser
{
public:
    // `board`, `job` and `fixed` must outlive the legaliser.
    Legaliser(const model::Board& board, const PlacementJob& job, const FixedParts& fixed);

    // Legalises `placement`, which `scorer` holds, changing both. Allocates only the result's lists.
    [[nodiscard]] LegaliseResult Run(model::Scorer& scorer, Placement& placement);

private:
    // Moves `part` to the best legal spot on the first ring that has one; false if none does.
    bool Place(model::Scorer& scorer, Placement& placement, model::PartIndex part) noexcept;

    const PlacementJob* m_job;           // never null
    const FixedParts* m_fixed;           // never null
    std::vector<std::int64_t> m_radiiNm; // 0 first (turns in place), then the rings
};

} // namespace perfboard::solvers
