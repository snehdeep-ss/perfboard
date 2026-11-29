#include "perfboard/kernel/TransactionPlanner.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <variant>

namespace perfboard::kernel {

namespace {

namespace code = error_code;

template <typename... TLambdas> struct Overloaded : TLambdas...
{
    using TLambdas::operator()...;
};

// The op ID as results report it.
std::string ResultId(const Op& op)
{
    return Shorten(op.opId, k_maxOpIdBytes);
}

ErrorInfo MakeError(const std::string_view errorCode, std::string message, std::string hint,
                    std::vector<ItemRef> involved = {})
{
    return {std::string(errorCode), std::move(message), std::move(involved), std::move(hint)};
}

std::string Describe(const ItemRef& ref)
{
    const std::string value = Shorten(ref.value, k_maxNameBytes);
    switch (ref.kind) {
    case ItemRef::Kind::k_Uuid:
        return "uuid '" + value + "'";
    case ItemRef::Kind::k_Refdes:
        return "refdes '" + value + "'";
    case ItemRef::Kind::k_Net:
        return "net '" + value + "'";
    case ItemRef::Kind::k_Group:
        return "group '" + value + "'";
    case ItemRef::Kind::k_Region:
        return "region '" + value + "'";
    }
    return "item '" + value + "'";
}

std::optional<ErrorInfo> CheckTransaction(const Transaction& transaction, const std::uint64_t headRevision)
{
    if (auto error = CheckBranchAndRevision(transaction.branchId, transaction.expectRevision, headRevision)) {
        return error;
    }
    const CheckPolicy& checks = transaction.checks;
    if (transaction.ops.empty() && !checks.refillZones) { // M5-T10: a refill alone needs no op
        return MakeError(code::k_noOps, "the transaction has no ops",
                         "add at least one op, or set checks.refill_zones for a refill alone");
    }
    if (transaction.ops.size() > k_maxOps) {
        return MakeError(code::k_tooManyOps,
                         std::to_string(transaction.ops.size()) + " ops; the limit is " +
                             std::to_string(k_maxOps),
                         "split the work into several transactions");
    }
    if (checks.refillZones && transaction.isDryRun) { // M5-T10: a refill is its own journal entry
        return MakeError(code::k_unsupportedCheck,
                         "refill_zones refills and journals; a dry run keeps nothing",
                         "turn dry_run off, or refill in a transaction of its own");
    }
    if (checks.renderThumbnail) {
        return MakeError(code::k_unsupportedCheck, "render_thumbnail is not available yet",
                         "turn it off and call Render; thumbnails come in M9");
    }
    if (checks.scopedDrc && transaction.isDryRun) { // M5-T9: a check looks at a committed edit
        return MakeError(code::k_unsupportedCheck, "scoped_drc checks a committed edit, not a dry run",
                         "make the edit and undo it if you don't keep it, or turn scoped_drc off");
    }
    if (transaction.intent.size() > k_maxTextBytes) {
        return MakeError(code::k_textTooLong,
                         "intent is longer than " + std::to_string(k_maxTextBytes) + " bytes",
                         "shorten the intent");
    }
    return std::nullopt;
}

bool IsSourceTooLong(const Source& source)
{
    return source.kind.size() > k_maxSourceFieldBytes || source.title.size() > k_maxSourceFieldBytes ||
           source.locator.size() > k_maxSourceFieldBytes || source.quote.size() > k_maxSourceFieldBytes;
}

// Op ID and text checks. `seenIds` collects the IDs of the ops checked so far.
std::optional<ErrorInfo> CheckOpText(const Op& op, std::set<std::string>& seenIds)
{
    if (op.opId.empty()) {
        return MakeError(code::k_emptyOpId, "the op has no op_id", "give every op a unique op_id");
    }
    if (op.opId.size() > k_maxOpIdBytes) {
        return MakeError(code::k_textTooLong,
                         "op_id is longer than " + std::to_string(k_maxOpIdBytes) + " bytes",
                         "use a shorter op_id");
    }
    if (!seenIds.insert(op.opId).second) {
        return MakeError(code::k_duplicateOpId, "op_id '" + op.opId + "' is used twice",
                         "give every op a unique op_id");
    }
    if (op.rationale.size() > k_maxTextBytes || op.sources.size() > k_maxSources ||
        std::ranges::any_of(op.sources, IsSourceTooLong)) {
        return MakeError(code::k_textTooLong,
                         "rationale over " + std::to_string(k_maxTextBytes) + " bytes, more than " +
                             std::to_string(k_maxSources) + " sources, or a source field over " +
                             std::to_string(k_maxSourceFieldBytes) + " bytes",
                         "shorten the rationale or the sources");
    }
    return std::nullopt;
}

ErrorInfo UnsupportedError(const UnsupportedOp& op)
{
    return MakeError(code::k_unsupportedOp,
                     "op kind '" + Shorten(op.kind, k_maxNameBytes) + "' is not available yet",
                     "M2 supports place_at, rotate, flip and lock");
}

// What a placement op acts on, or why the op can't be planned at all.
std::variant<const ItemRef*, ErrorInfo> TargetOf(const OpKind& kind)
{
    using Target = std::variant<const ItemRef*, ErrorInfo>;
    return std::visit(Overloaded{[](const UnsupportedOp& op) -> Target { return UnsupportedError(op); },
                                 [](const auto& op) -> Target { return &op.item; }},
                      kind);
}

// What the planner knows about a footprint after the valid ops so far.
struct FootprintState
{
    kicad::PointNm anchor;
    bool isOnBottom = false;
    bool isLocked = false;
    core::Nm reach;
    bool isLockedByGroup = false; // never changes: no op edits groups
};

std::optional<ErrorInfo> CheckRotation(const core::Ddeg rotation, const ItemRef& ref)
{
    if (rotation.GetValue() < -k_maxRotationDdeg || rotation.GetValue() > k_maxRotationDdeg) {
        return MakeError(code::k_rotationOutOfRange,
                         "rotation " + std::to_string(rotation.GetValue()) +
                             " is outside -3600..3600 (tenths of a degree)",
                         "use an angle between -360.0 and 360.0 degrees", {ref});
    }
    return std::nullopt;
}

// The same rule as BoardEditor's, written so no sum can overflow.
std::optional<ErrorInfo> CheckReach(const FootprintState& state, const kicad::PointNm& anchor,
                                    const ItemRef& ref)
{
    const std::int64_t limit = kicad::BoardEditor::k_maxReachNm.GetValue() - state.reach.GetValue();
    const auto isInside = [limit](const core::Nm value) {
        return limit >= 0 && value.GetValue() >= -limit && value.GetValue() <= limit;
    };
    if (!isInside(anchor.x) || !isInside(anchor.y)) {
        return MakeError(code::k_outOfRange,
                         "the footprint would reach more than " +
                             std::to_string(kicad::BoardEditor::k_maxReachNm.GetValue() / core::k_nmPerMm) +
                             " mm from the board origin",
                         "place it closer to the board", {ref});
    }
    return std::nullopt;
}

// A locked part may only be (un)locked; a part of a locked group can't be unlocked alone either.
std::optional<ErrorInfo> CheckLocks(const OpKind& kind, const ItemRef& ref, const FootprintState& state)
{
    const Lock* lock = std::get_if<Lock>(&kind);
    if (state.isLocked && lock == nullptr) {
        return MakeError(
            code::k_locked, "the footprint with " + Describe(ref) + " is locked",
            state.isLockedByGroup
                ? "it is in a locked group: unlock the group in KiCad, or leave it where it is"
                : "unlock it first: a Lock op with locked = false, earlier in the same transaction",
            {ref});
    }
    if (lock != nullptr && !lock->isLocked && state.isLockedByGroup) {
        return MakeError(code::k_lockedByGroup,
                         "the footprint with " + Describe(ref) + " is in a locked group",
                         "unlock the group in KiCad, or leave this footprint where it is", {ref});
    }
    return std::nullopt;
}

// Checks one placement op against `state` and turns it into a change; updates `state` when valid.
std::variant<kicad::PlacementChange, ErrorInfo>
PlanPlacement(const OpKind& kind, const ItemRef& ref, const std::string& footprintId, FootprintState& state)
{
    using Planned = std::variant<kicad::PlacementChange, ErrorInfo>;
    // BoardEditor checks the reach of every change, so the planner does too: a part already out of range
    // (KiCad files allow up to ±2,147 mm) can't even be locked. PlaceAt checks its new anchor below.
    if (!std::holds_alternative<PlaceAt>(kind)) {
        if (auto error = CheckReach(state, state.anchor, ref)) {
            return *std::move(error);
        }
    }
    if (auto error = CheckLocks(kind, ref, state)) {
        return *std::move(error);
    }
    kicad::PlacementChange change{footprintId, {}, {}, {}, {}, {}};
    // Every op kind must be handled here: a new kind in OpKind is a compile error until it is.
    return std::visit(Overloaded{[&](const PlaceAt& place) -> Planned {
                                     if (auto error = CheckRotation(place.rotation, ref)) {
                                         return *std::move(error);
                                     }
                                     if (auto error = CheckReach(state, place.position, ref)) {
                                         return *std::move(error);
                                     }
                                     change.anchor = place.position;
                                     change.angle = place.rotation;
                                     if (place.side != Side::k_Unspecified) {
                                         change.isOnBottom = (place.side == Side::k_Bottom);
                                         state.isOnBottom = *change.isOnBottom;
                                     }
                                     state.anchor = place.position;
                                     return change;
                                 },
                                 [&](const Rotate& rotate) -> Planned {
                                     if (auto error = CheckRotation(rotate.rotation, ref)) {
                                         return *std::move(error);
                                     }
                                     change.rotateBy = rotate.rotation;
                                     return change;
                                 },
                                 [&](const Flip&) -> Planned {
                                     state.isOnBottom = !state.isOnBottom;
                                     change.isOnBottom = state.isOnBottom;
                                     return change;
                                 },
                                 [&](const Lock& lock) -> Planned {
                                     change.isLocked = lock.isLocked;
                                     state.isLocked = lock.isLocked;
                                     return change;
                                 },
                                 [](const UnsupportedOp& op) -> Planned { return UnsupportedError(op); }},
                      kind);
}

// Checks one op; returns the change, or the reason it is rejected.
std::variant<kicad::PlacementChange, ErrorInfo> PlanOp(const Op& op, const model::Board& board,
                                                       std::set<std::string>& seenIds,
                                                       std::map<std::string, FootprintState>& states)
{
    if (auto error = CheckOpText(op, seenIds)) {
        return *std::move(error);
    }
    auto target = TargetOf(op.kind);
    if (auto* error = std::get_if<ErrorInfo>(&target)) {
        return std::move(*error);
    }
    const ItemRef* ref = std::get<const ItemRef*>(target);
    auto resolved = ResolvePart(*ref, board);
    if (auto* error = std::get_if<ErrorInfo>(&resolved)) {
        return std::move(*error);
    }
    const model::PartIndex part = std::get<model::PartIndex>(resolved);
    const std::string& id = board.GetDesignConst().partIds[part.value];
    const auto [it, isNew] = states.try_emplace(id);
    if (isNew) {
        const model::Point anchor = board.GetPose(part).anchor;
        it->second = {{anchor.x, anchor.y},
                      board.IsBottom(part),
                      board.IsLocked(part),
                      board.GetReach(part),
                      board.IsLockedByGroup(part)};
    }
    // Plan on a copy: a rejected op must not change what later ops see.
    FootprintState state = it->second;
    auto planned = PlanPlacement(op.kind, *ref, id, state);
    if (std::holds_alternative<kicad::PlacementChange>(planned)) {
        it->second = state;
    }
    return planned;
}

} // namespace

std::string Shorten(const std::string_view text, const std::size_t maxBytes)
{
    if (text.size() <= maxBytes) {
        return std::string(text);
    }
    std::size_t end = maxBytes;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) { // a continuation byte
        --end;
    }
    return std::string(text.substr(0, end)) + "...";
}

