// OpenFacts (L1-T4): what a board came with when it was opened, and what it asks for that perfboard doesn't
// do: the facts behind the MCP adapter's warnings at open (docs/design/mcp-tools.md, "Warnings at open").
// Read once, right after the load, from KiCad's own objects: the project and rules file the load read (B484),
// the board's own pair and length rules (its rules file, parsed by KiCad's parser, and its net classes), the
// parts with a grid of pads under their body (model::CountPadsUnder), the pours whose fill order the load
// chose (B613), and the parts, tracks and vias whose ID is not their own (L1-F3, B612).
//
// A plain header: no KiCad types (BOARD only declared), so the kernel and the API can use it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/ZoneTies.hpp"
#include "perfboard/model/GridPads.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

class BOARD;

namespace perfboard::kicad {

class BoardLoader;

// One pair or length rule of the board's own.
struct PairLengthRule
{
    enum class Source : std::uint8_t { k_RulesFile, k_NetClass };

    Source source = Source::k_RulesFile;
    std::string name; // the rule's name, or the net class's
    // A rule: its pair and length constraint kinds, by KiCad's keywords, each once, in k_pairLengthKinds'
    // order. A net class: what it sets for its pairs away from KiCad's defaults ("diff_pair_width",
    // "diff_pair_gap"), then "tuning_profile" when it names one.
    std::vector<std::string> kinds;
    std::int64_t diffPairWidthNm = 0; // a net class: the values behind `kinds` (0 or empty if not among them)
    std::int64_t diffPairGapNm = 0;
    std::string tuningProfile;
    std::vector<std::string> pairs; // a net class: its pairs, "<positive> / <negative>", sorted

    bool operator==(const PairLengthRule&) const = default;
};

// A part with a grid of pads under its body (BGA-class).
struct GridPart
{
    std::string partId; // KiCad's item ID (UUID text)
    std::uint32_t pads = 0;
    model::PadsUnder under;

    bool operator==(const GridPart&) const = default;
};

// L1-F3 (B612): a footprint, track, arc or via whose ID another item of the board has too, or that has the
// all-zero ID (KiCad's "no item": BOARD::ResolveItem finds nothing by it). perfboard finds these items by
// their ID to change, undo, check and record an edit (BoardEditor's parts, the model, the undo snapshots,
// the routing record, the saved zone overrides, the findings' items), so on such a board an edit can land on
// another item than the one meant.
struct SharedIdItem
{
    enum class Kind : std::uint8_t { k_Footprint, k_Track, k_Arc, k_Via };

    Kind kind = Kind::k_Footprint;
    std::string id;        // KiCad's item ID (UUID text)
    std::string name;      // a footprint's refdes; a track's, arc's or via's net ("" with no net)
    bool isZeroId = false; // the all-zero ID (else another item has the same one)

    bool operator==(const SharedIdItem&) const = default;
};

struct OpenFacts
{
    std::string projectFile;      // the project file's name, "" if none was read (B484)
    std::string rulesFile;        // the custom rules file's name, "" if there is none
    bool isRulesFileRead = false; // KiCad's DRC read it
    // The rules file's (its order), then the net classes' (by name).
    std::vector<PairLengthRule> pairLengthRules;
    std::vector<GridPart> gridParts;         // in the board's footprint order
    std::vector<PourOrder> pourOrders;       // B613, in the board's zone order
    std::vector<SharedIdItem> sharedIdItems; // L1-F3, as FindSharedIdItems gives them

    bool operator==(const OpenFacts&) const = default;
};

// The facts of the board `loaded` holds, as loaded (read before any change). A rules file KiCad's DRC read
// but that doesn't parse again here (never seen: the same parser) counts as not read: its rules can't be
// listed. `sharedIdItems` are FindSharedIdItems' of the same board, read once by the caller (the Session
// keeps its own list for its refusals and gives the facts a copy, so the board is scanned once).
[[nodiscard]] OpenFacts ReadOpenFacts(BoardLoader& loaded, std::vector<SharedIdItem> sharedIdItems);

// L1-F3 (B612): the board's footprints, tracks, arcs and vias whose ID another item of the board has too (any
// item KiCad's ID index can hold: parts and everything in them, tracks, pours, drawings, groups, ...), or
// that have the all-zero ID: the footprints in the board's order, then the tracks, arcs and vias in the
// board's order. Empty on a board where each has an ID of its own (every corpus board). Reads only: no ID is
// drawn and none is changed. The zones the load gave an ID (B601) have their own by then.
[[nodiscard]] std::vector<SharedIdItem> FindSharedIdItems(const BOARD& board);

// L1-F3: `items` in a few words, for a refusal: "part R1 (shared ID), via on GND (all-zero ID)", at most 5
// named, then how many more.
[[nodiscard]] std::string SharedIdItemsText(const std::vector<SharedIdItem>& items);

// L1-F3: what the user does about items whose ID is not their own, in every refusal's hint (the engine's; the
// MCP adapter's says the same). KiCad's PCB editor runs its Repair Board quietly at every open
// (pcbnew/files.cpp) and marks the board changed; its repair keeps the first of the items with one ID, so one
// item with the all-zero ID can stay; a paste gives new IDs (pcbnew/tools/pcb_control.cpp).
inline constexpr std::string_view k_sharedIdsFix =
    "open the board in KiCad's PCB editor and save it there (KiCad gives repeated IDs new ones when it opens "
    "a "
    "board, as its Tools > Repair Board does), then open it here again; an item KiCad leaves with the "
    "all-zero "
    "ID needs a new one: cut a part and paste it back in the same place (a paste gives new IDs), or delete a "
    "track or via and draw it again";

// L1-F3: kicad::BuildModel's refusal of a board where two parts share an ID (k_Conflict): our model keeps
// parts by ID, and no ID is changed. Its own type, so the API answers it as SHARED_ITEM_IDS and never
// mistakes another conflict at load for it.
class SharedPartIdsError : public core::EngineException
{
public:
    explicit SharedPartIdsError(const std::string& message)
        : core::EngineException(core::ErrorCode::k_Conflict, message)
    {
    }
};

} // namespace perfboard::kicad
