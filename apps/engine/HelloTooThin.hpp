// HelloTooThin: `hello`'s `too_thin` block (M5-T17): analysis::TooThin on the board's model and copper, with
// the currents a file gives (`hello --currents FILE`), as JSON. No KiCad (the model and the analysis only);
// kept out of Hello.cpp to keep it short.
//
// The file: {"nets": [{"net": NAME, "current_ma": CITED, "temperature_rise_c": CITED}, ...]}, each CITED as
// the proto's CitedNumber and the MCP tools' form: {"value": NUMBER, "source": {"kind", "title", "locator",
// "quote"}} (the quote may be left out). The calculator refuses a source with no kind, title or locator.
//
// License: GPL-3.0-or-later (part of perfboard-engine, which links KiCad).

#pragma once

#include "perfboard/analysis/TooThin.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"
#include "perfboard/model/Routing.hpp"

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace perfboard::engine_app {

// The currents in `path`. Throws core::EngineException: k_IoError if the file can't be read,
// k_InvalidArgument if it isn't the form above.
[[nodiscard]] std::vector<perfboard::analysis::NetCurrent> ReadCurrents(const std::string& path);

// Each given net's tracks against the width its current needs, worst first (every check: they are as many
// as the nets given, times their layers); the nets with tracks and no current, counted, the first 20 named;
// the given names not on the board or with no tracks; each switch node's routed length; with the check's own
// time in ms. `currentsFile`: the file's path as given, or empty for none. `pads`: the board's pad copper
// (kicad::ReadRouting) for the own-copper test, or nullptr (not read: said in the answer).
[[nodiscard]] nlohmann::json TooThinJson(const perfboard::model::Board& model,
                                         const perfboard::model::Copper& copper,
                                         const std::vector<perfboard::analysis::NetCurrent>& currents,
                                         const std::string& currentsFile,
                                         const perfboard::model::RoutingFacts* pads);

} // namespace perfboard::engine_app
