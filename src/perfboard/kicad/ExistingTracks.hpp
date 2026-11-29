// ExistingTracks (D1-T14): what a route does with the board's own tracks, arcs and vias (the user's answer to
// BACKLOG B153), and the names the journal and the API give it. A locked track is always kept. No KiCad
// types.
//
// License: GPL-3.0-or-later (part of the kicad library).

#pragma once

#include <cstdint>
#include <string_view>

namespace perfboard::kicad {

enum class ExistingTracks : std::uint8_t {
    // Kept exactly: handed to Freerouting as fixed wiring (TrackLocks.hpp), left out of its session, and kept
    // by the import with their own IDs. Only what is missing gets routed.
    k_Keep,
    // Handed over as wiring Freerouting may move ("route" instead of KiCad's "protect"); the import replaces
    // them with the session's.
    k_RipUp,
    // Left out of the DSN, so Freerouting starts from an empty board; the import replaces them.
    k_Clear,
};

// "keep", "rip_up" or "clear": the journal's `router.existing` and the proto's ExistingTracks values.
[[nodiscard]] constexpr std::string_view ExistingTracksName(const ExistingTracks existing) noexcept
{
    switch (existing) {
    case ExistingTracks::k_Keep:
        return "keep";
    case ExistingTracks::k_RipUp:
        return "rip_up";
    case ExistingTracks::k_Clear:
        return "clear";
    }
    return "keep";
}

} // namespace perfboard::kicad