std::optional<ErrorInfo> CheckBranchAndRevision(const std::string& branchId,
                                                const std::optional<std::uint64_t> expectRevision,
                                                const std::uint64_t headRevision)
{
    if (branchId.size() > k_maxNameBytes) {
        return MakeError(code::k_textTooLong,
                         "branch is longer than " + std::to_string(k_maxNameBytes) + " bytes",
                         "M2 has one branch: leave branch empty or use \"main\"");
    }
    if (!branchId.empty() && branchId != k_mainBranch) {
        return MakeError(code::k_unknownBranch, "unknown branch '" + branchId + "'",
                         "M2 has one branch: leave branch empty or use \"main\"");
    }
    if (expectRevision && *expectRevision != headRevision) {
        return MakeError(code::k_staleRevision,
                         "expected revision " + std::to_string(*expectRevision) + ", but the branch is at " +
                             std::to_string(headRevision),
                         "the board changed since you last read it: read it again, then retry");
    }
    return std::nullopt;
}

std::variant<model::PartIndex, ErrorInfo> ResolvePart(const ItemRef& ref, const model::Board& board)
{
    if (ref.value.size() > k_maxNameBytes) {
        return MakeError(code::k_textTooLong,
                         "a refdes or uuid is longer than " + std::to_string(k_maxNameBytes) + " bytes",
                         "check the item name", {{ref.kind, Shorten(ref.value, k_maxNameBytes)}});
    }
    switch (ref.kind) {
    case ItemRef::Kind::k_Uuid:
        if (const std::optional<model::PartIndex> part = board.FindPart(ref.value)) {
            return *part;
        }
        break;
    case ItemRef::Kind::k_Refdes: {
        const std::span<const std::uint32_t> found = board.FindPartsByRefdes(ref.value); // in ID order
        if (found.size() == 1) {
            return model::PartIndex{found.front()};
        }
        if (found.size() > 1) {
            std::vector<ItemRef> candidates;
            candidates.reserve(found.size());
            for (const std::uint32_t part : found) {
                candidates.push_back({ItemRef::Kind::k_Uuid, board.GetDesignConst().partIds[part]});
            }
            return MakeError(code::k_ambiguousRef,
                             std::to_string(found.size()) + " footprints have refdes '" + ref.value + "'",
                             "name the footprint by uuid or by its unique name (the candidates are listed)",
                             std::move(candidates));
        }
        if (const std::optional<model::PartIndex> named = board.FindPartByName(ref.value)) { // D1-T17d
            return *named;
        }
        break;
    }
    case ItemRef::Kind::k_Net:
    case ItemRef::Kind::k_Group:
    case ItemRef::Kind::k_Region:
        return MakeError(code::k_refKindNotAllowed,
                         "placement ops and jobs name one footprint, not a " + Describe(ref),
                         "name the footprint by refdes or uuid", {ref});
    }
    return MakeError(code::k_unknownRef, "no footprint with " + Describe(ref),
                     "list the footprints to find the right refdes or uuid", {ref});
}

