// ScopedDrcOracle: the truth a fast check is judged against (M5-T3; M5-T7, T8 and T11 build on it). Seeded
// edits through the Session (one op, or five parts in one Apply since M5-T7b), and what each one changed in a
// full DRC's findings. ScopedDrcJudge.hpp judges a scoped answer with it.
//
// No KiCad types here. A part is named by its refdes, so EditMaker only moves parts whose refdes is unique on
// the board.

#pragma once

#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::oracle {

using Finding = kicad::BoardInspector::DrcViolation;

enum class EditKind : std::uint8_t {
    k_Nudge,     // up to 2 mm in each direction
    k_Jump,      // onto another part's place
    k_Turn,      // 45 or 90 degrees
    k_Flip,      // to the other side
    k_Undo,      // the last edit taken back
    k_FiveParts, // five different parts in one Apply, each a nudge, jump, turn or flip (M5-T7b)
    k_Hostile,   // M5-T11: aimed where findings change (HostileEdits.hpp); Edit::label names how
    k_Recorded,  // M5-T11: an edit an AI made in a saved run, as it made it; Edit::label is its line
};

[[nodiscard]] std::string_view EditKindName(EditKind kind) noexcept;

struct EditedPart
{
    std::string footprintId;
    std::string refdes;
};

struct Edit
{
    EditKind kind = EditKind::k_Nudge;
    std::vector<EditedPart> parts;   // the parts it moves, in op order; for k_Undo those of the edit undone
    kernel::Transaction transaction; // empty for k_Undo
    std::uint64_t undoTo = 0;        // k_Undo only: the revision to go back to
    std::string label; // k_Hostile: how it is hostile ("onto_part"); k_Recorded: its run and line
};

// The refdes of the parts an edit moves.
[[nodiscard]] std::set<std::string> RefdesOf(const Edit& edit);

// The edit as one line for a report: its kind, its label if it has one, then its parts' refdes ("nudge R1",
// "hostile:onto_part R1").
[[nodiscard]] std::string Describe(const Edit& edit);

// The parts an edit may move: not locked, and with a refdes nothing else on the board has. Throws
// core::EngineException if there is none.
[[nodiscard]] std::vector<kicad::FootprintInfo> MovableParts(const kernel::Session& session);

// The same seed on the same board gives the same edits. Uses its own arithmetic on the generator's output,
// because the standard's distributions can differ between libraries.
class EditMaker
{
public:
    explicit EditMaker(std::uint64_t seed) : m_generator(seed) {}

    // The next one-op edit for the board as it is now (one time in ten, the last edit undone). Throws
    // core::EngineException if no part can be moved.
    [[nodiscard]] Edit Next(const kernel::Session& session);

    // A k_FiveParts edit for the board as it is now: five different parts, each moved as Next moves one,
    // all in one transaction (never an undo; the next Next may undo it). Throws core::EngineException if the
    // board has fewer than five parts an edit can move.
    [[nodiscard]] Edit NextFiveParts(const kernel::Session& session);

    // A one-op edit of the part with this ID, moved as Next moves one (never an undo): a planted edit, e.g.
    // of a part that carries a board edge (M5-T7b). Nothing if no edit may move that part (locked, or its
    // refdes not unique).
    [[nodiscard]] std::optional<Edit> NextOn(const kernel::Session& session, const std::string& footprintId);

    // M5-T11: an edit made elsewhere (a hostile one, HostileEdits.hpp), remembered as this maker's last
    // edit, so UndoLast and Next's undos can take it back. Call it just before the edit is applied.
    [[nodiscard]] Edit Remember(const kernel::Session& session, Edit edit);

