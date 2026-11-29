#include "perfboard/schematic/SchematicPlanner.hpp"

#include "perfboard/schematic/SchematicPlanState.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <limits>
#include <set>
#include <utility>

namespace perfboard::schematic {

namespace {

namespace code = sch_error_code;
using plan_detail::Accepted;
using plan_detail::MakeError;
using plan_detail::Planned;
using plan_detail::PlanState;
using plan_detail::ShortenText;

template <typename... TLambdas> struct Overloaded : TLambdas...
{
    using TLambdas::operator()...;
};

// The board planner's transaction checks, with its codes and texts.
std::optional<SchErrorInfo> CheckTransaction(const SchematicTransaction& transaction,
                                             const std::uint64_t headRevision)
{
    if (transaction.branchId.size() > k_maxSchNameBytes) {
        return MakeError(code::k_textTooLong,
                         std::format("branch is longer than {} bytes", k_maxSchNameBytes),
                         "there is one branch: leave branch empty or use \"main\"");
    }
    if (!transaction.branchId.empty() && transaction.branchId != k_schMainBranch) {
        return MakeError(code::k_unknownBranch, std::format("unknown branch '{}'", transaction.branchId),
                         "there is one branch: leave branch empty or use \"main\"");
    }
    if (transaction.expectRevision && *transaction.expectRevision != headRevision) {
        return MakeError(code::k_staleRevision,
                         std::format("expected revision {}, but the design is at {}",
                                     *transaction.expectRevision, headRevision),
                         "the schematic changed since you last read it: read it again, then retry");
    }
    if (transaction.ops.empty()) {
        return MakeError(code::k_noOps, "the transaction has no ops", "add at least one op");
    }
    if (transaction.ops.size() > k_maxSchOps) {
        return MakeError(code::k_tooManyOps,
                         std::format("{} ops; the limit is {}", transaction.ops.size(), k_maxSchOps),
                         "split the work into several transactions");
    }
    if (transaction.intent.size() > k_maxSchTextBytes) {
        return MakeError(code::k_textTooLong,
                         std::format("intent is longer than {} bytes", k_maxSchTextBytes),
                         "shorten the intent");
    }
    return std::nullopt;
}

bool IsSourceTooLong(const SchSource& source)
{
    return source.kind.size() > k_maxSchSourceFieldBytes || source.title.size() > k_maxSchSourceFieldBytes ||
           source.locator.size() > k_maxSchSourceFieldBytes || source.quote.size() > k_maxSchSourceFieldBytes;
}

// The op's id and text, as the board planner checks them. `seenIds` collects the ids checked so far.
std::optional<SchErrorInfo> CheckOpText(const SchOp& op, std::set<std::string>& seenIds)
{
    if (op.opId.empty()) {
        return MakeError(code::k_emptyOpId, "the op has no op_id", "give every op a unique op_id");
    }
    if (op.opId.size() > k_maxSchOpIdBytes) {
        return MakeError(code::k_textTooLong, std::format("op_id is longer than {} bytes", k_maxSchOpIdBytes),
                         "use a shorter op_id");
    }
    if (!seenIds.insert(op.opId).second) {
        return MakeError(code::k_duplicateOpId, std::format("op_id '{}' is used twice", op.opId),
                         "give every op a unique op_id");
    }
    if (op.rationale.size() > k_maxSchTextBytes || op.sources.size() > k_maxSchSources ||
        std::ranges::any_of(op.sources, IsSourceTooLong)) {
        return MakeError(
            code::k_textTooLong,
            std::format("rationale over {} bytes, more than {} sources, or a source field over {} "
                        "bytes",
                        k_maxSchTextBytes, k_maxSchSources, k_maxSchSourceFieldBytes),
            "shorten the rationale or the sources");
    }
    return std::nullopt;
}

Planned PlanOp(const SchOp& op, PlanState& state, const SymbolSource& symbolSource)
{
    // Every op kind must be handled here: a new kind in SchOpKind is a compile error until it is.
    return std::visit(
        Overloaded{
            [&](const AddSheet& one) { return plan_detail::PlanAddSheet(one, state); },
            [&](const AddSymbol& one) {
                return plan_detail::PlanAddSymbol(one, op.opId, state, symbolSource);
            },
            [&](const SetFields& one) { return plan_detail::PlanSetFields(one, state); },
            [&](const Connect& one) { return plan_detail::PlanConnect(one, state); },
            [&](const Disconnect& one) { return plan_detail::PlanDisconnect(one, state); },
            [&](const NameNet& one) { return plan_detail::PlanNameNet(one, state); },
            [&](const MarkNoConnect& one) { return plan_detail::PlanMarkNoConnect(one, state); },
            [&](const RemoveSymbol& one) { return plan_detail::PlanRemoveSymbol(one, op.opId, state); },
            [](const AddBlock&) -> Planned {
                return MakeError(code::k_unsupportedOp, "AddBlock is not available yet",
                                 "add the block's parts one by one with AddSymbol and Connect; verified "
                                 "blocks come later (B502)");
            },
            [](const AddSchTestPoint&) -> Planned {
                return MakeError(code::k_unsupportedOp, "AddSchTestPoint is not available yet",
                                 "add a test point part with AddSymbol and Connect it; the op comes later "
                                 "(B506)");
            }},
        op.kind);
}

// Every op skipped and the design as it was; `error` is the transaction's, when it has one.
SchematicPlan SkipAll(const SchematicTransaction& transaction, const Design& design,
                      std::optional<SchErrorInfo> error)
{
    SchematicPlan plan;
    plan.transactionError = std::move(error);
    for (const SchOp& op : transaction.ops) {
        plan.results.push_back({ShortenText(op.opId, k_maxSchOpIdBytes),
                                SchOpResult::Status::k_Skipped,
                                std::nullopt,
                                {},
                                {},
                                {}});
    }
    plan.designBefore = design;
    plan.designAfter = design;
    SortDesign(plan.designAfter);
    plan.powerNets = FindPowerNets(plan.designAfter);
    return plan;
}

// The number after the prefix when `refdes` is the prefix and digits only ("R07" -> 7); nullopt otherwise, or
// when the number does not fit in 64 bits (or is the largest that does, which has no next).
std::optional<std::uint64_t> NumberOf(const std::string_view refdes, const std::string_view prefix) noexcept
{
    if (!refdes.starts_with(prefix) || refdes.size() == prefix.size()) {
        return std::nullopt;
    }
    const std::string_view digits = refdes.substr(prefix.size());
    std::uint64_t number = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), number);
    if (error != std::errc() || end != digits.data() + digits.size() ||
        number == std::numeric_limits<std::uint64_t>::max()) {
        return std::nullopt;
    }
    return number;
}

} // namespace

