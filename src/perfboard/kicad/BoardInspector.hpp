// BoardInspector: read-only questions about a loaded board. What's on it, how many connections
// are still unrouted, and what a full design rule check (DRC) finds.
//
// The answers are plain C++ structs with no KiCad types, so callers (main, later the API) don't
// need KiCad headers. The inspector never changes the board.
//
// Times are measured on a steady clock, in milliseconds.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

class BOARD;

namespace perfboard::kicad {

class BoardInspector
{
public:
    struct ItemCounts
    {
        std::int64_t footprints = 0;
        std::int64_t tracks = 0; // track segments and arcs, not vias
        std::int64_t vias = 0;
        std::int64_t routedLengthNm = 0; // the tracks' and arcs' total length (D1-T14)
        std::int64_t zones = 0; // every zone of the board: pours, teardrops and rule areas (not a part's own)
        std::int64_t nets = 0;
        std::int64_t copperLayers = 0;
        // M5-T15 (B254, the harness's item 27): what a placement can break besides tracks and vias.
        std::int64_t pours = 0;       // copper zones of the board: not rule areas, teardrops or a part's own
        std::int64_t filledPours = 0; // of them, those with fill copper on a layer now
        // Footprints whose copper reaches past their pads: a shape or a zone of their own on a copper layer
        // (a net tie, an antenna, microwave's stubs); their texts on copper don't count.
        std::int64_t partsWithCopper = 0;

        bool operator==(const ItemCounts&) const = default;
    };

    struct RatsnestResult
    {
        std::int64_t unroutedConnections = 0;
        double durationMs = 0.0;
    };

    // B723: what kind of thing a DRC finding's item is (KiCad's item type, a zone and a text told apart).
    enum class ItemKind : std::uint8_t {
        k_Unknown, // the board no longer has the item
        k_Pad,
        k_Track, // a straight segment
        k_ArcTrack,
        k_Via,
        k_Zone, // no rule area and no teardrop: a copper pour, mostly
        k_Teardrop,
        k_RuleArea,
        k_Footprint,
        k_ReferenceText,
        k_ValueText,
        k_FootprintText, // another field, text, text box or table cell of a part
        k_BoardText,     // a text, text box or table cell of the board
        k_GraphicShape,
        k_BoardEdge, // a shape on Edge.Cuts (a part's too) or the board's outline
        k_Dimension,
        k_Other, // a table as a whole, a barcode, a target, an image, a group, a generator, a point
    };

    // One item a DRC violation names (M5-T5).
    struct ViolationItem
    {
        std::string id;     // KiCad's item ID (UUID text)
        std::string refdes; // the footprint's refdes if the item is a footprint or part of one, else empty
        std::string net;    // the item's net if it is copper on a net (pad, track, via, zone), else empty
        // M5-T9: the ID of the footprint the item is or belongs to, else empty: which part a finding names,
        // also where parts share a refdes (kernel::FindingSet). The "{}" keeps GCC's
        // -Wmissing-field-initializers quiet where an aggregate initialization leaves it out.
        std::string partId{}; // NOLINT(readability-redundant-member-init)
        // B723: what the item is, KiCad's own words for it (GetItemDescription, full, in mm, as kicad-cli's
        // report prints it), its lock (IsLocked: its own or its group's, a pad's part's too) and whether it
        // is a pour (IsPour: a zone that is no rule area, whose fill a move makes stale). Never part of a
        // finding's key (kernel::FindingSet::KeyOf), of its order or of a journal: the API gives them.
        ItemKind kind = ItemKind::k_Unknown;
        std::string description{}; // NOLINT(readability-redundant-member-init): as partId above
        bool isLocked = false;
        bool isPour = false;

        // Order and sameness by ID first, then refdes, net and part ID only, as before B723: an item is the
        // same item whatever KiCad says of it now (a part locked since is still the finding's part:
        // ScopedDrcTest).
        [[nodiscard]] auto Identity() const noexcept { return std::tie(id, refdes, net, partId); }
        auto operator<=>(const ViolationItem& other) const { return Identity() <=> other.Identity(); }
        bool operator==(const ViolationItem& other) const { return Identity() == other.Identity(); }
    };

