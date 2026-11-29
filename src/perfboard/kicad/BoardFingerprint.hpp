// BoardFingerprint: one number that changes whenever anything on the board changes.
//
// The board is written into memory with KiCad's own file writer (its compact form of the .kicad_pcb
// text; no file is written) and that text is hashed (core::Fnv1a64). An equal fingerprint means the
// text is almost certainly identical (a 64-bit hash, not a proof). Used to prove that undo restores a
// board exactly and that replaying a journal rebuilds the same board (ADR-0012).
//
// Cost: about the time KiCad takes to save the board: 3-84 ms on our test boards, about 1.5 s on the
// 81 MB Jetson board (it also builds the whole text in memory). Use it in tests, checks and replay,
// not after every edit in a hot loop.
//
// It CHANGES the board in one case: KiCad's writer first embeds fonts if the board's "embed fonts"
// setting is on, or removes embedded fonts if it is off (pcb_io_kicad_sexpr.cpp:319-324). That is a
// change outside a commit, and with fonts embedded the text depends on the fonts installed on the
// machine. None of our test boards embeds fonts; that case is untested (M2-T4 adds a test).
// Call it on the thread that owns the board, with no commit open, never at the same time as edits.
//
// KiCad's writer draws one KiCad item ID on every call (the default drill-symbol profile it compares the
// board's with holds one; the ID is never written), so the text is written on a thread of its own while the
// caller waits (RunOnOwnKicadThread, B809): the caller's thread draws no ID, so a fingerprint asked or not
// leaves the next ID of the session's edits the same (B447). The text, and so the number, is the same on
// either thread.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstdint>
#include <string>

class BOARD;

namespace perfboard::kicad {

struct BoardFingerprint
{
    std::uint64_t hash = 0;
    std::int64_t textBytes = 0; // length of the board's file text

    bool operator==(const BoardFingerprint&) const = default;
};

// Not thread-safe (see above). Throws core::EngineException (k_Internal) if KiCad can't write the board.
[[nodiscard]] BoardFingerprint ComputeBoardFingerprint(BOARD& board);

// The fingerprint and a SHA-256 of the same text (D1-T17d: the harness's gate sign-off wants a strong hash).
struct BoardHashes
{
    BoardFingerprint fingerprint;
    std::string sha256; // 64 lower-case hex digits

    bool operator==(const BoardHashes&) const = default;
};

// As ComputeBoardFingerprint (the same text, written once), with its SHA-256 too.
[[nodiscard]] BoardHashes ComputeBoardHashes(BOARD& board);

} // namespace perfboard::kicad
