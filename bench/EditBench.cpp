// License: GPL-3.0-or-later (links KiCad).

#include "EditBench.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/core/Hash.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardLoader.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <malloc.h>
#include <string>
#include <vector>

namespace perfboard::bench {

namespace {

constexpr core::Nm k_moveStepNm{core::k_nmPerMm}; // every edit moves its footprint 1 mm to the right
constexpr std::int64_t k_sampleEveryPairs = 1'000;

HeapSample SampleHeap(const std::int64_t pair)
{
    const struct mallinfo2 info = mallinfo2();
    return {.pair = pair, .heapBytes = static_cast<std::int64_t>(info.uordblks + info.hblkhd)};
}

// The unlocked footprints, in ID order (locked ones can't be moved). Throws if there is none.
std::vector<kicad::FootprintInfo> MovableFootprints(const std::vector<kicad::FootprintInfo>& all)
{
    std::vector<kicad::FootprintInfo> movable;
    for (const kicad::FootprintInfo& footprint : all) {
        if (!footprint.placement.isLocked) {
            movable.push_back(footprint);
        }
    }
    if (movable.empty()) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "the board has no unlocked footprint");
    }
    return movable;
}

// One transaction: PlaceAt 1 mm to the right, same angle and side. Every undo puts the footprint back,
// so the transaction for a footprint can be made once and sent again.
kernel::Transaction MoveTransaction(const kicad::FootprintInfo& footprint)
{
    kernel::PlaceAt place;
    place.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = footprint.id};
    place.position = {.x = footprint.placement.anchor.x + k_moveStepNm, .y = footprint.placement.anchor.y};
    place.rotation = footprint.placement.angle;

    kernel::Transaction transaction;
    transaction.intent = "bench: move one footprint";
    transaction.ops.push_back({.opId = "move", .rationale = {}, .sources = {}, .kind = place});
    return transaction;
}

// The move transaction of every unlocked footprint of the session's board, in ID order.
std::vector<kernel::Transaction> MoveTransactions(const kernel::Session& session)
{
    const std::vector<kicad::FootprintInfo> movable = MovableFootprints(session.ListFootprints());
    std::vector<kernel::Transaction> moves;
    moves.reserve(movable.size());
    for (const kicad::FootprintInfo& footprint : movable) {
        moves.push_back(MoveTransaction(footprint));
    }
    return moves;
}

kernel::SessionOptions BenchSessionOptions()
{
    return {.engineCommit = "bench", .kicadCommit = "bench", .shouldFingerprintEntries = false};
}

// One edit and its undo through the session. Adds the two times to `result` when `isMeasured`; counts a
// problem if the edit or undo didn't do exactly what it should.
void EditAndUndo(kernel::Session& session, const kernel::Transaction& transaction,
                 const kicad::BoardMetrics& loadMetrics, const bool isMeasured, EditBenchResult& result)
{
    const std::uint64_t before = session.GetHeadRevision();
    const kernel::ApplyResult applied = session.Apply(transaction);
    if (!applied.isCommitted) {
        ++result.problems;
        return;
    }
    const kernel::ApplyResult undone = session.Undo(before, "bench: undo");
    if (!undone.isCommitted || undone.netsNotRestored != 0 || !(undone.metrics == loadMetrics)) {
        ++result.problems;
    }
    if (isMeasured) {
        result.applyMs.push_back(applied.durationMs);
        result.undoMs.push_back(undone.durationMs);
        result.modelSyncMs.push_back(applied.modelSyncMs);
        result.modelSyncMs.push_back(undone.modelSyncMs);
        result.resultsDigest =
            core::Fnv1a64(std::format("{} {} {}", result.resultsDigest, applied.metrics.unconnected,
                                      applied.metrics.ratsnestLength.GetValue()));
    }
}

