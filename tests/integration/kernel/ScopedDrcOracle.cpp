// License: GPL-3.0-or-later (links KiCad).

#include "ScopedDrcOracle.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/Journal.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardEditor.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::oracle {

namespace {

constexpr std::int64_t k_nudgeNm = 2 * core::k_nmPerMm;
constexpr std::int64_t k_jumpOffsetNm = core::k_nmPerMm / 2;
constexpr std::size_t k_fiveParts = 5;
// Next's roll, 0 to 99: below 10 an undo (when there is one), below 60 a nudge, below 75 a jump, below 90 a
// turn, else a flip.
constexpr std::int64_t k_undoBelow = 10;
constexpr std::int64_t k_nudgeBelow = 60;
constexpr std::int64_t k_jumpBelow = 75;
constexpr std::int64_t k_turnBelow = 90;
constexpr std::int64_t k_lastRoll = 99;

using FindingKey = std::tuple<std::string, std::vector<std::string>, int>;

// What a finding is about: its type, every item's ID (M5-T5: a solder mask bridge has three) and its layer.
// Not the items' nets: an item KiCad gives another net is still the same finding.
FindingKey KeyOf(const Finding& finding)
{
    std::vector<std::string> ids;
    ids.reserve(finding.items.size());
    for (const kicad::BoardInspector::ViolationItem& item : finding.items) {
        ids.push_back(item.id);
    }
    return {finding.type, std::move(ids), finding.layer};
}

// Findings can share a key (a pair can fail twice), so each key keeps a list, sorted so the pairing is
// stable.
std::map<FindingKey, std::vector<const Finding*>> ByKey(const std::vector<Finding>& findings)
{
    const auto isBefore = [](const Finding* left, const Finding* right) {
        return std::tie(left->message, left->xNm, left->yNm) <
               std::tie(right->message, right->xNm, right->yNm);
    };
    std::map<FindingKey, std::vector<const Finding*>> grouped;
    for (const Finding& finding : findings) {
        grouped[KeyOf(finding)].push_back(&finding);
    }
    for (auto& [key, group] : grouped) {
        std::ranges::sort(group, isBefore);
    }
    return grouped;
}

bool IsSamePlaceAndText(const Finding& left, const Finding& right)
{
    return left.message == right.message && left.xNm == right.xNm && left.yNm == right.yNm;
}

// The findings of one key before (`was`) and after (`now`), paired: first each exact match (same place and
// text), then what is left in (message, place) order, so before [A, B] and after [B] give "A resolved", not
// "A changed into B". For each of `now`, the index of its pair in `was`, or nothing. M5-T9: the judge pairs
// as FindingSet does, but by its own code.
std::vector<std::optional<std::size_t>> PairGroup(const std::vector<const Finding*>& was,
                                                  const std::vector<const Finding*>& now)
{
    std::vector<std::optional<std::size_t>> pairs(now.size());
    std::vector<bool> isTaken(was.size(), false);
    for (std::size_t i = 0; i < now.size(); ++i) {
        for (std::size_t j = 0; j < was.size(); ++j) {
            if (!isTaken[j] && IsSamePlaceAndText(*was[j], *now[i])) {
                pairs[i] = j;
                isTaken[j] = true;
                break;
            }
        }
    }
    std::size_t next = 0;
    for (std::size_t i = 0; i < now.size(); ++i) {
        while (!pairs[i] && next < was.size()) {
            if (!isTaken[next]) {
                pairs[i] = next;
                isTaken[next] = true;
            }
            ++next;
        }
    }
    return pairs;
}

kernel::ItemRef RefTo(const kicad::FootprintInfo& part)
{
    return {.kind = kernel::ItemRef::Kind::k_Uuid, .value = part.id};
}

kernel::Transaction Intent(const EditKind kind)
{
    kernel::Transaction transaction;
    transaction.intent = std::string("oracle: ") + std::string(EditKindName(kind));
    return transaction;
}

void AddOp(kernel::Transaction& transaction, std::string opId, kernel::OpKind op)
{
    transaction.ops.push_back(
        {.opId = std::move(opId), .rationale = {}, .sources = {}, .kind = std::move(op)});
}

EditedPart PartOf(const kicad::FootprintInfo& part)
{
    return {.footprintId = part.id, .refdes = part.refdes};
}

kernel::PlaceAt PlaceOp(const kicad::FootprintInfo& part, const kicad::PointNm position)
{
    kernel::PlaceAt place;
    place.item = RefTo(part);
    place.position = position;
    place.rotation = part.placement.angle;
    return place;
}

} // namespace

