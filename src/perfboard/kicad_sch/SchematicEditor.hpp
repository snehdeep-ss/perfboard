// SchematicEditor: puts one transaction's drawing (schematic::DrawEdit, from schematic::DrawTransaction) into
// a loaded KiCad schematic in ONE SCH_COMMIT push, then proves it; a failed proof undoes the push (M8b-T6;
// the lead's drawing rule 8; ADR-0030 points 4, 6 and 9).
//
// The push: every edit becomes KiCad items of its kind (symbols from their texts, read by KiCad's own symbol
// parser; wires; global labels; the engine's power symbols and PWR_FLAGs; no-connect flags; sheet symbols
// with their own new pages), removals and label text changes find the KiCad item the edit names
// (SchematicItems.hpp), and a part whose fields differ from the intended design's gets them set. All of it is
// staged in one SCH_COMMIT and pushed once. The commit is made with a bare TOOL_MANAGER (no view, no frame,
// no tools: the coding standard's S-14, second exception); with no frame KiCad forces SKIP_UNDO
// (eeschema/sch_commit.cpp:217-218) and rebuilds connectivity on the SCHEMATIC itself
// (sch_commit.cpp:584-597; the M8b plan's K6).
//
// The proof: KiCad's netlist of the drawing (SchematicNetlist.hpp) read into a design, compared with the
// intended design by schematic::CompareNetlists, the intended side with its engine names made empty
// (schematic::MakeIntendedNetlist: a net with no name passes under any drawn name, Q99). Equal: the push
// stays. Not equal: the push is undone and the findings are returned.
//
// The undo is a second commit with the inverse edits, not SCH_COMMIT::Revert: KiCad's Revert undoes only
// entries staged as already done (CHT_DONE, sch_commit.cpp:718-800, the checks at 774 and 787), and Push
// clears the commit's entries at its end (sch_commit.cpp:636), while the proof needs the push's
// connectivity. So the first push is made without DELETE_REMOVED_ITEMS: with SKIP_UNDO KiCad then leaves
// removed items alive, and to us (sch_commit.cpp:437-438); the editor keeps them, and what every changed item
// was (a label's text, a part's fields). The second commit removes every added item (KiCad deletes it:
// SKIP_UNDO | DELETE_REMOVED_ITEMS), adds the removed ones back (the same objects, with their IDs) and sets
// each changed item back. The drawing's own checks (schematic::CheckLayout: no wire touches another) leave
// KiCad's connection clean-up in the push nothing to merge or remove, so the inverse is exact: the saved
// bytes are the bytes before (the tests check it).
//
// KiCad's clean-up is checked (M8b-T7, BACKLOG B533; K8's guard): every item ID on every page is counted
// before the push, and after it the pages must hold exactly those, less the removed items, plus the added
// ones. If KiCad's clean-up merged or deleted anything (a wire along another, a junction it found needless),
// the push can't be undone exactly (KiCad deleted those items), so Apply throws k_Internal naming what
// changed and, since M8b2-T6b, the nets of the wires it merged (from the layout), before any undo; the
// schematic is then not the design's, and the caller must rebuild it (SchematicSession replays its journal).
//
// M8b2-T6b (T2.10 rule 2): the needed-junction guard, after K8's and before the proof, after every push
// (since M8b2-T7, B885): KiCad's own list of needed junctions must be empty on every page the push touched.
// If it is not, nothing is joined yet in this process, but KiCad's editor, or an older or newer KiCad, would
// join the nets at that point (K6): the push is taken back as for a failed proof, and Apply returns the
// points with their nets (DRAWING_WOULD_JOIN). The order after a push: K8's guard, the needed-junction guard,
// the proof.
//
// The proof's name rule (T2.10 rule 3, Q97 a): a named net drawn with local labels passes under the one name
// KiCad gives it, "/sheet/NAME" (schematic::LocalLabelNetNames on the layout after the push).
//
// The readable drawing's items (M8b2-T6b): turned and mirrored symbols, local labels, junctions, titles, the
// fields placed where the layout's field items say, and sheet symbols moved on the root page.
//
// The same bytes every time (ADR-0030 point 9): KiCad's item-ID generator is seeded before each push with a
// seed from the count of pushes that stayed, so a refused transaction leaves no trace in later IDs, and a
// replay of the accepted transactions (M8b-T7) gives the same IDs.
//
// Needs a running SchematicProgram and the SchematicLoader of the schematic, which must outlive the editor.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/NetlistCompare.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class TOOL_MANAGER; // NOLINT(readability-identifier-naming): KiCad's class name

