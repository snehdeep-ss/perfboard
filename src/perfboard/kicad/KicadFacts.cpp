// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/KicadFacts.hpp"

#include "perfboard/kicad/KicadIds.hpp"

#include <build_version.h>
#include <pcb_io/kicad_sexpr/pcb_io_kicad_sexpr.h>
#include <string>

namespace perfboard::kicad {

KicadFacts ReadKicadFacts()
{
    // KiCad's full version (KICAD_VERSION, KICAD_VERSION_FULL) is what `git describe --dirty` gave its build,
    // which differs from one checkout to another ("10.99.0-unknown", the fixed text of KiCadVersion.cmake,
    // when it finds no tag); the numbers alone and KiCad's own nightly flag don't.
    const std::string numbers = ToText(GetMajorMinorPatchVersion());
    return {.versionName = (IsNightlyVersion() ? "KiCad nightly " : "KiCad ") + numbers,
            .newestBoardFileVersion = SEXPR_BOARD_FILE_VERSION,
            .exportTargets = ListKicadTargets()};
}

} // namespace perfboard::kicad
