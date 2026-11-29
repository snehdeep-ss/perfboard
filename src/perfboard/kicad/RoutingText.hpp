// RoutingText: the texts a routing edit (D1-T12) reads and keeps: the session file, every item as KiCad
// text, the board's own header, and the tracks' order. Used by BoardEditorRouting.cpp and RoutingChecks.cpp.
// RoutingText.cpp also defines BoardEditor.hpp's Summarize (D1-T13: a hash over the record's texts).
//
// Internal: it works on KiCad's types, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/BoardEditor.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// KiCad's classes, under KiCad's names (not ours, so our naming rule doesn't apply).
class BOARD;
class BOARD_ITEM; // NOLINT(readability-identifier-naming): KiCad's class name
class PCB_TRACK;  // NOLINT(readability-identifier-naming): KiCad's class name

namespace perfboard::kicad::routing {

// Every track, arc and via ID in board order (BOARD::Tracks()). KiCad's file writer sorts the tracks, so the
// fingerprint can't see this order, but the DSN export walks them in it (BACKLOG B108): an exact undo puts it
// back, and the restore compares it directly.
[[nodiscard]] std::vector<std::string> TrackOrderIds(BOARD& board);

// The index one past the S-expression that opens at `open` (a '('), with quoted strings skipped (a quote
// inside a string ends nothing, and KiCad's writer escapes it as \"); npos if it never closes.
[[nodiscard]] std::size_t SexprEnd(const std::string& text, std::size_t open);

// Removes the session's (placement ...) part from the text: the import would otherwise move every footprint
// it lists (specctra_import.cpp, FromSESSION), and our placement edits are never part of a routing session.
// Returns the bytes removed (0 if there is none). Throws core::EngineException k_InvalidArgument for a
// session whose brackets don't close.
std::int64_t StripPlacement(std::string& session);

// Whether the session text has the parts KiCad's import needs beyond the parse: a (routes ...) part of
// (session ...) with a (library_out ...) part in it (specctra_import.cpp, FromSESSION).
[[nodiscard]] bool HasRoutesPart(const std::string& session);

// One item's KiCad text, from KiCad's own item writer (it parses back to an equal item, ADR-0012).
[[nodiscard]] std::string FormatItem(const BOARD_ITEM& item);

// Each item's ID and KiCad text, in the given order.
[[nodiscard]] std::vector<RoutingItem> CaptureItems(const std::vector<BOARD_ITEM*>& items);

// The board's text up to its first item: version, layers, setup and the nets, so a parser can read item
// texts that name layers and nets. KiCad writes it in one line, so the cut is found by walking the
// top-level parts of "(kicad_pcb ...)": the first one that is no header part is the first item.
[[nodiscard]] std::string BoardHeaderText(BOARD& board);

// The removed items made again from their KiCad texts, one per text, in the record's order. Each text is
// parsed ALONE inside a board made of the board's own header: KiCad's parser keeps only one of two identical
// items (the multichannel demo has such copies), and the header carries the nets. Each item keeps the ID in
// its text and gets its net from the board by name; the caller stages them into its commit. Throws
// core::EngineException: k_InvalidArgument (a text that doesn't parse, is no single track or reads back with
// another ID), k_NotFound (its net is gone from the board).
[[nodiscard]] std::vector<std::unique_ptr<PCB_TRACK>> RemakeItems(BOARD& board,
                                                                  const std::vector<RoutingItem>& removed);

} // namespace perfboard::kicad::routing
