// ErcJson: an ErcReport as the schematic worker's JSON text (`perfboard-schematic erc`, M8b-T4). A plain,
// stable form for scripts and tests; the engine maps it to the proto's CheckReport (M8b-T8). The form is
// in src/perfboard/schematic/README.md, "The ERC JSON form"; a key is never renamed or dropped, only added.

#pragma once

#include "perfboard/schematic/ErcReport.hpp"

#include <string>

namespace perfboard::schematic {

// The report as JSON text, keys in a fixed order, indented by 2, ending in a newline. The same report gives
// the same bytes.
[[nodiscard]] std::string ToErcJson(const ErcReport& report);

// The same form on one line, with no newline at its end: the result of the worker's `erc` method on its pipe
// (M8b-T8), which the engine maps to the proto's CheckReport.
[[nodiscard]] std::string ToErcJsonLine(const ErcReport& report);

} // namespace perfboard::schematic
