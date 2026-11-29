// HelloReturnPath: `hello`'s `return_path` block (M5-T16): analysis::ReturnPath on the board's model and
// copper, as JSON. No KiCad (the model and the analysis only); moved out of Hello.cpp to keep it short.
//
// License: GPL-3.0-or-later (part of perfboard-engine, which links KiCad).

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"

#include <nlohmann/json.hpp>

namespace perfboard::engine_app {

// Signal tracks over gaps in their plane, and layer changes with no return near, each list worst first and
// cut at 20; the counts are whole; with the check's own time in ms.
[[nodiscard]] nlohmann::json ReturnPathJson(const perfboard::model::Board& model,
                                            const perfboard::model::Copper& copper);

} // namespace perfboard::engine_app
