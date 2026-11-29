// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).
//
// Session::RunScopedDrc (M5-T7a): the scoped DRC of what the head's journal entry changed; and (M5-T8b) of
// parts named, RunDrc's items and region scope. Session::FinishEdit (M5-T9): an edit's check and the kept
// findings after it.

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::kernel {

namespace {

using Clock = std::chrono::steady_clock;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

ErrorInfo Unsupported(std::string message, std::string hint, std::vector<ItemRef> involved = {})
{
    return {std::string(error_code::k_unsupportedScope), std::move(message), std::move(involved),
            std::move(hint)};
}

// The hint for a track, a via or a net named in a scoped check (B262: they come with the router work, M7; the
// text clients read says "later", not our milestone names).
constexpr std::string_view k_tracksHint =
    "scoped checks of tracks and vias come later; name parts, or run a full DRC";

// A scope that names what a scoped check never takes (a group, a region by name, a zone, a drawing).
ErrorInfo NotAPart(std::string message, ItemRef ref)
{
    return {std::string(error_code::k_refKindNotAllowed),
            std::move(message),
            {std::move(ref)},
            "a scoped DRC checks parts: name the parts, give a region box, or run a full DRC"};
}

bool IsRoutingStep(const UndoStep& step)
{
    return std::holds_alternative<RoutingStep>(step);
}

// The items KiCad gave another net in the entry: an edit's own, or those an undo set back and KiCad's.
std::vector<kicad::NetChange> ReNetted(const JournalEntry& entry)
{
    std::vector<kicad::NetChange> changes;
    for (const UndoStep& step : entry.undo) {
        if (const auto* record = std::get_if<kicad::UndoRecord>(&step)) {
            changes.insert(changes.end(), record->netChanges.begin(), record->netChanges.end());
        }
    }
    return changes;
}

// The IDs of the parts one item of an items scope names, or why it names none.
std::variant<std::vector<std::string>, ErrorInfo> PartsOf(const ItemRef& ref, const model::Board& model,
                                                          const kicad::ScopedDrc& scopedDrc)
{
    const std::vector<std::string>& partIds = model.GetDesignConst().partIds;
    switch (ref.kind) {
    case ItemRef::Kind::k_Refdes: {
        std::vector<std::string> ids;
        for (const std::uint32_t part : model.FindPartsByRefdes(ref.value)) { // a shared refdes: every part
            ids.push_back(partIds[part]);
        }
        if (ids.empty()) {
            if (const std::optional<model::PartIndex> named = model.FindPartByName(ref.value)) {
                ids.push_back(partIds[named->value]);
            }
        }
        if (!ids.empty()) {
            return ids;
        }
        break;
    }
    case ItemRef::Kind::k_Uuid: {
        const kicad::ScopeItem item = scopedDrc.FindScopeItem(ref.value);
        switch (item.kind) {
        case kicad::ScopeItemKind::k_Part:
            return std::vector<std::string>{item.partId};
        case kicad::ScopeItemKind::k_TrackOrVia:
            return Unsupported("the item " + ref.value + " is a track or a via", std::string(k_tracksHint),
                               {ref});
        case kicad::ScopeItemKind::k_Other:
            return NotAPart("the item " + ref.value + " is not a part or an item of a part", ref);
        case kicad::ScopeItemKind::k_Unknown:
            break;
        }
        break;
    }
    case ItemRef::Kind::k_Net:
        return Unsupported("a scoped DRC of the net '" + ref.value + "'", std::string(k_tracksHint), {ref});
    case ItemRef::Kind::k_Group:
    case ItemRef::Kind::k_Region:
        return NotAPart("a scoped DRC names parts, not a group or a region by name", ref);
    }
    return ErrorInfo{std::string(error_code::k_unknownRef),
                     "no part or item of a part is named '" + ref.value + "'",
                     {ref},
                     "list the parts to find the right refdes or uuid"};
}

} // namespace

ScopedDrcAnswer Session::RunScopedDrc(const DrcScope& scope)
{
    CheckUsable();
    ScopedDrcAnswer answer;
    answer.revision = GetHeadRevision();
    std::vector<std::string> ids;
    if (scope.kind == DrcScope::Kind::k_Region) {
        ids = m_scopedDrc->FindPartsMeeting({.x = scope.region.min.x, .y = scope.region.min.y},
                                            {.x = scope.region.max.x, .y = scope.region.max.y});
        if (ids.empty()) {
            answer.error = ErrorInfo{std::string(error_code::k_emptyScope),
                                     "no part's box meets the region",
                                     {},
                                     "make the region larger, name parts, or run a full DRC"};
            return answer;
        }
    }
    for (const ItemRef& ref : scope.items) {
        auto parts = PartsOf(ref, m_model, *m_scopedDrc);
        if (auto* error = std::get_if<ErrorInfo>(&parts)) {
            answer.error = std::move(*error);
            return answer;
        }
        const auto& found = std::get<std::vector<std::string>>(parts);
        ids.insert(ids.end(), found.begin(), found.end());
    }
    std::ranges::sort(ids);
    ids.erase(std::ranges::unique(ids).begin(), ids.end());
    PB_PRECONDITION(!ids.empty(), "Session::RunScopedDrc: a scope names at least one part");
    if (ids.size() > k_maxScopeParts) {
        answer.error = ErrorInfo{std::string(error_code::k_scopeTooBig),
                                 std::to_string(ids.size()) + " parts in the scope, more than " +
                                     std::to_string(k_maxScopeParts),
                                 {},
                                 "name fewer parts, or run the full DRC"};
        return answer;
    }
    answer.check = m_scopedDrc->RunOnParts(ids);
    answer.scopePartIds = std::move(ids);
    return answer;
}

void Session::FinishEdit(const bool shouldCheck, PourAge pours, ApplyResult& result)
{
    PB_ASSERT_ALWAYS(m_pourAges.size() == result.newRevision,
                     "Session::FinishEdit: the pours' ages don't follow the journal");
    m_pourAges.push_back(pours);
    result.pours = pours;
    if (!shouldCheck) {
        m_findings.Forget(); // the edit changed findings nobody looked at
        return;
    }
    const Clock::time_point start = Clock::now();
    // Taken out while the check runs: if the check fails, the kept findings missed this edit and are known no
    // more. The edit itself is committed and journaled, so a failed check never fails the call.
    FindingSet kept = std::exchange(m_findings, FindingSet{});
    ScopedDrcAnswer answer;
    try {
        if (m_options.testFault) {
            m_options.testFault("edit_check");
        }
        answer = RunScopedDrc();
    } catch (const std::exception& error) { // Zone B: handled, the caller is told in the answer
        result.whyNotChecked = std::string("the check failed: ") + error.what() + "; run a full DRC";
        return;
    }
    if (answer.error) { // an undo over a route (B262): committed, not checked
        result.whyNotChecked = answer.error->message + "; " + answer.error->hint;
        return;
    }
    m_findings = std::move(kept);
    FindingScope scope;
    for (const kicad::PartBox& box : m_boxesBefore) {
        scope.partIds.insert(box.footprintId);
    }
    for (const kicad::NetChange& change : ReNetted(m_journal.GetEntriesConst().back())) {
        scope.itemIds.insert(change.itemId);
    }
    scope.itemIds.insert(answer.check.placeScope.begin(), answer.check.placeScope.end());
    scope.danglingIds.insert(answer.check.danglingScope.begin(), answer.check.danglingScope.end());
    scope.nets.insert(answer.check.touchedNets.begin(), answer.check.touchedNets.end());
    EditCheck check;
    check.findings = m_findings.Update(scope, answer.check);
    check.movedPartIds.assign(scope.partIds.begin(), scope.partIds.end());
    check.revision = result.newRevision;
    check.pours = pours;
    check.scoped = std::move(answer.check);
    check.checkMs = MsSince(start);
    result.check = std::move(check);
}

ScopedDrcAnswer Session::RunScopedDrc()
{
    CheckUsable();
    ScopedDrcAnswer answer;
    answer.revision = GetHeadRevision();
    const std::vector<JournalEntry>& entries = m_journal.GetEntriesConst();
    if (entries.empty()) {
        answer.error = Unsupported("revision 0 has no edit to check", "edit first, or run a full DRC");
        return answer;
    }
    const JournalEntry& head = entries.back();
    if (head.kind ==
        JournalEntry::Kind::k_Refill) { // M5-T10: no part moved; a scoped DRC never looks at pours
        answer.error = Unsupported("revision " + std::to_string(answer.revision) +
                                       " refilled the copper pours; a scoped DRC checks moved parts only and "
                                       "never looks at pours",
                                   "run a full DRC: it checks the pours too");
        return answer;
    }
    if (head.kind == JournalEntry::Kind::k_Route || std::ranges::any_of(head.undo, IsRoutingStep)) {
        // An undo back over a route or a refill (M5-T10) holds its routing step.
        answer.error = Unsupported("revision " + std::to_string(answer.revision) +
                                       " changed tracks or refilled the copper pours; a scoped DRC checks "
                                       "moved parts only",
                                   "scoped checks of tracks and vias come later; run a full DRC");
        return answer;
    }
    PB_ASSERT_ALWAYS(head.revision == answer.revision && m_boxesRevision == answer.revision,
                     "Session::RunScopedDrc: the boxes before the head's entry are not kept");
    answer.check = m_scopedDrc->Run({.movedParts = m_boxesBefore, .reNetted = ReNetted(head)});
    return answer;
}

} // namespace perfboard::kernel
