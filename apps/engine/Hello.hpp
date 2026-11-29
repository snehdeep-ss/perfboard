// Hello: the `hello` command (milestone M0; the model since M4): loads a board with no windows and returns
// its counts, unrouted connections, the board model's checks against KiCad and a full DRC, with timings, as
// JSON. Moved out of Main.cpp in D1-T17 (wiring only there).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <nlohmann/json.hpp>
#include <string>

namespace perfboard::engine_app {

struct HelloOptions
{
    bool shouldRunDrc = true; // --no-drc turns it off
    // --drc-items (M5-T5): every DRC finding with its items, for the cross-check
    bool shouldListDrcItems = false;
    // --refill (M5-T10): every copper pour refilled first (kicad::BoardEditor::RefillAllZones), in memory
    // only, for the cross-check against `kicad-cli pcb drc --refill-zones`
    bool shouldRefill = false;
    // --currents FILE (M5-T17): the nets' currents for the too-thin check (HelloTooThin.hpp); empty: none
    // given, so every net with tracks reads "not checked"
    std::string currentsFile;
};

[[nodiscard]] nlohmann::json RunHello(const std::string& boardPath, const HelloOptions& options);

} // namespace perfboard::engine_app