    // One DRC violation, as plain data (M3-T7).
    struct DrcViolation
    {
        std::string type;     // KiCad's rule key, e.g. "clearance" (RC_ITEM::GetSettingsKey)
        std::string message;  // KiCad's text, untranslated, with the details (e.g. "(clearance 0.2 mm; actual
                              // 0.1 mm)")
        bool isError = false; // its severity: error, else warning (KiCad's: the rule's own, else the board's)
        // Every item KiCad names (RC_ITEM::GetIDs; no limit: often two, a solder mask bridge three, the mask
        // opening and the two copper items it joins, a connection-width or length finding can name many), in
        // their IDs' order (M5-T5). KiCad gives them in the order its check met them, which can follow memory
        // addresses (connection_width does: D1-T17d, B188).
        std::vector<ViolationItem> items;
        std::int64_t xNm = 0; // where KiCad reports it (where KiCad would put its marker)
        std::int64_t yNm = 0;
        int layer = -1; // KiCad's layer number, or -1 (UNDEFINED_LAYER)
        // M5-T5 (B2): the board's project excludes it (KiCad's "exclude this violation", kept in the
        // .kicad_pro). Then it isn't counted in DrcResult's errors, warnings and countByType, but in
        // excludedByType.
        bool isExcluded = false;
        std::string exclusionComment; // the designer's note on that exclusion; may be empty
        // M5-T6 (B1): for a `lib_footprint_issues` finding that only says the part's footprint library can't
        // be used (in no library table the engine reads, disabled, or unreadable), that library's name; else
        // empty. Such a part is "not checked", not a finding of the board: it isn't counted in DrcResult's
        // errors, warnings, countByType or excludedByType, but in librariesNotChecked. One the board also
        // excludes (isExcluded) still counts there, under "not checked", never under excludedByType.
        std::string uncheckedLibrary;
    };

    // M5-T6 (B1): one footprint library KiCad's library checks couldn't compare parts with.
    struct LibraryNotChecked
    {
        std::string library;    // the library's name, as the parts' footprint IDs give it
        std::string reason;     // why, a fixed text (B449): e.g. "not in the project's library table"
        std::int64_t parts = 0; // the parts that name it, so weren't checked
        // KiCad's own error text for a library that "can't be read", for a person (`hello` prints it): it can
        // name this machine's folders, so the API leaves it out and no check compares it; else empty.
        std::string kicadMessage{}; // NOLINT(readability-redundant-member-init): as partId above

        bool operator==(const LibraryNotChecked&) const = default;
    };

    struct DrcResult
    {
        std::int64_t errors = 0;                         // not counting excluded violations
        std::int64_t warnings = 0;                       // the same
        std::map<std::string, std::int64_t> countByType; // KiCad's rule name -> count, sorted; none excluded
        std::map<std::string, std::int64_t> excludedByType; // M5-T5: the excluded violations, the same way
        // M5-T6: the libraries whose parts weren't checked, sorted by name. Empty when every part was
        // compared with its library (or names none).
        std::vector<LibraryNotChecked> librariesNotChecked;
        // Every violation, excluded and unchecked ones too (marked), in KiCad's (thread) order.
        std::vector<DrcViolation> violations;
        // Types whose count reached KiCad's per-type cut-off (199; 499 for clearance and unconnected items):
        // their counts mean "at least". Empty in the engine, which lifts the cut-off (patch 0008,
        // HeadlessProgram).
        std::vector<std::string> cappedTypes;
        std::vector<std::string> ignoredTypes; // rules the board's own settings switch off ("ignore"), sorted
        std::string failure; // empty, or why the check stopped early (then the counts are partial)
        double durationMs = 0.0;
    };

    // One net's copper and its ratsnest as KiCad has them now (M4-T8: for the check of the model's
    // wirelength).
    struct NetCopper
    {
        std::string name;
        std::int64_t pads = 0;       // pads on this net
        std::int64_t copperPads = 0; // of them, pads with copper (the ratsnest only knows those)
        std::int64_t offsetPads = 0; // of them, pads whose copper centre isn't their anchor (a pad offset)
        std::int64_t tracks = 0;     // track segments and arcs
        std::int64_t vias = 0;
        std::int64_t zones = 0; // copper zones (teardrops included)
        std::int64_t ratsnestEdges = 0;
        std::int64_t ratsnestLengthNm = 0; // the sum of its edges' lengths (KiCad's GetTotalAirlineLength)

        bool operator==(const NetCopper&) const = default;
    };

