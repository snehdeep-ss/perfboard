// A KiCad-like joining check on a laid-out page (B881 item 2, B575): the runner's designs are checked with
// it, not only the router's made-up pages (RouterPages.hpp's CheckJoins). It joins the page's items as
// KiCad's connectivity does, from the layout alone: K1 (items whose connection points are one point; a wire's
// are its two ends), K2 (a junction joins every wire through it), K3 (a label on the middle of 2 or more
// wires joins them), K6 (at a point of 3 or more exits KiCad's repair adds a junction and joins every wire
// through it: counted by CountExits), and by name (labels of one text: local labels among themselves, global
// labels and power symbols among themselves). No KiCad.

#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"

#include <string>
#include <vector>

namespace perfboard::schematic::test_support {

// What the joins of page `sheet` get wrong: a net whose pins on the page are not all in one joined set (a net
// split), or a set that holds pins or wires of two nets (two nets joined; an open pin is a net of its own).
// Empty: all well.
[[nodiscard]] std::vector<std::string> CheckLayoutJoins(const SchematicLayout& layout, const Design& design,
                                                        const SymbolTexts& symbolTexts,
                                                        const std::string& sheet);

} // namespace perfboard::schematic::test_support
