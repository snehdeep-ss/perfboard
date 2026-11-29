// DrawnGeometry: what the readable drawing's own geometry says of its drawn items, for KiCad's half to draw
// them and to set KiCad's own drawing beside them (M8b2-T6b; the lead's rules: T2.10 of
// docs/plan/milestones/M8b2-readable-drawing.md). No KiCad.
//
// - The proof's name rule (T2.10 rule 3, Q97 a): a named net drawn with local labels on a page gets one name
//   from KiCad, "/NAME" on the root page and "/sheet/NAME" on a sheet; LocalLabelNetNames gives the compare
//   (NetlistCompare.hpp) that name for each such net, and for no other.
// - A field's and a title's text: centred in its box (T2.9 A6, A16), running along x, or along y for a power
//   symbol's Value run along its body (TidyShapes' ValueForm::k_Along); TextRunsAlongX tells which.
// - A power symbol's or a PWR_FLAG's own Value field is a field item named "power <pin>" or "flag <pin>" with
//   the part as owner (T6a-1's reading 2); PowerSymbolOfField finds the symbol item it belongs to.
// - The layout's pin ends and boxes of an item (the same as CheckLayout's, T2.5 rule 5), for the compare with
//   KiCad's own (T2.10 rule 1: every turn and mirror's pin ends and body box).
#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/NetlistCompare.hpp"
#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"

#include <optional>
#include <string>
#include <vector>

namespace perfboard::schematic {

// For each named net of `design` (not an engine name, Q99) drawn with a local label, the name KiCad gives it:
// "/" + the name on the root page, "/" + sheet + "/" + the name on a sheet. A net with local labels on two
// pages gets none (KiCad would give it two names: the compare then finds it).
[[nodiscard]] LocalNetNames LocalLabelNetNames(const SchematicLayout& layout, const Design& design);

// Whether a k_Field's or a k_Title's text runs along x in its box (else along y): the box is as long as the
// text one way and as high as a text row the other way, and the way that fits the text's length is the way
// it runs.
[[nodiscard]] bool TextRunsAlongX(const DrawnItem& item);

// The power symbol or PWR_FLAG item of `layout` whose own Value field `field` is ("power 3" or "flag 3" on
// the same sheet and owner, and that symbol on pin 3); none for a part's own field.
[[nodiscard]] const DrawnItem* PowerSymbolOfField(const SchematicLayout& layout, const DrawnItem& field);

// One pin of a drawn part's unit where the layout's pin math puts it (A2: K9's transform, whole nm).
struct DrawnPinEnd
{
    std::string number;
    PointNm endNm;

    auto operator<=>(const DrawnPinEnd&) const = default;
};

// The pin ends of a k_Symbol item (its unit's pins and unit 0's), on the page, in pin-number order. Throws
// core::EngineException (k_InvalidArgument) when its part or its symbol text is missing or does not read.
[[nodiscard]] std::vector<DrawnPinEnd> LayoutPinEnds(const DrawnItem& symbol, const Design& design,
                                                     const SymbolTexts& symbolTexts);

// The layout's own box of a drawn item, as H1 on the layout takes it (T2.5 rule 5): a part's unit its body
// box (A3: KiCad's body and pins must lie inside it), a label, power symbol, PWR_FLAG or no-connect flag its
// box, a field or a title its box; none for a wire, a junction or a sheet symbol. Throws as LayoutPinEnds.
[[nodiscard]] std::optional<ScoredBoxNm> LayoutBoxOf(const DrawnItem& item, const Design& design,
                                                     const SymbolTexts& symbolTexts);

} // namespace perfboard::schematic