Plan PlanTransaction(const Transaction& transaction, const model::Board& board,
                     const std::uint64_t headRevision)
{
    Plan plan;
    plan.results.reserve(transaction.ops.size());
    plan.transactionError = CheckTransaction(transaction, headRevision);
    if (plan.transactionError) {
        for (const Op& op : transaction.ops) {
            plan.results.push_back({ResultId(op), OpResult::Status::k_Skipped, std::nullopt});
        }
        return plan;
    }

    std::set<std::string> seenIds;
    std::map<std::string, FootprintState> states; // by footprint ID: deterministic
    bool isAnyRejected = false;
    for (const Op& op : transaction.ops) {
        auto planned = PlanOp(op, board, seenIds, states);
        if (auto* change = std::get_if<kicad::PlacementChange>(&planned)) {
            plan.changes.push_back(std::move(*change));
            plan.results.push_back({ResultId(op), OpResult::Status::k_Ok, std::nullopt});
        } else {
            isAnyRejected = true;
            plan.results.push_back(
                {ResultId(op), OpResult::Status::k_Rejected, std::get<ErrorInfo>(std::move(planned))});
        }
    }
    if (transaction.isAtomic && isAnyRejected) { // all or nothing
        plan.changes.clear();
        for (OpResult& result : plan.results) {
            if (result.status == OpResult::Status::k_Ok) {
                result.status = OpResult::Status::k_Skipped;
            }
        }
    }
    return plan;
}

} // namespace perfboard::kernel