// Pairs through BoardEditor alone: apply, then restore from the returned record. Nothing is kept.
SoakPart SoakEditor(const std::filesystem::path& boardPath, const std::int64_t pairs)
{
    kicad::BoardLoader loaded(boardPath);
    kicad::BoardEditor editor(loaded.GetBoard());
    const std::vector<kicad::FootprintInfo> movable = MovableFootprints(editor.ListFootprints());
    const kicad::BoardMetrics loadMetrics = editor.ComputeMetrics();

    SoakPart part;
    for (std::int64_t pair = 1; pair <= pairs; ++pair) {
        const kicad::FootprintInfo& footprint = movable[static_cast<std::size_t>(pair - 1) % movable.size()];
        kicad::PlacementChange change;
        change.footprintId = footprint.id;
        change.anchor = kicad::PointNm{.x = footprint.placement.anchor.x + k_moveStepNm,
                                       .y = footprint.placement.anchor.y};
        const kicad::CommitResult applied = editor.ApplyPlacements({change});
        const kicad::CommitResult restored = editor.RestorePlacements(applied.undo);
        if (restored.netsNotRestored != 0 || !(restored.metrics == loadMetrics)) {
            ++part.problems;
        }
        if (pair % k_sampleEveryPairs == 0 || pair == pairs) {
            part.samples.push_back(SampleHeap(pair));
        }
    }
    return part;
}

// Pairs through the Session: Apply, then Undo. The journal keeps both entries.
SoakPart SoakSession(const std::filesystem::path& boardPath, const std::int64_t pairs)
{
    kernel::Session session(boardPath, BenchSessionOptions());
    const std::vector<kernel::Transaction> moves = MoveTransactions(session);
    const kicad::BoardMetrics loadMetrics = session.GetMetricsConst();

    SoakPart part;
    EditBenchResult problemCounter; // only its `problems` is used: EditAndUndo counts them there
    for (std::int64_t pair = 1; pair <= pairs; ++pair) {
        EditAndUndo(session, moves[static_cast<std::size_t>(pair - 1) % moves.size()], loadMetrics,
                    /* isMeasured */ false, problemCounter);
        if (pair % k_sampleEveryPairs == 0 || pair == pairs) {
            part.samples.push_back(SampleHeap(pair));
        }
    }
    part.problems = problemCounter.problems;
    return part;
}

} // namespace

EditBenchResult RunEditBench(const std::filesystem::path& boardPath, const std::int64_t edits)
{
    PB_ASSERT_ALWAYS(edits >= 1, "RunEditBench needs at least one edit");
    kernel::Session session(boardPath, BenchSessionOptions());
    const std::vector<kernel::Transaction> moves = MoveTransactions(session);
    const kicad::BoardMetrics loadMetrics = session.GetMetricsConst();

    EditBenchResult result;
    result.footprintsEdited = static_cast<std::int64_t>(moves.size());
    result.warmupEdits = result.footprintsEdited;
    result.applyMs.reserve(static_cast<std::size_t>(edits));
    result.undoMs.reserve(static_cast<std::size_t>(edits));
    result.modelSyncMs.reserve(2 * static_cast<std::size_t>(edits));
    for (const kernel::Transaction& move : moves) {
        EditAndUndo(session, move, loadMetrics, /* isMeasured */ false, result);
    }
    for (std::int64_t i = 0; i < edits; ++i) {
        EditAndUndo(session, moves[static_cast<std::size_t>(i) % moves.size()], loadMetrics,
                    /* isMeasured */ true, result);
    }
    result.isFingerprintRestored = session.ComputeFingerprint() == session.GetHeaderConst().loadFingerprint;
    return result;
}

SoakResult RunSoak(const std::filesystem::path& boardPath, const std::int64_t pairs)
{
    PB_ASSERT_ALWAYS(pairs > k_soakGrowthFromPair,
                     "the soak measures growth from pair 1,000: it needs more pairs");
    SoakResult result;
    result.pairs = pairs;
    result.editor = SoakEditor(boardPath, pairs);
    result.session = SoakSession(boardPath, pairs);
    return result;
}

} // namespace perfboard::bench
