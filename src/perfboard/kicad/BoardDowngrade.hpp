// BoardDowngrade: a board for an older KiCad (L1-T3), made by KiCad's own downgrade, the code behind its
// "Export to an older version" and `kicad-cli pcb downgrade`. Our pinned KiCad writes board files only a
// KiCad nightly opens (file 20261031; KiCad 10.0 reads up to 20260206, 9.0 up to 20241229), so a user of
// KiCad 9 or 10 needs this copy to open our result (the L1 plan's S1 and S1b notes).
//
// It works on the board's files, never on a live board: it takes the newest-format files of an export
// (BoardWriter's ExportBoardFiles: <name>.kicad_pcb, .kicad_pro, .kicad_dru) and does what KiCad's
// JobDowngrade does, in its order:
//  1. the target by KiCad's own list (include/downgrade_target.h); an unknown name is a caller's mistake;
//  2. a private copy of the board read from the file, and KiCad's report on it: each feature newer than the
//     target is kept, approximated, left out ("drop") or blocks the target. The project file and the rules
//     file get KiCad's own downgrade of them too (the steps of KiCad's project export), into the same report;
//  3. refused if anything blocks; refused if anything would be approximated or left out, unless the caller
//     accepts the loss (KiCad's --force). Nothing is forced in silence;
//  4. written by that release's own writer from another fresh copy, and read back: refused if the text still
//     holds a word the target can't read (KiCad: "this feature has no downgrade rule yet");
//  5. the project and rules files written beside it. KiCad's view settings (.kicad_prl) stay behind, as in
//     KiCad's project export.
// One judgement of our own, before KiCad's report (B487, ViaProtection.hpp): for a target without via
// protection (KiCad 9.0), a via whose protection values are all an explicit "off" (what KiCad's loader gives
// every via of an older file) is not counted as a loss; the answer's notes say how many. After the write, a
// cheap guard: KiCad's second report (on the fresh copy it writes, with the project loaded) must hold no loss
// or block the first did not (KiCad's own job throws it away), its via-protection line aside when those vias
// were judged no loss.
//
// All of it runs on a thread of its own, in a scratch folder: KiCad's item-ID generator and its
// version-control context are per thread, so the caller's thread (the board thread, with the live session)
// draws no ID and keeps its context. That thread's ID generator is seeded (OwnKicadThread.hpp), so the same
// files give the same bytes.
//
// A plain public header (no KiCad types), so the kernel can include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/BoardWriter.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace perfboard::kicad {

// An older KiCad our pinned KiCad can write for, from KiCad's own list, newest first.
struct KicadTarget
{
    std::string name;                  // "KiCad 9.0"
    std::string id;                    // "9.0"
    std::int32_t boardFileVersion = 0; // the newest board file version it reads: 20241229

    bool operator==(const KicadTarget&) const = default;
};

[[nodiscard]] std::vector<KicadTarget> ListKicadTargets();
// The target named by its name or its ID, in any case, as KiCad matches them; nothing for another name.
[[nodiscard]] std::optional<KicadTarget> FindKicadTarget(const std::string& nameOrId);
// The names, for a refusal: "'KiCad 10.0' ('10.0'), 'KiCad 9.0' ('9.0')".
[[nodiscard]] std::string KicadTargetNames();

// One line of KiCad's report: a kind of feature the target can't hold as it is.
enum class DowngradeChangeKind : std::uint8_t {
    k_Approximate, // made into a simpler thing the target has (KiCad's LOWER)
    k_LeaveOut,    // left out (KiCad's DROP)
    k_Block,       // the target can't hold it at all (KiCad's BLOCK)
};

struct DowngradeChange
{
    DowngradeChangeKind kind = DowngradeChangeKind::k_Block;
    std::string feature; // KiCad's name: "Barcodes"
    std::string detail;  // KiCad's note; may be empty
    std::int32_t count = 0;

    bool operator==(const DowngradeChange&) const = default;
};

enum class DowngradeOutcome : std::uint8_t {
    k_Written,        // the files are written
    k_RefusedLoss,    // something would be approximated or left out, and the loss wasn't accepted
    k_RefusedBlocked, // something blocks the target
    k_RefusedNoRule,  // the written text still held a word the target can't read: nothing kept
};

struct DowngradeAsk
{
    std::string target;            // a name or ID FindKicadTarget knows
    bool shouldAcceptLoss = false; // KiCad's --force
};

struct Downgrade
{
    KicadTarget target;
    DowngradeOutcome outcome = DowngradeOutcome::k_RefusedBlocked;
    std::vector<ExportedFile> files; // written only: the board, its project, its rules file; sorted by name
    std::vector<DowngradeChange> changes; // KiCad's report in its order, kept features left out
    std::string reason;                   // a refusal in one line; empty when written
    std::vector<std::string> notes; // what was judged no loss, and why (B487: vias with protection "off")
};

// The board of `newest` (the files ExportBoardFiles gives, named <name>.kicad_pcb, ...) for `ask.target`.
// Throws core::EngineException: k_InvalidArgument for a target KiCad doesn't know (the message lists the
// names) or files without <name>.kicad_pcb; k_IoError if KiCad can't read the files or write the copy.
// A refusal is not an exception: it is the answer's outcome, with KiCad's report and reason.
[[nodiscard]] Downgrade DowngradeBoardFiles(const std::vector<ExportedFile>& newest, const std::string& name,
                                            const DowngradeAsk& ask);

} // namespace perfboard::kicad
