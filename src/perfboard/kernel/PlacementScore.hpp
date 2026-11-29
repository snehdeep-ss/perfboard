// PlacementScore (D1-T17): how good a placement is, measured the same way for any run that made it (the
// head-to-head scores both arms with it, never the AI's own claims).
//
// - Our model's terms (model::Scorer on the board as it is now): wire length (HPWL), courtyard overlaps,
//   parts outside, broken region rules, and the decoupling distance with the pad pairs the placement search
//   pulls together (DetectedPadPairs on the board as opened: the same pairs whatever the run did).
// - The parts the engine keeps in place by itself on the board as opened (solvers::FixedParts with an empty
//   job: locked, connectors, mounting holes, test points, keepout owners, ...), each with its reason and
//   whether the run moved it (its place, angle or side differ from the board as opened).
//
// Plain C++ on the model: no KiCad.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Score.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace perfboard::kernel {

struct FixedPartCheck
{
    std::string part;   // the model's unique name
    std::string reason; // solvers::ReasonText
    bool isMoved = false;

    bool operator==(const FixedPartCheck&) const = default;
};

struct PlacementScore
{
    model::ScoreTerms terms;
    // The detected pairs the decoupling distance measures (guesses left out).
    std::int64_t decouplingPairs = 0;
    std::vector<FixedPartCheck> fixed; // in part order
    std::int64_t fixedMoved = 0;
};

// `now` and `asOpened`: the same board (the same parts, as a session keeps them) now and as it was opened.
[[nodiscard]] PlacementScore ScorePlacement(const model::Board& now, const model::Board& asOpened);

} // namespace perfboard::kernel
