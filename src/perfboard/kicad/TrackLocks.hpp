// TrackLocks (D1-T14): locks the board's unlocked tracks, arcs and vias for as long as it lives, then unlocks
// exactly those again. KiCad's Specctra export writes a locked track as fixed wiring, which Freerouting
// leaves out of its session file, and KiCad's session import keeps locked tracks (specctra_import.cpp
// FromSESSION). So a route that keeps the board's tracks (kicad::ExistingTracks::k_Keep) wraps the export and
// the import in one of these: Freerouting builds around them and they come through untouched, with their own
// IDs.
//
// The flags change outside any commit, as KiCad's export flips bottom parts and back (ADR-0016 point 6):
// every flag is back as it was when this ends, before anything else reads the board. Nothing in between reads
// them but the export and the import.
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <algorithm>
#include <board.h>
#include <cstddef>
#include <pcb_track.h>
#include <vector>

namespace perfboard::kicad {

class TrackLocks
{
public:
    // Locks every unlocked track, arc and via of `board` if `isActive`, else does nothing.
    TrackLocks(BOARD& board, const bool isActive)
    {
        if (!isActive) {
            return;
        }
        m_locked.reserve(board.Tracks().size()); // so no push_back throws once the first flag is set
        for (PCB_TRACK* track : board.Tracks()) {
            if (!track->IsLocked()) {
                track->SetLocked(true);
                m_locked.push_back(track);
            }
        }
    }
    ~TrackLocks()
    {
        for (PCB_TRACK* track : m_locked) {
            track->SetLocked(false);
        }
    }
    // How many tracks, arcs and vias this locked.
    [[nodiscard]] std::size_t GetCount() const noexcept { return m_locked.size(); }
    // How many of them are on a net: KiCad's export leaves netless copper out of the DSN.
    [[nodiscard]] std::size_t CountOnNets() const noexcept
    {
        return static_cast<std::size_t>(
            std::ranges::count_if(m_locked, [](const PCB_TRACK* track) { return track->GetNetCode() > 0; }));
    }

    TrackLocks(const TrackLocks&) = delete;
    TrackLocks& operator=(const TrackLocks&) = delete;
    TrackLocks(TrackLocks&&) = delete;
    TrackLocks& operator=(TrackLocks&&) = delete;

private:
    // The tracks this locked (the board owns them; none is removed meanwhile).
    std::vector<PCB_TRACK*> m_locked;
};

} // namespace perfboard::kicad
