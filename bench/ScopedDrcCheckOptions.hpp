// ScopedDrcCheckOptions: perfboard-scoped-drc-check's command line (M5-T7b; the program: ScopedDrcCheck.cpp).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/KicadThreads.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace perfboard::bench {

struct ScopedDrcCheckOptions
{
    std::filesystem::path board;
    std::int64_t edits = 100;        // part 1's seeded one-op edits
    std::int64_t fivePartEdits = 10; // part 1's five-part edits
    std::int64_t undos = 20;         // M5-T9: part 1's extra undos, in place of seeded edits
    std::int64_t refills = 2; // M5-T10: part 1's refills, between the edits (each also undone and redone)
    // M5-T11: part 1's hostile edits (HostileEdits.hpp), beside the seeded ones; 0: none, and no maker built.
    std::int64_t hostileEdits = 0;
    std::int64_t chainEdits = 60; // part 3
    std::int64_t speedEdits = 0;  // part 2, at each pool size
    std::vector<std::size_t> pools{kicad::k_scopedDrcThreads};
    std::uint64_t seed = 1;
    bool isSpeedOnly = false; // part 1's edits made, not checked
    // M5-T11: an AI's recorded edits (request lines: apply and undo) judged in place of part 1's seeded ones,
    // after the start's requests (applied unchecked: the board the AI was given). Empty: none.
    std::filesystem::path recorded;
    std::filesystem::path start;
    // M5-T11 (exit check 9): where part 1 saves the board after its last edit (Session::SaveCopy), for
    // kicad-cli's second look. Empty: no copy.
    std::filesystem::path saveCopy;
};

// Reads the program's command line (ScopedDrcCheck.cpp's top comment; each option once, any order). Throws
// std::invalid_argument for an unknown option, a missing value, a count below 0 or a pool size below 1.
[[nodiscard]] ScopedDrcCheckOptions ParseScopedDrcCheckOptions(std::span<char*> args);

} // namespace perfboard::bench