std::string NextReference(const Design& design, const std::string_view prefix)
{
    std::uint64_t highest = 0;
    std::set<std::string_view> taken;
    for (const Part& part : design.parts) {
        taken.insert(part.refdes);
        if (const std::optional<std::uint64_t> number = NumberOf(part.refdes, prefix)) {
            highest = std::max(highest, *number);
        }
    }
    // A reference is free unless a part has exactly that text; the loop ends within parts.size() + 1 steps.
    std::string reference;
    for (std::uint64_t number = highest + 1;; ++number) {
        reference = std::format("{}{}", prefix, number);
        if (!taken.contains(reference)) {
            return reference;
        }
    }
}

SchematicPlan PlanSchematicTransaction(const SchematicTransaction& transaction, const Design& design,
                                       const std::uint64_t headRevision, const SymbolSource& symbolSource)
{
    if (auto error = CheckTransaction(transaction, headRevision)) {
        return SkipAll(transaction, design, std::move(error));
    }
    SchematicPlan plan;
    plan.results.reserve(transaction.ops.size());
    PlanState state = plan_detail::MakeState(design);
    std::set<std::string> seenIds;
    bool isAnyRejected = false;
    for (std::size_t index = 0; index < transaction.ops.size(); ++index) {
        const SchOp& op = transaction.ops[index];
        SchOpResult result{
            ShortenText(op.opId, k_maxSchOpIdBytes), SchOpResult::Status::k_Ok, std::nullopt, {}, {}, {}};
        Planned planned = [&]() -> Planned {
            if (auto error = CheckOpText(op, seenIds)) {
                return *std::move(error);
            }
            return PlanOp(op, state, symbolSource);
        }();
        if (auto* accepted = std::get_if<Accepted>(&planned)) {
            result.reference = accepted->reference;
            result.notes = std::move(accepted->notes);
            result.netsLeftShort = std::move(accepted->netsLeftShort);
            plan.changes.push_back({index, std::move(accepted->op), accepted->reference});
        } else {
            isAnyRejected = true;
            if (std::holds_alternative<AddSymbol>(op.kind)) { // refused here or by the op-text check
                state.refusedAddOps.insert(op.opId);
            }
            result.status = SchOpResult::Status::k_Rejected;
            result.error = std::get<SchErrorInfo>(std::move(planned));
        }
        plan.results.push_back(std::move(result));
    }
    if (isAnyRejected && !transaction.isPartialAllowed) { // all or nothing
        SchematicPlan refused = SkipAll(transaction, design, std::nullopt);
        for (std::size_t index = 0; index < plan.results.size(); ++index) {
            if (plan.results[index].status == SchOpResult::Status::k_Rejected) {
                refused.results[index] = std::move(plan.results[index]);
            }
        }
        return refused;
    }
    plan.designBefore = design;
    plan.designAfter = std::move(state.design);
    plan.designAfter.noConnectPins.assign(state.noConnect.begin(), state.noConnect.end());
    SortDesign(plan.designAfter);
    plan.powerNets = FindPowerNets(plan.designAfter);
    return plan;
}

} // namespace perfboard::schematic
