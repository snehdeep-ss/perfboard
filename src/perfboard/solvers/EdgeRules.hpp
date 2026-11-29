// EdgeRules (D1-T6, user 2026-10-22): a job's edge rules before and at the start of a search.
//
// CheckJob checks a job against the board, so a bad job comes back as an error the AI can read (the model's
// Scorer stops the program on a broken rule, as for any bug). StartOnEdges gives each edge-ruled part its
// rule's angle and puts it on its edge, where the search then starts.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Score.hpp"
#include "perfboard/solvers/FixedParts.hpp"
#include "perfboard/solvers/PlacementJob.hpp"

namespace perfboard::solvers {

// Throws core::EngineException k_InvalidArgument, naming the problem: a seed count out of range (1 to
// k_maxSeeds), a negative move or time budget, more than k_maxMoves moves, a pad pair naming a pad the board
// doesn't have, a weight that is negative or not a number, a part index the board doesn't have (in `fixed`,
// `movable` or an edge rule), a part in both lists, an edge rule naming no side, a part with two edge rules,
// an `along` outside [0, 1] (or not a number), a negative overhang, an edge rule on a board with no outline,
// an edge rule on a part nothing can move (FixedParts.hpp: locked, no pads, Edge.Cuts, an off-grid angle, a
// keepout of its own, the job's own `fixed` list, or not on its `movable` list).
void CheckJob(const model::Board& board, const PlacementJob& job);

// Each edge-ruled part (movable, as CheckJob makes sure) gets its rule's angle, if it gives one, and is put
// on its edge (Scorer::SnapToEdge), in `placement` and in `scorer`, which holds `placement`.
void StartOnEdges(model::Scorer& scorer, Placement& placement, const PlacementJob& job);

} // namespace perfboard::solvers
