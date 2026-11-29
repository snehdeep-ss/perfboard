// DrcRulesFile: the board's own rules file (`.kicad_dru`), parsed as KiCad's DRC engine read it at load
// (M5-T8a; the parse was LayerLimits' since M7-T8). KiCad's engine keeps its rules to itself, so whoever
// needs to read them (which rules name a place, which use fromTo()) parses the file again here.
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <board.h>
#include <drc/drc_rule.h>
#include <memory>
#include <vector>

namespace perfboard::kicad {

// Whether the board has a rules file: its path with KiCad's rules extension (board_loader.cpp).
[[nodiscard]] bool HasRulesFile(const BOARD& board);

// The board's rules file, parsed as KiCad's DRC engine read it at load (DRC_ENGINE::loadRules: each line's
// cross references and text variables resolved, then KiCad's parser, which compiles each condition). Call
// it only when the engine read the file (DRC_ENGINE::RulesValid). Throws core::EngineException (k_Internal)
// if the file is missing or doesn't parse here.
[[nodiscard]] std::vector<std::shared_ptr<DRC_RULE>> ParseRulesFile(BOARD& board);

} // namespace perfboard::kicad
