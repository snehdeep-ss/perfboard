// TracksHeldOff (internal, M7-T4; its own file since M7b-T7, which uses it too): while one lives, a board's
// unlocked tracks, arcs and vias are off its track list, so a copy KiCad's push-and-shove router makes then
// (SyncWorld) holds the locked copper only; then the list is put back exactly, in its order.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <board.h>
#include <pcb_track.h>
#include <utility>

namespace perfboard::kicad {

// While it lives, the board's unlocked tracks, arcs and vias are off its track list, so PNS's copy
// (SyncWorld) doesn't see them; then the list is put back exactly, in its order. BOARD hands out its list
// read-only; the board itself isn't const, so the cast is legal (as ADR-0019 does for its narrowed DRC). No
// item changes, nothing is freed, no commit is made, and KiCad's connectivity and item index never look at
// the list meanwhile.
class TracksHeldOff
{
public:
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): see above
    explicit TracksHeldOff(BOARD& board) : m_tracks(const_cast<TRACKS&>(board.Tracks())), m_saved(m_tracks)
    {
        std::erase_if(m_tracks, [](const PCB_TRACK* track) { return !track->IsLocked(); });
    }

    ~TracksHeldOff() { m_tracks = std::move(m_saved); }

    TracksHeldOff(const TracksHeldOff&) = delete;
    TracksHeldOff& operator=(const TracksHeldOff&) = delete;
    TracksHeldOff(TracksHeldOff&&) = delete;
    TracksHeldOff& operator=(TracksHeldOff&&) = delete;

private:
    TRACKS& m_tracks;
    TRACKS m_saved;
};

} // namespace perfboard::kicad
