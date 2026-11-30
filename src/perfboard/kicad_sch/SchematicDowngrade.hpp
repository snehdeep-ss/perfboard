// SchematicDowngrade: a saved schematic for an older KiCad (M8b3-T6), made by KiCad's own downgrade, the code
// behind `kicad-cli sch downgrade` (EESCHEMA_JOBS_HANDLER::JobDowngrade, eeschema/eeschema_jobs_handler.cpp).
// Our pinned KiCad writes schematic files only a KiCad nightly opens (file 20261025; KiCad 10.0 reads up to
// 20260306, 9.0 up to 20250114), so a user of KiCad 9 or 10 needs this copy to open our result. The board
// half does the same for a board (kicad/BoardDowngrade.hpp); this follows its steps.
//
// It works on a saved copy's files, never on the live schematic: it takes a folder that SaveSchematicCopy
// wrote (every sheet and the project file, in the newest format) and does what KiCad's own project export to
// an older version does with a schematic (kicad/project_downgrade.cpp), in its order:
//  1. the release by KiCad's own list (include/downgrade_target.h); an unknown name is a caller's mistake;
//  2. the project file first: KiCad's downgrade of the project document (DowngradeProjectFileJson), into the
//     report, as KiCad's export runs its settings guards before the schematic;
//  3. KiCad's schematic job itself, with an output folder (kicad-cli's --output): a private copy of every
//     sheet read from the files, KiCad's report on each (keep, approximate, leave out or block), refused if
//     anything blocks, refused if anything would be lost unless the caller accepts the loss (KiCad's
//     --force); else every sheet downgraded, written by that release's writer and read back, refused if the
//     text still holds a word the release can't read (KiCad: "this feature has no downgrade rule yet");
//  4. the project file written beside the sheets, through KiCad's project downgrade again (for 10.0 KiCad's
//     job writes it first, with the bus aliases and the top-level sheets; for 9.0 it is the saved copy's).
// The answer's report is the project's lines, then the schematic's, as KiCad's export puts them together. A
// block in the project's lines stops before the schematic, as KiCad's export does; a loss there alone refuses
// too, unless the loss is accepted (KiCad's job then runs as a dry run, for its report only). A copy with no
// project file gets none (KiCad's 10.0 job would write one). Nothing is forced in silence.
//
// No symbol library is written: a saved copy holds none (SchematicSaver.hpp; B531), and every sheet carries a
// copy of the symbols it uses, which KiCad's sheet downgrade handles.
//
// It runs on a thread of its own, as the board half's downgrade does (kicad/OwnKicadThread.hpp): KiCad's
// item-ID generator is per thread, so the worker's thread, with the live session, draws no ID. What keeps the
// session apart is that thread and KiCad's private copy of the files: KiCad's job loads the copy's project
// without making it the active one (no lock file, the session's project stays active). The new thread's
// generator is seeded first, so an ID the job draws is the same in every run; the same bytes from two runs
// are a measured fact (the tests, scripts/sch-open-check.sh), not something the seed promises by itself.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/schematic/PipeProtocol.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace perfboard::kicad_sch {

// The seed of the downgrade's own thread: fixed, and not the loader's k_itemIdSeed (1), so an item the
// downgrade makes never takes an ID the session drew.
inline constexpr std::uint32_t k_downgradeItemIdSeed = 0x9e3779b9U;

// KiCad's name of the release named by its name or ID ("KiCad 10.0", "10.0"; any case, as KiCad matches
// them); nothing for another name.
[[nodiscard]] std::optional<std::string> FindSchematicTarget(const std::string& nameOrId);
// The names, for a refusal: "'KiCad 10.0' ('10.0'), 'KiCad 9.0' ('9.0')".
[[nodiscard]] std::string SchematicTargetNames();

// The saved copy in `newestFolder` (as SaveSchematicCopy wrote it; `rootSheet` its root sheet's file name)
// for the release `ask.kicadTarget`, written into `outFolder` (which must not exist; KiCad's job makes it
// only when it writes) and read back into the answer's files. Throws core::EngineException: k_InvalidArgument
// for a release KiCad doesn't know (the message lists the names) or a folder without the root sheet;
// k_IoError if KiCad can't read the copy or write the files (with KiCad's own words). A refusal is not an
// exception: it is the answer's outcome, with KiCad's report and reason.
[[nodiscard]] schematic::SchDowngrade DowngradeSchematicCopy(const std::filesystem::path& newestFolder,
                                                             const std::string& rootSheet,
                                                             const std::filesystem::path& outFolder,
                                                             const schematic::SaveCopyParams& ask);

} // namespace perfboard::kicad_sch
