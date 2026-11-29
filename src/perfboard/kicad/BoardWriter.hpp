// BoardWriter: saves a board as a NEW KiCad board file, with a copy of its project, so the copy opens in
// KiCad with the same rules (D1-T17; BACKLOG B20, the D1 plan's Q5 a). The engine never writes a user's
// file: every file it would write must not exist yet.
//
// What it writes, next to each other, as KiCad's own "Save a Copy" does (PCB_EDIT_FRAME::SavePcbCopy):
// - <name>.kicad_pcb: the board, with KiCad's own writer;
// - <name>.kicad_pro (and .kicad_prl): the loaded project, saved under the new name (net classes, design
//   rules and DRC severities live there, not in the board file);
// - <name>.kicad_dru: a copy of the board's custom rules file, if it has one.
// The zone fills are written as they are: after placement edits they can be from before the moves (no refill
// yet, BACKLOG B7); KiCad refills them on its next refill or DRC. A copy loads as the same board (the same
// model) but not the same fingerprint: KiCad's load puts the tracks in reverse order (BOARD::Add with
// BULK_INSERT, BACKLOG B147) and BoardFingerprint hashes the text in board order.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <filesystem>
#include <string>
#include <vector>

class BOARD;

namespace perfboard::kicad {

// Where a copy may go: `target` made absolute, if it lies inside `root` (perfboard-engine's --save-copy: the
// build folder, the D1 plan's Q5 a, never next to a user's board) and no file is there yet. Throws
// core::EngineException: k_InvalidArgument outside `root` (or with an empty root), k_Conflict if it exists.
// Checked before a long run, so a bad place is told at once; SaveBoardCopy checks again.
[[nodiscard]] std::filesystem::path CheckCopyPlace(const std::filesystem::path& target,
                                                   const std::filesystem::path& root);

// Saves `board` (loaded with its project by a BoardLoader) as `target`, which must end in ".kicad_pcb".
// Throws core::EngineException: k_InvalidArgument for another extension, k_Conflict if any of the files it
// would write already exists (nothing is written then), k_IoError if a file can't be written.
void SaveBoardCopy(BOARD& board, const std::filesystem::path& target);

// One file of a board exported in memory: its name and its bytes.
struct ExportedFile
{
    std::string name; // <name>.kicad_pcb, <name>.kicad_pro, ...
    std::string bytes;

    bool operator==(const ExportedFile&) const = default;
};

// The files SaveBoardCopy writes, in memory, sorted by name (D1-T17d: the Export call): written to a scratch
// folder (ScratchFolder) and read back, so nothing stays on the engine's machine. `name` is their stem. On a
// thread of its own (OwnKicadThread.hpp, L1-T3): the save draws KiCad IDs, and the caller's thread must not.
// Throws as SaveBoardCopy, and core::EngineException k_IoError if a file can't be read back.
[[nodiscard]] std::vector<ExportedFile> ExportBoardFiles(BOARD& board, const std::string& name);

} // namespace perfboard::kicad