std::vector<kicad::FootprintInfo> MovableParts(const kernel::Session& session)
{
    const std::vector<kicad::FootprintInfo> all = session.ListFootprints();
    std::unordered_map<std::string, int> uses;
    for (const kicad::FootprintInfo& part : all) {
        ++uses[part.refdes];
    }
    std::vector<kicad::FootprintInfo> movable;
    for (const kicad::FootprintInfo& part : all) {
        if (!part.placement.isLocked && !part.refdes.empty() && uses[part.refdes] == 1) {
            movable.push_back(part);
        }
    }
    if (movable.empty()) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "the board has no part an edit can move");
    }
    return movable;
}

std::string_view EditKindName(const EditKind kind) noexcept
{
    switch (kind) {
    case EditKind::k_Nudge:
        return "nudge";
    case EditKind::k_Jump:
        return "jump";
    case EditKind::k_Turn:
        return "turn";
    case EditKind::k_Flip:
        return "flip";
    case EditKind::k_Undo:
        return "undo";
    case EditKind::k_FiveParts:
        return "five_parts";
    case EditKind::k_Hostile:
        return "hostile";
    case EditKind::k_Recorded:
        return "recorded";
    }
    return "?";
}

std::set<std::string> RefdesOf(const Edit& edit)
{
    std::set<std::string> refdes;
    for (const EditedPart& part : edit.parts) {
        refdes.insert(part.refdes);
    }
    return refdes;
}

std::string Describe(const Edit& edit)
{
    std::string line(EditKindName(edit.kind));
    if (!edit.label.empty()) {
        line += ":" + edit.label;
    }
    for (const EditedPart& part : edit.parts) {
        line += " " + part.refdes;
    }
    return line;
}

std::int64_t EditMaker::Between(const std::int64_t low, const std::int64_t high)
{
    const auto span = static_cast<std::uint64_t>(high - low + 1);
    return low + static_cast<std::int64_t>(m_generator() % span);
}

kernel::OpKind EditMaker::MakeOp(const std::int64_t roll, const kicad::FootprintInfo& part,
                                 const std::vector<kicad::FootprintInfo>& movable, EditKind& kind)
{
    const kicad::PointNm anchor = part.placement.anchor;
    if (roll < k_nudgeBelow) {
        kind = EditKind::k_Nudge;
        return PlaceOp(part, {.x = anchor.x + core::Nm{Between(-k_nudgeNm, k_nudgeNm)},
                              .y = anchor.y + core::Nm{Between(-k_nudgeNm, k_nudgeNm)}});
    }
    if (roll < k_jumpBelow) {
        const kicad::FootprintInfo& target =
            movable[static_cast<std::size_t>(Between(0, static_cast<std::int64_t>(movable.size()) - 1))];
        kind = EditKind::k_Jump;
        return PlaceOp(part,
                       {.x = target.placement.anchor.x + core::Nm{Between(-k_jumpOffsetNm, k_jumpOffsetNm)},
                        .y = target.placement.anchor.y + core::Nm{Between(-k_jumpOffsetNm, k_jumpOffsetNm)}});
    }
    if (roll < k_turnBelow) {
        constexpr std::int32_t k_ddeg45 = 450;
        kind = EditKind::k_Turn;
        return kernel::Rotate{.item = RefTo(part),
                              .rotation = core::Ddeg{static_cast<std::int32_t>(Between(1, 2)) * k_ddeg45}};
    }
    kind = EditKind::k_Flip;
    return kernel::Flip{.item = RefTo(part)};
}

void EditMaker::Note(const Edit& edit, const kernel::Session& session)
{
    m_last = edit;
    m_lastFrom = session.GetHeadRevision();
    m_canUndo = true;
}

Edit EditMaker::Remember(const kernel::Session& session, Edit edit)
{
    Note(edit, session);
    return edit;
}

