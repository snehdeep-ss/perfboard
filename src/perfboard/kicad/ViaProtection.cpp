// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/ViaProtection.hpp"

#include "perfboard/kicad/KicadIds.hpp"

#include <algorithm>
#include <array>
#include <board.h>
#include <downgrade_target.h>
#include <optional>
#include <padstack.h>
#include <pcb_track.h>

namespace perfboard::kicad {

std::int32_t ClearViaProtectionSwitchedOff(BOARD& board, const DOWNGRADE_TARGET& target)
{
    if (target.m_boardVersion >= k_firstViaProtectionFile) {
        return 0;
    }
    std::int32_t cleared = 0;
    for (PCB_TRACK* track : board.Tracks()) {
        if (track->Type() != PCB_VIA_T) {
            continue;
        }
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): the item's type is checked above.
        PADSTACK& padstack = static_cast<PCB_VIA*>(track)->Padstack();
        const std::array values{&padstack.Drill().is_filled,
                                &padstack.Drill().is_capped,
                                &padstack.FrontOuterLayers().has_covering,
                                &padstack.BackOuterLayers().has_covering,
                                &padstack.FrontOuterLayers().has_plugging,
                                &padstack.BackOuterLayers().has_plugging};
        const bool isSet = std::ranges::any_of(values, [](const auto* value) { return value->has_value(); });
        const bool isOn =
            std::ranges::any_of(values, [](const auto* value) { return value->value_or(false); });
        if (isSet && !isOn) {
            for (std::optional<bool>* value : values) {
                value->reset();
            }
            ++cleared;
        }
    }
    return cleared;
}

std::vector<std::string> ViaProtectionNotes(const std::int32_t viasSwitchedOff,
                                            const DOWNGRADE_TARGET& target)
{
    if (viasSwitchedOff == 0) {
        return {};
    }
    return {"Not a loss: " + ToText(target.m_name) +
            " has no via protection (IPC-4761 covering, plugging, capping, filling); " +
            std::to_string(viasSwitchedOff) + " vias had it switched off, which is what it means by none."};
}

} // namespace perfboard::kicad
