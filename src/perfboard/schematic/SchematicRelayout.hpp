// SchematicRelayout: the re-layout op's pure half, "tidy the whole sheet" (M8b2-T8; the lead's rules: T2.11
// T8 of docs/plan/milestones/M8b2-readable-drawing.md; the user's Q92 a). The caller names sheets; each named
// page forgets every part's place and every drawn item and is laid out anew at once by the tidy rules
// (LayoutSheets: T6a-1's placement, then T6a-2's wiring). Every other page stays byte for byte; the design
// does not change. The KiCad half (one push, the guards, the proof, a journal entry of its own) is
// kicad_sch's SchematicSession::Layout.
//
// The step-by-step drawing's SHEET_FULL hints name it last, after the cures that work (T2.11 T7 rule 5): it
// rarely makes room for the refused change (T8's measurement: 2 of 92 cured), so the hints never promise it.
// The engine never tidies by itself: the caller decides (it moves every part of the sheets it names).
//
// A pure function, no KiCad: the same inputs give the same bytes.

#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"
#include "perfboard/schematic/TransactionReport.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

// How the op names the root page (T2.11 T8 rule 1); a sheet is named by its name.
inline constexpr std::string_view k_rootPageName = "/";
// The op_id of the op's one result in its answer (T2.11 T8 rule 5: a transaction's answer with one result).
inline constexpr std::string_view k_layoutOpId = "layout";

// The re-layout of the named sheets, worked out.
struct Relayout
{
    // LayoutSheets' result on the pages below. Refused: UNKNOWN_SHEET (a name the design does not have; the
    // hint lists the names it has), or LayoutSheets' own refusal (SHEET_FULL when a page does not fit A1;
    // INTERNAL, our own bug). A refusal has no edits and the layout before.
    DrawResult drawn;
    // The requested names, each once, in the request's order (T2.11 T8 rule 1: a name given twice counts
    // once): what the journal keeps. Empty when a name is unknown (the refusal comes first).
    std::vector<std::string> requested;
    // The pages laid out, by the drawing's names (the root page "", a sheet by its name), in the design's
    // order: the root page first, then the sheets. Every page for an empty request.
    std::vector<std::string> pages;
    // The op's one result note (T2.11 T8 rule 5): which sheets were laid out anew, how many parts they hold,
    // and that every part on them may have moved.
    std::string note;
    // One note for each page whose paper the re-layout changed (B873 item 2: the one place a page shrinks),
    // its kind beside its sentence (B904): shrunk, "sheet power shrank from A2 to A3: laid out again, it fits
    // A3"; grown, "the root page grew from A3 to A2: laid out again, it did not fit A3". None for a page that
    // kept its paper.
    std::vector<PageNote> pageNotes;
};

// The sentence a step-by-step SHEET_FULL's hint ends with (M8b2-T8; the lead's words of 2026-11-28): a
// re-layout of page `sheet` (the drawing's name: "" the root page) by the gRPC call's and the MCP tool's
// names, that it moves every part of the page, and that it rarely makes room for the change. Never a cure.
[[nodiscard]] std::string RelayoutNote(const std::string& sheet);

// The named sheets of `design` laid out again on top of `before` (see the top). `requested`: sheet names, "/"
// for the root page; empty: every page, the root page too.
[[nodiscard]] Relayout RelayoutSheets(const SchematicLayout& before, const Design& design,
                                      const SymbolTexts& symbolTexts,
                                      const std::vector<std::string>& requested);

} // namespace perfboard::schematic