    // The last edit that wasn't an undo, taken back; afterwards Next undoes nothing until the next edit.
    // Precondition: there is such an edit, not yet undone (CanUndo).
    [[nodiscard]] Edit UndoLast();
    [[nodiscard]] bool CanUndo() const noexcept { return m_canUndo; }
    // Nothing to undo until the next edit: an entry this maker didn't make (M5-T10: a refill) came after the
    // last edit, and an undo of the edit would go back over it.
    void ForgetLast() noexcept { m_canUndo = false; }

private:
    [[nodiscard]] std::int64_t Between(std::int64_t low, std::int64_t high);
    // One op on `part` by `roll` (10 to 99: Next's split of nudge, jump, turn and flip); its kind into
    // `kind`.
    [[nodiscard]] kernel::OpKind MakeOp(std::int64_t roll, const kicad::FootprintInfo& part,
                                        const std::vector<kicad::FootprintInfo>& movable, EditKind& kind);
    void Note(const Edit& edit, const kernel::Session& session);

    std::mt19937_64 m_generator;
    Edit m_last;                  // the last edit that wasn't an undo
    std::uint64_t m_lastFrom = 0; // the revision before it
    bool m_canUndo = false;
};

// M5-T11: whether the session would commit `transaction` now (kernel::PlanTransaction on the model: no
// KiCad call, no journal entry, no ID drawn): no transaction error, every op accepted, a change to make.
[[nodiscard]] bool IsAccepted(const kernel::Session& session, const kernel::Transaction& transaction);

// Applies the edit. Throws core::EngineException if the Session refused it: every edit here must work. With
// `shouldCheck` (M5-T9), the Apply or Undo asks for scoped_drc: the result carries the edit's check.
kernel::ApplyResult ApplyEdit(kernel::Session& session, const Edit& edit, bool shouldCheck = false);

// The items KiCad gave another net by itself in the last journal entry (moving a pad can re-net a track it
// left): they haven't moved, but findings about them can change.
[[nodiscard]] std::vector<kicad::NetChange> ReNettedByLastEdit(const kernel::Session& session);

enum class ChangeKind : std::uint8_t {
    k_Appeared,
    k_Resolved,
    k_Changed, // the same items, type and layer, but another message or place
};

struct FindingChange
{
    ChangeKind how = ChangeKind::k_Appeared;
    Finding finding;         // for k_Changed, as it is after the edit
    bool isSameText = false; // for k_Changed: only its place moved
};

[[nodiscard]] bool InvolvesPart(const Finding& finding, std::string_view refdes) noexcept;

// What an edit touched: the fast check's promise is about these.
struct EditScope
{
    std::set<std::string> parts;    // the refdes of the parts it moved
    std::set<std::string> reNetted; // items KiCad gave another net (ReNettedByLastEdit): they count as moved
    std::set<std::string> dangling; // tracks and vias whose dangling ends the check looked at
    // M5-T8a: the items the check judged again because the edit moved a place part (a keepout, or a courtyard
    // or zone a rule finds by place), by ID (ScopedDrcResult::placeScope): any finding that names one is
    // about the edit, though it didn't move.
    std::set<std::string> place;
};

// Whether a finding is about the edit: it names a moved part, a re-netted item or an item of the place view,
// or it is a dangling end in scope. Any type, `unconnected_items` too.
[[nodiscard]] bool IsAboutEdit(const Finding& finding, const EditScope& scope);

// The findings a fast check must match: those IsAboutEdit keeps. Left out: types in `leftOut` (at KiCad's
// cut-off, so the list is incomplete, or "full DRC only"), and `unconnected_items`, whose pairs differ from
// run to run, so CountPerNet compares it instead.
[[nodiscard]] std::vector<Finding> AboutEdit(const std::vector<Finding>& findings, const EditScope& scope,
                                             const std::set<std::string>& leftOut);

// How many findings of `type` each net has, for the nets `netOf` names; the net of a finding is its first
// item's (in ID order). An empty name is left out.
[[nodiscard]] std::map<std::string, std::int64_t>
CountPerNet(const std::vector<Finding>& findings, std::string_view type,
            const std::function<std::string(const std::string& itemId)>& netOf);

// What is different between two full DRCs. Findings are matched by type, items and layer, so one that only
// got closer counts as changed. Sorted, so two runs give the same list.
[[nodiscard]] std::vector<FindingChange> DiffFindings(const std::vector<Finding>& before,
                                                      const std::vector<Finding>& after);

} // namespace perfboard::oracle