Edit EditMaker::UndoLast()
{
    PB_ASSERT_ALWAYS(m_canUndo, "EditMaker::UndoLast: no edit to undo");
    m_canUndo = false;
    Edit undo = m_last;
    undo.kind = EditKind::k_Undo;
    undo.transaction = {};
    undo.undoTo = m_lastFrom;
    return undo;
}

Edit EditMaker::Next(const kernel::Session& session)
{
    const std::int64_t roll = Between(0, k_lastRoll);
    if (m_canUndo && roll < k_undoBelow) {
        return UndoLast();
    }

    const std::vector<kicad::FootprintInfo> movable = MovableParts(session);
    const kicad::FootprintInfo& part =
        movable[static_cast<std::size_t>(Between(0, static_cast<std::int64_t>(movable.size()) - 1))];
    Edit edit;
    edit.parts.push_back(PartOf(part));
    kernel::OpKind op = MakeOp(roll, part, movable, edit.kind);
    edit.transaction = Intent(edit.kind);
    AddOp(edit.transaction, "edit", std::move(op));
    Note(edit, session);
    return edit;
}

std::optional<Edit> EditMaker::NextOn(const kernel::Session& session, const std::string& footprintId)
{
    const std::vector<kicad::FootprintInfo> movable = MovableParts(session);
    const auto part = std::ranges::find(movable, footprintId, &kicad::FootprintInfo::id);
    if (part == movable.end()) {
        return std::nullopt;
    }
    Edit edit;
    edit.parts.push_back(PartOf(*part));
    kernel::OpKind op = MakeOp(Between(k_undoBelow, k_lastRoll), *part, movable, edit.kind);
    edit.transaction = Intent(edit.kind);
    AddOp(edit.transaction, "edit", std::move(op));
    Note(edit, session);
    return edit;
}

Edit EditMaker::NextFiveParts(const kernel::Session& session)
{
    const std::vector<kicad::FootprintInfo> movable = MovableParts(session);
    if (movable.size() < k_fiveParts) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "the board has fewer than five parts an edit can move");
    }
    Edit edit;
    edit.kind = EditKind::k_FiveParts;
    edit.transaction = Intent(edit.kind);
    std::set<std::size_t> taken;
    while (edit.parts.size() < k_fiveParts) {
        const auto index =
            static_cast<std::size_t>(Between(0, static_cast<std::int64_t>(movable.size()) - 1));
        if (!taken.insert(index).second) {
            continue; // five different parts; the draw only repeats while fewer than five are taken
        }
        const kicad::FootprintInfo& part = movable[index];
        EditKind opKind = EditKind::k_Nudge;
        kernel::OpKind op = MakeOp(Between(k_undoBelow, k_lastRoll), part, movable, opKind);
        AddOp(edit.transaction, std::format("edit{}", edit.parts.size() + 1), std::move(op));
        edit.parts.push_back(PartOf(part));
    }
    Note(edit, session);
    return edit;
}

bool IsAccepted(const kernel::Session& session, const kernel::Transaction& transaction)
{
    const kernel::Plan plan =
        kernel::PlanTransaction(transaction, session.GetModelConst(), session.GetHeadRevision());
    return !plan.transactionError && !plan.changes.empty() &&
           std::ranges::all_of(plan.results, [](const kernel::OpResult& result) {
               return result.status == kernel::OpResult::Status::k_Ok;
           });
}

kernel::ApplyResult ApplyEdit(kernel::Session& session, const Edit& edit, const bool shouldCheck)
{
    kernel::CheckPolicy checks;
    checks.scopedDrc = shouldCheck;
    kernel::ApplyResult applied;
    if (edit.kind == EditKind::k_Undo) {
        applied = session.Undo(edit.undoTo, "oracle: undo", checks);
    } else {
        kernel::Transaction transaction = edit.transaction;
        transaction.checks = checks;
        applied = session.Apply(transaction);
    }
    if (!applied.isCommitted) {
        const std::string why =
            applied.transactionError ? applied.transactionError->message : "an op was refused";
        throw core::EngineException(core::ErrorCode::k_Internal, "oracle: " + Describe(edit) + ": " + why);
    }
    return applied;
}

