// SheetReadability: the readability score of a loaded KiCad project (M8b2-T3, T2.6 rules 5 to 7): each page's
// plain form read from KiCad's own items (ReadScoredSheet in the .cpp), counted by
// schematic::CountReadability, and H1's overlaps by KiCad's own boxes (the plan's FindOverlaps:
// schematic::FindBoxOverlaps). The worker's `readability` command prints what this returns. It changes
// nothing.
//
// What is read, per page (each page once: a page used by several sheet symbols is read at its first instance,
// the lowest sheet path, as the spike's script does):
// - parts: placed symbols that are not power symbols (a power library symbol, or a reference starting
//   '#') and whose reference is a part of KiCad's netlist; each unit's box round both ends of its pins
//   (KiCad's pin positions, `SCH_PIN::GetPosition` and `GetPinRoot`), rounded out to the grid; pins of the
//   unit, of unit 0 and of the placed body style, hidden ones too;
// - nets: KiCad's netlist of the project (ReadDesign), with its pin types, less KiCad's `unconnected-(...)`
//   nets: such a pin is on no net, as our layout's fill has it, for the counts and the groups alike
//   (M8b2-T4);
// - R4's groups (M8b2-T4): schematic::FindSheetRoles on that design, for the page's parts by KiCad's sheet
//   path; each page's report also prints them ("roles"), so a script can set them beside the spike's;
// - wires (lines on the wire layer), junctions, local, global and hierarchical labels, power symbols,
//   PWR_FLAGs, sheet symbols.
// The wired pieces are worked out by schematic::FindWiredPieces from KiCad's own wires, junctions and pin
// points (the same code that counts our layout, so both fills are counted alike), and KiCad's connection
// graph judges them: a piece whose pins KiCad puts in two subgraphs is counted (`kicad_split_pieces`, must be
// 0).
//
// H1 (T2.5 rule 5): a part's symbol, a power symbol and a PWR_FLAG are each their body and pins
// (`GetBodyAndPinsBoundingBox`) and each shown field apart (for a power symbol or flag: its Value); every
// other item (label, sheet symbol, no-connect flag, text) its `GetBoundingBox`. A power symbol's whole box
// (body and Value in one) is kept as a shown number only (PowerSymbolBox::k_Whole).
//
// License: GPL-3.0-or-later (links KiCad).
#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/ReadabilityReport.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

class SCHEMATIC;

namespace perfboard::kicad_sch {

class SchematicLoader;

struct ReadabilityOptions
{
    // Q98's list for a cut design (SignalNetRule); none: the plan's rule.
    std::optional<std::set<schematic::PinRef>> signalNetPins;
    bool withOverlaps = false; // add H1's pairs to each page's report
};

// One page's score as MeasureReadability prints it (M8b2-T6b: a test sets it beside the layout's own fill).
struct PageReadability
{
    std::string name;  // the page's file name without ".kicad_sch"
    std::string sheet; // the sheet's name (the drawing's), empty for the root page
    schematic::ReadabilityResult result;
    schematic::SheetRoles roles;
    std::vector<schematic::OverlapPair> overlaps; // H1's pairs, sorted by name
    // Shown only, with `withOverlaps`: the pairs with each power symbol's and flag's whole box (k_Whole).
    // NOLINTNEXTLINE(readability-redundant-member-init): "{}" for GCC, as in kernel/SessionTypes.hpp
    std::vector<schematic::OverlapPair> overlapsWholePower{};
};

// Every page, in the order of the file names.
[[nodiscard]] std::vector<PageReadability> ReadPagesReadability(SchematicLoader& loader,
                                                                const ReadabilityOptions& options);

// One JSON line per page (schematic::ReadabilityJson, the page's file name without ".kicad_sch" as its name),
// in the order of the file names.
[[nodiscard]] std::string MeasureReadability(SchematicLoader& loader, const ReadabilityOptions& options);

// How a power symbol's or PWR_FLAG's H1 box is taken. T2.5 rule 5 (the lead's decision of 2026-11-27, B882):
// like a part, its body and pins, and its shown Value apart, as the readable drawing places and counts them.
// The whole box (`GetBoundingBox`, body and Value in one) also covers the empty corner between the symbol and
// its Value, the rectangle rule 5 never takes for a part; it stays a shown number only (the engineers'
// sheets' count before 2026-11-27).
enum class PowerSymbolBox : std::uint8_t {
    k_BodyAndValueApart,
    k_Whole,
};

// M8b2-T6b (T2.10 rule 4, the plan's FindOverlaps): H1's pairs by KiCad's own boxes on one page of the
// worker's schematic (the drawing's sheet name; empty: the root page), read as MeasureReadability reads
// them, the parts by `design`; sorted by name. None for a sheet the schematic does not have.
[[nodiscard]] std::vector<schematic::OverlapPair>
FindKicadOverlaps(SCHEMATIC& kicadSchematic, const schematic::Design& design, const std::string& sheet,
                  PowerSymbolBox powerBox = PowerSymbolBox::k_BodyAndValueApart);
// The pairs of FindKicadOverlaps on each of `sheets` (by T2.5 rule 5: k_BodyAndValueApart), added up.
[[nodiscard]] std::int64_t CountKicadOverlaps(SCHEMATIC& kicadSchematic, const schematic::Design& design,
                                              const std::vector<std::string>& sheets);

} // namespace perfboard::kicad_sch
