// NaturalOrder: "natural" text order, as people sort names: digit runs compare as numbers ("R2" before "R10",
// "pad 2" before "pad 10"), everything else by byte. Equal numbers with different leading zeros ("R01", "R1")
// compare by text, so the order is total (two different strings are never "equal"). Used for refdes in the AI
// views (api::AiViews, docs/design/ai-views.md) and for pad numbers in the board model (kicad::ModelBuilder).
// No locale: the same order on every machine.

#pragma once

#include <string_view>

namespace perfboard::core {

[[nodiscard]] bool NaturalLess(std::string_view a, std::string_view b) noexcept;

} // namespace perfboard::core
