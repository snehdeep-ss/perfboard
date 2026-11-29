// PlacedCopperCheck (L1-P1, B615 option a): KiCad's own copper checks on a placement before it is committed,
// on a private copy of the board, so the live board and its thread are never touched.
//
// The placement search judges courtyards and holes only, so a placement it calls legal can put copper on
// copper (docs/research/shorts-on-our-placement.md: shapes A to E). This check runs after the search, on its
// legal tries in the order the caller gives (the kernel gives them by cost, the winner first):
// - The copy: the board, its project and its rules file written to a scratch folder as the export writes them
//   (SaveBoardCopy), then read back with a settings manager of its own (as KiCad's own downgrade reads a
//   board, so the session's one BoardLoader and KiCad's shared settings manager are not touched), then set up
//   as KiCad's loader sets up a board (DRC engine and rules, exclusions, connectivity, net classes, component
//   classes), less the three things that loader writes into KiCad's globals (the drawing sheet, its file
//   name, the layer names), which would change later pictures. One copy for the whole job.
// - Each try: its changes applied to the copy by a BoardEditor (the same changes the live commit would make),
//   the scoped check of the parts it moves, then the copy put back exactly (RestorePlacements). A finding of
//   that check counts for the try when it is of a copper type (k_copperTypes), not excluded by the board, and
//   names an item of a part the try moved, unless all its items belong to one and the same part (then it
//   moved with the part: the placement did not make it, as a part's own pads of two nets). So a moved part
//   put back into a clearance it already broke counts, and so do two moved parts that touched before and
//   touch again (the lead's rule, L1-P1's review: "by items" was too loose); no check of the board as given
//   is needed. Errors and warnings both count. Of those, a finding that names a track, arc or via that isn't
//   locked is an old-track finding: those tracks go at a route that clears the old tracks, so it is counted
//   apart and doesn't make the try unclean; a locked one stays at such a route, so it does. Findings that
//   name a copper pour are never given (ScopedDrc: "pending refill").
// - It stops at the first clean try.
//
// All of it runs on a thread of its own (OwnKicadThread.hpp): the copy, its commits and the check draw KiCad
// IDs only there, so the calling thread's next ID is what it was. The live board is only read (the save also
// brings its net classes and text variables up to date first, as every save does). KiCad's DRC providers are
// one set for the process, and the copy's DRC engine points them at itself: on every way out they point at
// the live board's engine again. The caller waits; call it on the board's thread, never while another KiCad
// call runs.
//
// No KiCad types in this header.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

class BOARD;

namespace perfboard::kicad {

// The copper types the check judges, by KiCad's rule key, sorted (L1-P1, exit check 2e).
inline constexpr std::array<std::string_view, 3> k_copperTypes = {"clearance", "hole_clearance",
                                                                  "shorting_items"};

// One try: a placement as the live commit would make it.
struct CopperTry
{
    std::vector<PlacementChange> changes;  // empty: nothing moves, and the try is clean
    std::vector<std::string> movedPartIds; // the parts its changes move, by ID
};

struct CopperTryResult
{
    // The findings that make the try unclean, sorted as a DRC sorts them (IsDrcOrderBefore).
    std::vector<BoardInspector::DrcViolation> findings;
    // The new findings that name a track, arc or via that isn't locked (and no other reason to count),
    // sorted.
    std::vector<BoardInspector::DrcViolation> oldTrackFindings;
    double checkMs = 0.0; // timing only

    [[nodiscard]] bool IsClean() const noexcept { return findings.empty(); }
};

struct CopperCheckResult
{
    // One per try checked, in the order given; the last one is the first clean try, if any is clean.
    std::vector<CopperTryResult> tries;
    bool isCancelled = false; // `isCancelled` said so before a try: the tries checked so far stand
    bool hasPours = false;    // the board has copper pours (zones that aren't rule areas): not judged here
    // Timing only (a steady clock), never in a journal.
    double saveMs = 0.0; // SaveBoardCopy of the live board
    double loadMs = 0.0; // the private load, its set-up and the scoped check's set-up
    double totalMs = 0.0;

    // The index into `tries` of the first clean try, or -1.
    [[nodiscard]] std::int64_t FindCleanTry() const noexcept
    {
        return !tries.empty() && tries.back().IsClean() ? static_cast<std::int64_t>(tries.size()) - 1 : -1;
    }
};

// The check above on `board` (loaded by BoardLoader, inside a running HeadlessProgram; only read here).
// `isCancelled`, if given, is asked before each try, on the check's own thread. Throws core::EngineException
// as the steps it runs do (k_IoError: the scratch folder or the copy can't be written or read; k_NotFound: a
// part ID the board doesn't have; BoardEditor's codes for a bad change); the live board is unchanged then
// too.
[[nodiscard]] CopperCheckResult CheckPlacedCopper(BOARD& board, const std::vector<CopperTry>& tries,
                                                  const std::function<bool()>& isCancelled = {});

// What the scoped DRC of some parts gives on the private copy, and the copy's times.
struct CopyCheck
{
    std::vector<BoardInspector::DrcViolation> findings; // every type, sorted as ScopedDrc gives them
    double saveMs = 0.0;
    double loadMs = 0.0; // the private load, its set-up and the scoped check's set-up
    double checkMs = 0.0;
};

// The scoped DRC of the parts `partIds` (ScopedDrc::RunOnParts) on the private copy the check above makes,
// made the same way: for the test that the copy judges as the live board does (the lead's addition 1).
[[nodiscard]] CopyCheck RunScopedDrcOnCopy(BOARD& board, const std::vector<std::string>& partIds);

} // namespace perfboard::kicad
