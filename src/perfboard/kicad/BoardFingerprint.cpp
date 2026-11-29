// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/BoardFingerprint.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/Hash.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/OwnKicadThread.hpp"

#include <board.h>
#include <ki_exception.h>
#include <pcb_io/kicad_sexpr/pcb_io_kicad_sexpr.h>
#include <picosha2.h>
#include <richio.h>
#include <string>
#include <utility>

namespace perfboard::kicad {

namespace {

// The board as KiCad's file writer writes it, in memory. The same calls KiCad's own local-history saver uses
// (board.cpp:4568-4571). On a thread of its own (B809): on every call the writer draws one KiCad item ID, for
// the default drill-symbol profile it compares the board's with (pcb_io_kicad_sexpr.cpp,
// formatDrillSymbolProfile: a DRILL_SYMBOL_PROFILE holds a KIID), and the board thread's next ID must not
// depend on whether anyone asked for a fingerprint (B447). That ID is never written, so the text is the same
// on either thread.
std::string BoardText(BOARD& board)
{
    STRING_FORMATTER formatter;
    RunOnOwnKicadThread([&] {
        try {
            PCB_IO_KICAD_SEXPR writer;
            writer.FormatBoardToFormatter(&formatter, &board);
        } catch (const IO_ERROR& error) {
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        "can't fingerprint board: " + KicadErrorText(error));
        }
    });
    return std::move(formatter.MutableString());
}

BoardFingerprint FingerprintOf(const std::string& text)
{
    return BoardFingerprint{core::Fnv1a64(text), static_cast<std::int64_t>(text.size())};
}

} // namespace

BoardFingerprint ComputeBoardFingerprint(BOARD& board)
{
    return FingerprintOf(BoardText(board));
}

BoardHashes ComputeBoardHashes(BOARD& board)
{
    const std::string text = BoardText(board);
    return BoardHashes{FingerprintOf(text), picosha2::hash256_hex_string(text.begin(), text.end())};
}

} // namespace perfboard::kicad