std::vector<kicad::NetChange> ReNettedByLastEdit(const kernel::Session& session)
{
    std::vector<kicad::NetChange> changes;
    const std::vector<kernel::JournalEntry>& entries = session.GetJournalConst().GetEntriesConst();
    if (entries.empty()) {
        return changes;
    }
    for (const kernel::UndoStep& step : entries.back().undo) {
        if (const auto* record = std::get_if<kicad::UndoRecord>(&step)) {
            changes.insert(changes.end(), record->netChanges.begin(), record->netChanges.end());
        }
    }
    return changes;
}

bool InvolvesPart(const Finding& finding, const std::string_view refdes) noexcept
{
    return std::ranges::any_of(finding.items, [refdes](const auto& item) { return item.refdes == refdes; });
}

namespace {

bool NamesAnyOf(const Finding& finding, const std::set<std::string>& ids)
{
    return std::ranges::any_of(finding.items, [&ids](const auto& item) { return ids.contains(item.id); });
}

} // namespace

bool IsAboutEdit(const Finding& finding, const EditScope& scope)
{
    const bool isDangling = finding.type == "track_dangling" || finding.type == "via_dangling";
    return std::ranges::any_of(
               scope.parts,
               [&finding](const std::string& refdes) { return InvolvesPart(finding, refdes); }) ||
           NamesAnyOf(finding, scope.reNetted) || NamesAnyOf(finding, scope.place) ||
           (isDangling && NamesAnyOf(finding, scope.dangling));
}

std::vector<Finding> AboutEdit(const std::vector<Finding>& findings, const EditScope& scope,
                               const std::set<std::string>& leftOut)
{
    std::vector<Finding> kept;
    for (const Finding& finding : findings) {
        if (leftOut.contains(finding.type) || finding.type == "unconnected_items") {
            continue;
        }
        if (IsAboutEdit(finding, scope)) {
            kept.push_back(finding);
        }
    }
    return kept;
}

std::map<std::string, std::int64_t>
CountPerNet(const std::vector<Finding>& findings, const std::string_view type,
            const std::function<std::string(const std::string& itemId)>& netOf)
{
    std::map<std::string, std::int64_t> perNet;
    for (const Finding& finding : findings) {
        if (finding.type == type) {
            const std::string net = finding.items.empty() ? std::string() : netOf(finding.items.front().id);
            if (!net.empty()) {
                ++perNet[net];
            }
        }
    }
    return perNet;
}

std::vector<FindingChange> DiffFindings(const std::vector<Finding>& before, const std::vector<Finding>& after)
{
    const std::map<FindingKey, std::vector<const Finding*>> old = ByKey(before);
    const std::map<FindingKey, std::vector<const Finding*>> now = ByKey(after);
    std::vector<FindingChange> changes;
    const std::vector<const Finding*> none;
    const auto groupOf = [&none](const auto& groups,
                                 const FindingKey& key) -> const std::vector<const Finding*>& {
        const auto found = groups.find(key);
        return found == groups.end() ? none : found->second;
    };
    for (const auto& [key, group] : now) {
        const std::vector<const Finding*>& was = groupOf(old, key);
        const std::vector<std::optional<std::size_t>> pairs = PairGroup(was, group);
        for (std::size_t i = 0; i < group.size(); ++i) {
            const std::size_t pair = pairs[i].value_or(was.size()); // was.size(): none, it appeared
            if (pair == was.size()) {
                changes.push_back({.how = ChangeKind::k_Appeared, .finding = *group[i], .isSameText = false});
            } else if (!IsSamePlaceAndText(*group[i], *was[pair])) {
                changes.push_back({.how = ChangeKind::k_Changed,
                                   .finding = *group[i],
                                   .isSameText = group[i]->message == was[pair]->message});
            }
        }
    }
    for (const auto& [key, group] : old) {
        std::vector<bool> isPaired(group.size(), false);
        for (const std::optional<std::size_t>& pair : PairGroup(group, groupOf(now, key))) {
            if (pair) {
                isPaired[*pair] = true;
            }
        }
        for (std::size_t i = 0; i < group.size(); ++i) {
            if (!isPaired[i]) {
                changes.push_back({.how = ChangeKind::k_Resolved, .finding = *group[i], .isSameText = false});
            }
        }
    }
    return changes;
}

} // namespace perfboard::oracle
