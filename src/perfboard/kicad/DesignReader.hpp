// DesignReader: the board's design data for our model (M4-T10), read from KiCad: each part's sheet, the
// groups, the rule areas (keepouts and placement areas, with the parts KiCad would place in each) and the net
// classes. Used by ModelBuilder (BuildModel); internal to this library.
//
// A placement area's parts are found the way KiCad's multichannel tool finds them: by compiling and running
// KiCad's own rule expression (memberOfSheetOrChildren / hasComponentClass / memberOfGroup) on every
// footprint, so wildcards and nested sheets match exactly as in KiCad. A design-block area's parts are not
// known headless (KiCad keeps them only while its tool runs): it gets none.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/model/BoardBuilder.hpp"

#include <cstdint>
#include <map>
#include <vector>

class BOARD;
class FOOTPRINT;

namespace perfboard::kicad {

// Adds the design data to `builder`. `footprints` are the board's footprints in model part order (non-const:
// KiCad's expression context takes non-const items; nothing is changed);
// `indexOfNetCode` maps each KiCad net code the model keeps to its net index.
void ReadDesign(const BOARD& board, const std::vector<FOOTPRINT*>& footprints,
                const std::map<int, std::uint32_t>& indexOfNetCode, model::BoardBuilder& builder);

} // namespace perfboard::kicad
