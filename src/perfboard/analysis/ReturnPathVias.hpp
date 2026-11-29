// ReturnPathVias (M5-T16): the parts of the return-path check that ReturnPath.cpp shares: a layer's reference
// layers, and the layer changes with no return near (ReturnPath.hpp says the rule). No KiCad.

#pragma once

#include "perfboard/analysis/NetRoles.hpp"
#include "perfboard/analysis/PlaneFills.hpp"
#include "perfboard/analysis/ReturnPath.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace perfboard::analysis {

// The reference layers of a track on `layer`: its neighbours in the stack (one up, one down) that hold a
// plane fill, the nearer first by LayerDistance (the upper one on a tie). Empty if `layer` is not in the
// stackup.
[[nodiscard]] std::vector<std::int32_t> ReferenceLayers(const model::Stackup& stackup,
                                                        const PlaneFills& fills, std::int32_t layer);

// The signal vias that change between two layers with no plane in common and have no return within
// k_returnReachNm, worst first. Counts the vias it checks and those it can't into `counts`.
[[nodiscard]] std::vector<LayerChange> FindLayerChanges(const model::Board& board,
                                                        const model::Copper& copper, const PlaneFills& fills,
                                                        std::span<const NetRoleInfo> roles,
                                                        ReturnPathResult& counts);

} // namespace perfboard::analysis
