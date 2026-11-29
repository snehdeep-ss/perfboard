// ScoredSheetFromLayout: the plain form of the readability score (Readability.hpp) filled from our own
// layout, with no KiCad (M8b2-T3, T2.6 rule 5). The KiCad fill (kicad_sch's SheetReadability) reads the same
// form from the saved files; on our own drawings the two must give the same counts.
#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"

#include <string_view>

namespace perfboard::schematic {

// One page of `layout` (`sheet`: a sheet's name; empty: the root page) as the score's form. A part's box per
// unit is the box round both ends of every pin of the unit and of unit 0, after the unit's turn, rounded out
// to the grid, at the unit's origin (part 1's BoxOf, turned: T2.6 rule 5). Each pin is at its connection end
// with the design's net. Wires, junctions, local and global labels, power symbols, PWR_FLAGs and sheet
// symbols come from the layout's items; fields and titles are shown, not scored. Throws
// core::EngineException (k_InvalidArgument) when a drawn part is not in the design, or its symbol text is
// missing from `symbolTexts` or does not read.
[[nodiscard]] ScoredSheet MakeScoredSheet(const SchematicLayout& layout, const Design& design,
                                          const SymbolTexts& symbolTexts, std::string_view sheet);

} // namespace perfboard::schematic
