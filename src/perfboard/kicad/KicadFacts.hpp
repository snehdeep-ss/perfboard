// KicadFacts (L1-T10, B667): what the KiCad this engine is built on says of itself: its version by name, the
// newest board file version it reads (the one it writes), and the older releases it can write a board for
// (BoardDowngrade's list, KiCad's own include/downgrade_target.h). The engine's `--version` prints them and
// every SessionInfo carries them, so the MCP adapter asks the engine instead of keeping its own table.
//
// Read from KiCad's compiled-in constants only: no KiCad start-up is needed, no file is read, and the answer
// is the same on every call and every machine (no build date, no build path).
//
// A plain header: no KiCad types, so the API and the engine program can use it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/BoardDowngrade.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace perfboard::kicad {

struct KicadFacts
{
    // KiCad's version by name: "KiCad nightly 10.99.0" for a nightly build, "KiCad 10.0.1" for a release.
    std::string versionName;
    std::int32_t newestBoardFileVersion = 0; // the newest board file version it reads and writes: 20261031
    std::vector<KicadTarget> exportTargets;  // the older releases it writes for, newest first

    bool operator==(const KicadFacts&) const = default;
};

[[nodiscard]] KicadFacts ReadKicadFacts();

} // namespace perfboard::kicad
