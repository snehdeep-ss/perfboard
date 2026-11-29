// ViaProtection: one judgement of our own before KiCad's downgrade report (L1-T3, BACKLOG B487).
//
// KiCad's loader gives every via of a board file older than via protection (20250228) an explicit "off" for
// its six IPC-4761 values (covering and plugging, front and back; filling; capping), and KiCad's downgrade
// report counts a value that is set at all as a loss. For a target without via protection (KiCad 9.0) an
// "off" loses nothing: it is what the target means by none. So, on the downgrade's private copy only, a via
// whose set values are all "off" has them cleared before KiCad's report. The same six fields as KiCad's own
// `hasViaProtection` (board_downgrade.cpp:972), never tenting; KiCad's export drops them anyway, so this
// changes only the yes/no gate, never the file. A via with any value "on", the board's own defaults (its
// setup), and every other line of KiCad's report stay as KiCad judges them; for a target that has the feature
// nothing is cleared.
//
// Internal to the kicad library (BoardDowngrade).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstdint>
#include <downgrade_target.h>
#include <string>
#include <string_view>
#include <vector>

class BOARD;

namespace perfboard::kicad {

// The first board file version with via protection: KiCad's VER_VIA_PROTECTION (board_downgrade.cpp:80), the
// version below which its loader writes "off" into every via (pcb_io_kicad_sexpr_parser.cpp:9177-9187).
inline constexpr std::int32_t k_firstViaProtectionFile = 20250228;
// KiCad's name for that line of its report (board_downgrade.cpp:2891, untranslated: the engine sets no
// language).
inline constexpr std::string_view k_viaProtectionFeature = "Via protection";

// Clears, on the private copy `board`, the via-protection values of each via whose set values are all "off",
// when `target` has no via protection; returns how many vias. A via with any value "on" is left as it is.
std::int32_t ClearViaProtectionSwitchedOff(BOARD& board, const DOWNGRADE_TARGET& target);

// What the answer says was judged no loss: one line, or none when no via was cleared.
std::vector<std::string> ViaProtectionNotes(std::int32_t viasSwitchedOff, const DOWNGRADE_TARGET& target);

} // namespace perfboard::kicad
