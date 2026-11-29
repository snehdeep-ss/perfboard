// LayerLimits (M7-T8, internal: RoutingReader's): each net's layer limits from the board's own "disallow"
// rules, for the routing facts (model/Routing.hpp).
//
// - KiCad's DRC engine is asked, as its own disallow check asks (drc_test_provider_disallow.cpp), about a
//   stand-in track of each net on each open copper layer, and about a stand-in through via of each net (as a
//   via, and as a hole: a "disallow hole" rule forbids vias too). So the engine's own rule order, layer tests
//   and severities decide, as in the full DRC.
// - The stand-ins stand 100 mm past the board's box, where no rule area or courtyard reaches, with the net's
//   own sizes (its track width on each layer, its via): a rule whose condition names a place (insideArea,
//   insideCourtyard, ...) can't be read without a place, so it is left to the full DRC, which checks every
//   item there. Such rules are named from the board's rules file, prepared and parsed as the engine read it
//   at load (DRC_ENGINE::loadRules); whether the file read at all is the engine's own answer.
// - A verdict counts only from a rule Loom reads: not a rule area (an implicit keepout: room for the global
//   router and PNS), not a place rule, not set to "ignore".
// - Limits (B300, B319): a later place rule that matches far away (a negated one, `!A.intersectsArea(...)`)
//   wins over an earlier readable rule, as in KiCad, and is then dropped: the readable rule's limit is lost
//   (the place rule is named). A condition on what a lone stand-in doesn't have (its group, footprint or
//   sheet, `fromTo`, a pair partner) is judged for the stand-in as it is.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Routing.hpp"

#include <cstdint>
#include <string>
#include <vector>

class BOARD;

namespace perfboard::kicad {

struct LayerLimits
{
    std::vector<std::uint64_t> netTrackLayers; // by net (model::RoutingFacts)
    std::vector<std::uint8_t> netCanHaveVias;  // by net
    std::vector<std::string> placeRules;       // by name, in the file's order
    model::RulesFile rulesFile = model::RulesFile::k_None;
};

// `facts`: the routing facts read so far (the copper layers, and each net's sizes for the stand-ins); a layer
// closed to tracks stays closed for every net. Changes nothing on the board. Throws core::EngineException
// k_Internal if the rules file KiCad's DRC read doesn't parse again.
[[nodiscard]] LayerLimits ReadLayerLimits(BOARD& board, const model::Board& model,
                                          const model::RoutingFacts& facts);

} // namespace perfboard::kicad
