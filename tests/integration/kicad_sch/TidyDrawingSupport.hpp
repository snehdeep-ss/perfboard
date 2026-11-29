// Shared parts of the readable drawing's KiCad-half tests (M8b2-T6b): a design folder's transactions run
// through the worker's runner (step by step since M8b2-T7, as the KiCad-free runner draws them first), then
// every page laid out by the readable drawing on top, and the planted mistakes of T2.10 rule 5 on that push's
// edits.
//
// No KiCad here.

#pragma once

#include "perfboard/kicad_sch/TransactionRunner.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace perfboard::test_schematics {

// The repo's beacon-like design (tests/schematics/beacon-like/).
[[nodiscard]] std::filesystem::path BeaconFolder();

// The transaction lines of a design folder's transactions.jsonl (blank lines and '#' lines left out).
[[nodiscard]] std::vector<std::string> TransactionLines(const std::filesystem::path& folder);

struct RunCount
{
    int accepted = 0;
    int refused = 0;
    // M8b2-T8e (B922): the runner's layout at the end is the one StepLayoutWithoutKicad draws from the same
    // lines, byte for byte: the two halves draw the same thing from the same design.
    bool isLikeKicadFree = false;
};
// Each line through the runner, in turn.
RunCount RunLines(kicad_sch::TransactionRunner& runner, const std::vector<std::string>& lines);
// The lines drawn step by step with no KiCad, as the worker's runner draws them: each planned on the design
// so far and drawn by DrawTransaction; a refused one leaves the design, the drawing and the symbol texts as
// they were. The layout at the end.
[[nodiscard]] schematic::SchematicLayout StepLayoutWithoutKicad(const std::vector<std::string>& lines);
// Each design folder's transactions accepted and refused, as the KiCad-free runner counts them (the plan's
// T6a-1b page step table), by folder name; the repo's beacon-like design too. A design whose transactions are
// all refused must not pass on an empty drawing: only Solar-Module (no part) is known so.
[[nodiscard]] const std::map<std::string, RunCount>& KnownTransactions();

// Every page of the runner's design (the root page and each sheet), and LayoutSheets of all of them on top of
// the runner's layout, with its design and symbol texts.
[[nodiscard]] std::vector<std::string> PagesOf(const schematic::Design& design);
[[nodiscard]] schematic::DrawResult LayOutEveryPage(const kicad_sch::TransactionRunner& runner);

// T2.10 rule 5's two new planted mistakes, put into a push's edits (as TransactionRunner's edit hook gets
// them), on the layout `laidOut` they come from. Each names the nets it involves in `nets` (sorted).
// A wire of another net over a pin end: a wire one step to each side of a part's pin end, across the pin's
// own wire there (KiCad joins nothing: K1; its count of exits there is 4, so a junction is needed: K6).
void PlantWireOverPinEnd(std::vector<schematic::DrawEdit>& edits, const schematic::SchematicLayout& laidOut,
                         const schematic::Design& design, const schematic::SymbolTexts& texts,
                         std::vector<std::string>& nets);
// Two nets' wires along each other: a copy of a wire of one net, one step on along itself, as a wire of
// another net (KiCad's clean-up merges the two: K7).
void PlantWiresAlongEachOther(std::vector<schematic::DrawEdit>& edits, const schematic::Design& design,
                              std::vector<std::string>& nets);
// T2.10 rule 3's planted wrong name: every local label of one named net renamed `<net>_WRONG` (its pins
// stay one net, under another name). Gives the net's name in `net`.
void PlantWrongLocalName(std::vector<schematic::DrawEdit>& edits, const schematic::Design& design,
                         std::string& net);

} // namespace perfboard::test_schematics