    // One layer the board has turned on (D1-T17d).
    struct BoardLayer
    {
        int number = 0;   // KiCad's layer number (PCB_LAYER_ID)
        std::string name; // the board's own name for it
        bool isCopper = false;
        bool isUsed = false; // anything is drawn on it: a track, via, pad, zone, drawing or visible text, a
                             // footprint's included

        bool operator==(const BoardLayer&) const = default;
    };

    // `board` must outlive the inspector.
    explicit BoardInspector(BOARD& board) noexcept : m_board(&board) {}

    [[nodiscard]] ItemCounts CountItems() const;

    // Every layer the board has turned on, in KiCad's layer order (D1-T17d).
    [[nodiscard]] std::vector<BoardLayer> ListLayers() const;

    // Every net but net 0, sorted by name, from the ratsnest as it is (call ComputeRatsnest first if the
    // board changed without a commit).
    [[nodiscard]] std::vector<NetCopper> ListNetCopper() const;

    // Recomputes which pads still need a connection.
    // A KiCad error (IO_ERROR) becomes core::EngineException (k_Internal); other standard
    // exceptions (e.g. std::bad_alloc) pass through unchanged.
    [[nodiscard]] RatsnestResult ComputeRatsnest();

    // Runs every DRC check with the board's own rules and severities. Ignored rules are not
    // counted. Returns each violation too, with the refdes and net of its items (looked up after the
    // checks, on this thread: KiCad's item lookup isn't safe from its DRC threads). Adds no markers.
    // Exclusions (M5-T5, B2) are found as kicad-cli finds them: the board's excluded markers (made when the
    // board loaded, from its project) against a marker made for each violation, never added to the board.
    // KiCad's key holds the marker's exact place, its items and, for a few types, its layer: so once an
    // item moves, its exclusion no longer matches and the violation counts again, as in KiCad.
    // The library checks (M5-T6) compare each part with its footprint library from the project's own table,
    // loaded with the board (BoardLoader); a part whose library can't be used is "not checked"
    // (DrcViolation::uncheckedLibrary, DrcResult::librariesNotChecked), never counted as a finding.
    // If KiCad fails while setting up DRC, its IO_ERROR becomes core::EngineException (k_Internal). If it
    // fails part-way through, the result holds the counts so far plus `failure` (then items aren't named and
    // exclusions aren't looked up).
    [[nodiscard]] DrcResult RunFullDrc();

    // M5-T11: an item's place and description as kicad-cli's JSON report gives them for a finding's item
    // (RC_ITEM::GetJsonViolation: the item's GetPosition, and GetItemDescription in mm, full), for
    // scripts/drc-crosscheck.sh --items, which pairs findings that name items KiCad makes at each load by
    // them.
    struct ItemLook
    {
        std::int64_t xNm = 0;
        std::int64_t yNm = 0;
        std::string description;
    };
    // Nothing if `id` isn't an ID as KiCad writes it (8-4-4-4-12 hex digits: IsWellFormedId, so no new ID is
    // drawn) or no item of the board has it. Reads only.
    [[nodiscard]] std::optional<ItemLook> LookAtItem(const std::string& id) const;

    // M5-T13 (B630): the copper island of every track, arc and via, by item ID: KiCad's own connectivity
    // clusters (what its ratsnest joins on one net, through pads and pour fills too), numbered from 1 in the
    // order of the items' IDs, so the numbers are the same in every process. Two items with one number are
    // joined copper. For `hello --drc-items`: scripts/drc-crosscheck.sh --items pairs two `unconnected_items`
    // findings whose other ends are two tracks of one island (they name the same gap). Reads only; draws no
    // ID.
    [[nodiscard]] std::map<std::string, std::int64_t> CopperIslands() const;

private:
    BOARD* m_board; // never null (set from a reference)
};

// The one order of DRC findings (M5-T5): type, place, layer, every item (by ID first), message. Every field,
// so equal findings are the only ties and the order never depends on KiCad's threads. The API's report, the
// pictures' marks and `hello --drc-items` all use it.
[[nodiscard]] inline bool IsDrcOrderBefore(const BoardInspector::DrcViolation& a,
                                           const BoardInspector::DrcViolation& b)
{
    return std::tie(a.type, a.xNm, a.yNm, a.layer, a.items, a.message) <
           std::tie(b.type, b.xNm, b.yNm, b.layer, b.items, b.message);
}

} // namespace perfboard::kicad