namespace perfboard::kicad_sch {

namespace push_detail {
struct StagedPush; // one push's items (SchematicPush.hpp)
} // namespace push_detail

// The seeds of KiCad's item-ID generator for pushes: k_editSeedBase + the number of pushes that stayed.
inline constexpr std::uint32_t k_editSeedBase = 1'000;

// Whether Apply proves the drawing. A replay of the journal (SchematicSession) skips the proof on each step
// and proves once at its end (ADR-0030 point 6, the M8b plan's T7 rule 4): the journal's facts are checked
// after every step instead.
enum class ProofMode : std::uint8_t {
    k_Prove, // prove, and undo the push if the proof fails
    k_Skip,  // no proof: the push stays (EditResult::isProven is true)
};

// What a push is checked with after it (T2.10 rule 2).
struct PushChecks
{
    ProofMode proof = ProofMode::k_Prove;
    // (M8b2-T7, B885: the needed-junction guard runs after every push, on every page it touches. It was off
    // for part 1's plain method, whose PWR_FLAG shared its power symbol's point; that method is replaced.)
};

// A point where KiCad lists a junction as needed after a push, with the nets there (sorted, each once).
struct WouldJoin
{
    std::string sheet; // empty: the root page
    schematic::PointNm atNm;
    std::vector<std::string> nets;
};

struct EditResult
{
    bool isProven = false; // the drawing's netlist equals the intended design's: the push stays
    // The proof's findings when it failed (the push was undone); empty when proven.
    schematic::NetlistDiff diff;
    // M8b2-T6b: the needed-junction guard's points when it refused (the push was undone, no proof ran).
    std::vector<WouldJoin> wouldJoin;
};

class SchematicEditor
{
public:
    explicit SchematicEditor(SchematicLoader& loader);
    ~SchematicEditor();

    SchematicEditor(const SchematicEditor&) = delete;
    SchematicEditor& operator=(const SchematicEditor&) = delete;
    SchematicEditor(SchematicEditor&&) = delete;
    SchematicEditor& operator=(SchematicEditor&&) = delete;

    // Puts `edits` into the schematic in one push and proves the drawing against `intended` (the design after
    // the transaction: a part's symbols get its fields from it); `layoutAfter` is the layout the edits make
    // (its field items place the fields; it names the nets of the guards' messages and the proof's local
    // labels). If the needed-junction guard or the proof fails, the push is undone and the
    // schematic is exactly as before; if either throws, the push is undone and the exception goes on. No
    // edit: nothing is pushed, only the proof runs. With ProofMode::k_Skip no proof runs and the push stays.
    // Throws core::EngineException: k_InvalidArgument for a symbol text KiCad can't read or a position that
    // is not a whole number of KiCad's units (nothing is pushed then); k_Internal if an edit names an item
    // KiCad's schematic does not have (the drawing and the schematic disagree: nothing is pushed), or if
    // KiCad's clean-up in the push merged or deleted an item (the push stays, and the schematic is no longer
    // the design's: see the top of this file).
    [[nodiscard]] EditResult Apply(const std::vector<schematic::DrawEdit>& edits,
                                   const schematic::Design& intended,
                                   const schematic::SchematicLayout& layoutAfter, PushChecks checks);

    // The proof alone: the schematic's netlist compared with `intended`'s, a net drawn with local labels in
    // `layout` under KiCad's sheet name for it (T2.10 rule 3).
    [[nodiscard]] schematic::NetlistDiff Prove(const schematic::Design& intended,
                                               const schematic::SchematicLayout& layout);

    // Whether any page of the schematic holds any item (a symbol, a wire, a junction, a label, a sheet, ...).
    [[nodiscard]] bool HasAnyItem() const;

    // FOR TESTS ONLY (M8b-T6's review): called at the start of every proof, so a test can make the proof
    // throw and see the push undone. It is in the worker binary but has no caller outside tests, and does
    // nothing while empty.
    void SetProofHookForTest(std::function<void()> hook) { m_proofHookForTest = std::move(hook); }

    // How many pushes stayed.
    [[nodiscard]] std::uint32_t GetPushCount() const noexcept { return m_pushCount; }

private:
    // The second commit: undoes a pushed `staged`.
    void Undo(push_detail::StagedPush& staged);

    SchematicLoader& m_loader;
    std::unique_ptr<TOOL_MANAGER> m_toolManager;
    std::uint32_t m_pushCount = 0;
    std::function<void()> m_proofHookForTest;
};

} // namespace perfboard::kicad_sch
