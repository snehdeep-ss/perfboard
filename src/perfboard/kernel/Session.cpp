// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).
//
// Over STRUCTURE.md's ~400 lines: Apply (its placement and refill parts), Undo (with its steps) and Replay
// share the commit and journal helpers here; placement jobs and the route step are in SessionPlacement.cpp
// and SessionRouting.cpp.

#include "perfboard/kernel/Session.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardDowngrade.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/BoardWriter.hpp"
#include "perfboard/kicad/CopperReader.hpp"
#include "perfboard/kicad/ZoneTies.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <format>
#include <map>
#include <set>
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

ErrorInfo MakeError(const std::string_view code, std::string message, std::string hint)
{
    return {std::string(code), std::move(message), {}, std::move(hint)};
}

// The applied ops with the footprint each resolved to: the plan has one change per accepted op, in op
// order.
std::vector<JournalOp> AppliedOps(const Transaction& transaction, const Plan& plan)
{
    std::vector<JournalOp> applied;
    std::size_t change = 0;
    for (std::size_t i = 0; i < transaction.ops.size(); ++i) {
        if (plan.results[i].status == OpResult::Status::k_Ok) {
            PB_ASSERT_ALWAYS(change < plan.changes.size(), "Session: the plan has fewer changes than ok ops");
            applied.push_back({transaction.ops[i], plan.changes[change].footprintId});
            ++change;
        }
    }
    PB_ASSERT_ALWAYS(change == plan.changes.size(), "Session: the plan has more changes than ok ops");
    return applied;
}

} // namespace

Session::Session(const std::filesystem::path& boardPath, SessionOptions options)
    : m_loader(std::make_unique<kicad::BoardLoader>(boardPath)),
      m_editor(std::make_unique<kicad::BoardEditor>(m_loader->GetBoard())),
      m_scopedDrc(std::make_unique<kicad::ScopedDrc>(m_loader->GetBoard(), options.scopedDrcThreads)),
      m_model(kicad::BuildModel(m_loader->GetBoard()).model), m_modelAsOpened(m_model),
      m_options(std::move(options)), m_sharedIdItems(kicad::FindSharedIdItems(m_loader->GetBoard()))
{
    m_pourAges.push_back({.hasPours = !m_scopedDrc->GetPourIdsConst().empty(),
                          .filledAtRevision = 0,
                          .staleSince = std::nullopt});
    m_header = {m_options.engineCommit, m_options.kicadCommit, boardPath.string(),
                kicad::ComputeBoardFingerprint(m_loader->GetBoard()), kicad::k_itemIdSeed};
    m_metrics = m_editor->ComputeMetrics();
}

Session::~Session() = default;

kicad::BoardInspector::DrcResult Session::RunDrc(const FindingBase base)
{
    CheckUsable();
    kicad::BoardInspector inspector(m_loader->GetBoard());
    kicad::BoardInspector::DrcResult result = inspector.RunFullDrc();
    if (m_options.testFault) {
        try {
            m_options.testFault("full_drc");
        } catch (const std::exception& error) { // a test's stand-in for a full DRC that stopped early
            result.failure = error.what();
        }
    }
    if (base == FindingBase::k_Renew) {
        m_findings.Reset(result, GetHeadRevision(), m_scopedDrc->GetPourIdsConst());
    }
    return result;
}

std::vector<kicad::FootprintView> Session::ViewFootprints() const
{
    CheckUsable();
    return kicad::BoardViews(m_loader->GetBoard()).ListFootprints();
}

std::optional<kicad::NetView> Session::ViewNet(const std::string& name) const
{
    CheckUsable();
    return kicad::BoardViews(m_loader->GetBoard()).ViewNet(name);
}

std::vector<kicad::UnroutedConnection> Session::ViewUnrouted() const
{
    CheckUsable();
    return kicad::BoardViews(m_loader->GetBoard()).ListUnrouted();
}

std::vector<kicad::FootprintInfo> Session::ListFootprints() const
{
    CheckUsable();
    return m_editor->ListFootprints();
}

kicad::ModelBuildResult Session::BuildModelFromBoard()
{
    return kicad::BuildModel(m_loader->GetBoard());
}

kicad::BoardFingerprint Session::ComputeFingerprint()
{
    return kicad::ComputeBoardFingerprint(m_loader->GetBoard());
}

kicad::BoardHashes Session::ComputeHashes()
{
    CheckUsable();
    return kicad::ComputeBoardHashes(m_loader->GetBoard());
}

std::vector<kicad::BoardInspector::BoardLayer> Session::ListLayers() const
{
    CheckUsable();
    return kicad::BoardInspector(m_loader->GetBoard()).ListLayers();
}

kicad::BoardInspector::ItemCounts Session::CountItems() const
{
    CheckUsable();
    return kicad::BoardInspector(m_loader->GetBoard()).CountItems();
}

const model::Copper& Session::GetCopperConst()
{
    CheckUsable();
    // A revision number is never given twice (an undo makes a new one), so it names the board's state, and
    // the pours' age changes only with a commit.
    if (!m_copper || m_copperRevision != GetHeadRevision()) {
        m_copper = kicad::ReadCopper(m_loader->GetBoard(), m_model, GetPourAgeConst().IsStale());
        m_copperRevision = GetHeadRevision();
    }
    return *m_copper;
}

kicad::OpenFacts Session::ReadOpenFacts()
{
    CheckUsable();
    return kicad::ReadOpenFacts(*m_loader, m_sharedIdItems); // the load's scan, not a second one
}

std::vector<kicad::ExportedFile> Session::ExportKicadFiles()
{
    CheckUsable();
    return kicad::ExportBoardFiles(m_loader->GetBoard(),
                                   std::filesystem::path(m_header.boardPath).stem().string());
}

Session::KicadExport Session::ExportKicadFilesFor(const kicad::DowngradeAsk& ask)
{
    KicadExport exported;
    exported.files = ExportKicadFiles();
    exported.downgrade = kicad::DowngradeBoardFiles(
        exported.files, std::filesystem::path(m_header.boardPath).stem().string(), ask);
    return exported;
}

bool Session::IsKicadTarget(const std::string& target)
{
    return kicad::FindKicadTarget(target).has_value();
}

std::string Session::KicadTargetNames()
{
    return kicad::KicadTargetNames();
}

BOARD& Session::GetBoardForTests() noexcept
{
    return m_loader->GetBoard();
}

void Session::CheckUsable() const
{
    if (m_isBroken) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "a dry run or Loom's thermal check could not take its change back "
                                    "(exactly), or the model could not follow a commit; the board no "
                                    "longer matches the journal or the model");
    }
}

void Session::RefreshAfterCommit(const std::vector<kicad::FootprintSnapshot>& touched, ApplyResult& result)
{
    std::vector<std::string> ids;
    ids.reserve(touched.size());
    for (const kicad::FootprintSnapshot& footprint : touched) {
        ids.push_back(footprint.id);
    }
    const Clock::time_point start = Clock::now();
    try {
        kicad::RefreshParts(m_loader->GetBoard(), m_model, ids);
    } catch (...) {
        m_isBroken = true; // the board changed, the model didn't follow
        throw;
    }
    result.modelSyncMs += MsSince(start);
}

std::vector<std::string> Session::ModifiedRefdes(const std::vector<kicad::FootprintSnapshot>& after) const
{
    std::set<std::string> refdes;
    for (const kicad::FootprintSnapshot& footprint : after) {
        const std::optional<model::PartIndex> part = m_model.FindPart(footprint.id);
        PB_ASSERT_ALWAYS(part.has_value(), "Session: a commit touched a footprint the model doesn't have");
        refdes.insert(m_model.GetDesignConst().partRefdes[part->value]);
    }
    return {refdes.begin(), refdes.end()};
}

// What every committed call reports: the changed footprints, metrics and stale zones.
void Session::FinishCommit(const kicad::CommitResult& commit, ApplyResult& result) const
{
    result.modifiedRefdes = ModifiedRefdes(commit.after);
    result.metrics = commit.metrics;
    result.metricsDelta = MetricsChange(commit.metrics, m_metrics);
    result.staleZoneIds = commit.staleZoneIds;
}

namespace {

// The whole transaction refused after planning: nothing is applied, every op is skipped.
void SkipEverything(ApplyResult& result, ErrorInfo error)
{
    result.transactionError = std::move(error);
    for (OpResult& op : result.results) {
        op.status = OpResult::Status::k_Skipped;
        op.error.reset();
    }
}

} // namespace

namespace {

// Bytes as people read them: "512.3 MB" (1 MB is 1,000,000 bytes, as the adapter's sizes).
std::string MbText(const std::uint64_t bytes)
{
    return std::format("{:.1f} MB", static_cast<double>(bytes) / 1e6);
}

// L1-F2: how a user goes on once the undo memory is full, and what it costs them.
constexpr std::string_view k_undoMemoryWayOut =
    "save the board, then open the saved board again: a new session starts with empty undo memory. What is "
    "lost is the undo history: undo can't go back past the reopen (the saved journal still lists every "
    "change); the board file you opened is unchanged";

} // namespace

std::optional<ErrorInfo> Session::CheckEntryCount(const std::uint64_t entries) const
{
    if (m_options.maxJournalEntries == 0 || GetHeadRevision() + entries <= m_options.maxJournalEntries) {
        return std::nullopt;
    }
    return MakeError(
        error_code::k_journalFull,
        "the journal has reached its limit of " + std::to_string(m_options.maxJournalEntries) + " entries",
        "save the journal (GetJournal) and open a new session; long sessions get a leaner journal "
        "later");
}

std::optional<ErrorInfo> Session::CheckJournalRoom(const std::uint64_t entries) const
{
    if (auto full = CheckEntryCount(entries)) {
        return full;
    }
    const std::uint64_t limit = m_options.maxJournalBytes;
    const std::uint64_t bytes = m_journal.GetBytes();
    if (limit == 0 || bytes < limit) {
        return std::nullopt;
    }
    return MakeError(error_code::k_journalFull,
                     "the undo memory of this session is full: it holds " + MbText(bytes) +
                         ", its limit is " + MbText(limit) + "; nothing was changed",
                     std::string(k_undoMemoryWayOut) +
                         ". Until then, undo still works while the undo memory stays under " +
                         MbText(limit + limit / k_undoMarginDivisor));
}

std::optional<ErrorInfo> Session::CheckUndoRoom(const std::uint64_t undoBytes) const
{
    if (auto full = CheckEntryCount(1)) {
        return full;
    }
    const std::uint64_t limit = m_options.maxJournalBytes;
    const std::uint64_t withMargin = limit + limit / k_undoMarginDivisor;
    const std::uint64_t bytes = m_journal.GetBytes();
    if (limit == 0 || bytes + undoBytes <= withMargin) {
        return std::nullopt;
    }
    return MakeError(error_code::k_journalFull,
                     "the undo memory of this session is full, even for an undo: it holds " + MbText(bytes) +
                         " and this undo would add about " + MbText(undoBytes) + "; the limit is " +
                         MbText(limit) + ", and an undo may go up to " + MbText(withMargin) +
                         "; nothing was changed",
                     std::string(k_undoMemoryWayOut));
}

std::optional<ErrorInfo> Session::CheckItemIds() const
{
    if (m_sharedIdItems.empty()) {
        return std::nullopt;
    }
    return MakeError(
        error_code::k_sharedItemIds,
        "nothing changed: this board has parts, tracks or vias whose ID is not their own (" +
            kicad::SharedIdItemsText(m_sharedIdItems) +
            "), and perfboard finds items by their ID to change, undo, check and record an edit, "
            "so an edit here could land on another item than the one meant",
        std::string(kicad::k_sharedIdsFix));
}

std::optional<ErrorInfo> Session::CheckItemIdsAndRoom() const
{
    if (auto refused = CheckItemIds()) {
        return refused;
    }
    return CheckJournalRoom();
}

std::optional<kicad::BoardFingerprint> Session::EntryFingerprint()
{
    return m_options.shouldFingerprintEntries ? std::optional(ComputeFingerprint()) : std::nullopt;
}

ApplyResult Session::Apply(const Transaction& transaction)
{
    CheckUsable();
    const Clock::time_point start = Clock::now();
    const Plan plan = PlanTransaction(transaction, m_model, GetHeadRevision());
    ApplyResult result;
    result.newRevision = GetHeadRevision();
    result.transactionError = plan.transactionError;
    result.results = plan.results;
    result.metrics = m_metrics;
    result.pours = m_pourAges.back();
    // M5-T10: a refill after the ops' commit, or alone: with no ops, or with allow_partial when every op was
    // refused (the client asked for the refill; the review's call). Never after an all-or-nothing transaction
    // that refused an op: then nothing is done.
    const bool isRefill = !result.transactionError && transaction.checks.refillZones &&
                          (transaction.ops.empty() || plan.HasChanges() || !transaction.isAtomic);
    if ((plan.HasChanges() || isRefill) && !result.transactionError) {
        std::optional<ErrorInfo> refused = CheckItemIds(); // L1-F3: a dry run too, it is taken back by ID
        if (!refused && !transaction.isDryRun) {
            const std::uint64_t entries = (plan.HasChanges() ? 1U : 0U) + (isRefill ? 1U : 0U);
            refused = isRefill ? CheckRefill(entries) : CheckJournalRoom();
        }
        if (refused) {
            SkipEverything(result, *std::move(refused));
        }
    }
    if ((!plan.HasChanges() && !isRefill) || result.transactionError) {
        result.durationMs = MsSince(start);
        return result;
    }

    const kicad::BoardMetrics metricsBefore = m_metrics;
    if (plan.HasChanges()) {
        CommitPlacement(transaction, plan, result);
    }
    if (isRefill) { // never with a dry run: the planner refused that
        CommitRefill(transaction, !plan.HasChanges(), metricsBefore, result);
    }
    result.durationMs = MsSince(start);
    return result;
}

ApplyResult Session::Refill(const std::string& intent, const std::optional<std::uint64_t> expectRevision)
{
    Transaction transaction;
    transaction.expectRevision = expectRevision;
    transaction.checks.refillZones = true;
    transaction.intent = intent;
    return Apply(transaction);
}

void Session::CommitPlacement(const Transaction& transaction, const Plan& plan, ApplyResult& result)
{
    const kicad::CommitResult commit = m_editor->ApplyPlacements(plan.changes);
    RefreshAfterCommit(commit.after, result);
    FinishCommit(commit, result);
    if (transaction.isDryRun) { // measured; now take it back with the exact undo (ADR-0005 as amended)
        // If the take-back fails or isn't exact, the board changed without a journal entry.
        kicad::CommitResult back;
        try {
            back = m_editor->RestorePlacements(commit.undo);
        } catch (...) {
            m_isBroken = true;
            throw;
        }
        RefreshAfterCommit(back.after, result);
        if (back.netsNotRestored != 0) {
            m_isBroken = true;
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        "a dry run could not take its change back exactly (" +
                                            std::to_string(back.netsNotRestored) + " nets)");
        }
        return;
    }

    JournalEntry entry;
    entry.kind = JournalEntry::Kind::k_Apply;
    entry.intent = transaction.intent;
    entry.expectRevision = transaction.expectRevision;
    entry.ops = AppliedOps(transaction, plan);
    entry.undo.emplace_back(commit.undo);
    entry.after = commit.after;
    entry.fingerprint = EntryFingerprint();
    result.newRevision = m_journal.Append(std::move(entry));
    result.isCommitted = true;
    m_metrics = commit.metrics;
    m_boxesBefore = commit.boxesBefore;
    m_boxesRevision = result.newRevision;
    FinishEdit(transaction.checks.scopedDrc, PourAgeAfterEdit(result.newRevision, plan.changes), result);
}

std::optional<ErrorInfo> Session::CheckRefill(const std::uint64_t entries) const
{
    if (auto full = CheckJournalRoom(entries)) {
        return full;
    }
    const std::vector<kicad::ZoneTie> ties = kicad::FindZoneTies(m_loader->GetBoard());
    if (ties.empty()) {
        return std::nullopt;
    }
    std::vector<ItemRef> involved;
    for (const kicad::ZoneTie& tie : ties) {
        involved.push_back({ItemRef::Kind::k_Uuid, tie.firstId});
        involved.push_back({ItemRef::Kind::k_Uuid, tie.secondId});
    }
    return ErrorInfo{std::string(error_code::k_zonesTied),
                     "refill refused: pours of the same priority share an ID, so KiCad's fill would wait "
                     "forever (" +
                         kicad::ZoneTiesText(ties) + ")",
                     std::move(involved),
                     "give one of the two pours another priority in KiCad, then open the board again; "
                     "nothing was changed"};
}

namespace {

// The zone layers a refill's record says it changed: their fill differs from before, or only one side has
// them (M5-T10).
std::int64_t CountChangedFills(const kicad::RoutingRecord& record)
{
    std::map<std::pair<std::string, std::int32_t>, std::pair<std::uint64_t, std::uint64_t>> old;
    for (const kicad::ZoneLayerDigest& digest : record.fillDigestsBefore) {
        old[{digest.zoneId, digest.layer}] = {digest.hashA, digest.hashB};
    }
    std::int64_t changed = 0;
    for (const kicad::ZoneLayerDigest& digest : record.fillDigestsAfter) {
        const auto found = old.find({digest.zoneId, digest.layer});
        if (found == old.end()) {
            ++changed;
            continue;
        }
        changed += found->second == std::pair{digest.hashA, digest.hashB} ? 0 : 1;
        old.erase(found);
    }
    return changed + static_cast<std::int64_t>(old.size());
}

} // namespace

void Session::CommitRefill(const Transaction& transaction, const bool isAlone,
                           const kicad::BoardMetrics& metricsBefore, ApplyResult& result)
{
    RefillReport report;
    report.poursBefore = m_pourAges.back();
    report.metricsBefore = m_metrics;
    kicad::RoutingResult refilled;
    try {
        if (m_options.testFault) {
            m_options.testFault("refill");
        }
        refilled = m_editor->RefillAllZones(); // CheckRefill refused the ties first
    } catch (const core::EngineException& error) {
        // A refusal before anything changed (k_Conflict: tied pours) leaves the session as it was; any other
        // failure happened inside KiCad's commit, so the board matches no revision any more.
        m_isBroken = m_isBroken || error.GetCode() != core::ErrorCode::k_Conflict;
        throw;
    } catch (...) {
        m_isBroken = true;
        throw;
    }
    JournalEntry entry;
    entry.kind = JournalEntry::Kind::k_Refill;
    entry.intent = transaction.intent;
    // A refill after ops follows the ops' entry; one alone was asked at the caller's revision.
    entry.expectRevision = isAlone ? transaction.expectRevision : std::nullopt;
    entry.undo.emplace_back(RoutingStep{kicad::Summarize(refilled.record), refilled.record});
    entry.fingerprint = EntryFingerprint();
    result.newRevision = m_journal.Append(std::move(entry));
    result.isCommitted = true;
    m_metrics = refilled.metrics;
    result.metrics = refilled.metrics;
    result.metricsDelta = MetricsChange(refilled.metrics, metricsBefore);
    result.staleZoneIds.clear(); // every pour is refilled
    PB_ASSERT_ALWAYS(m_pourAges.size() == result.newRevision,
                     "Session::CommitRefill: the pours' ages don't follow the journal");
    m_pourAges.push_back({.hasPours = report.poursBefore.hasPours,
                          .filledAtRevision = result.newRevision,
                          .staleSince = std::nullopt});
    result.pours = m_pourAges.back();
    m_findings.Forget(); // B614: the fills decide which pads are joined, and what the pours' findings are
    if (transaction.checks.scopedDrc && isAlone) {
        result.whyNotChecked = "a refill moves no part, and a scoped DRC never looks at copper pours; run a "
                               "full DRC to see the pours' findings";
    }
    report.revision = result.newRevision;
    report.zones = refilled.zonesRefilled;
    report.zoneLayers = static_cast<std::int64_t>(refilled.record.fillDigestsAfter.size());
    report.zoneLayersChanged = CountChangedFills(refilled.record);
    report.refillMs = refilled.durationMs;
    result.refill = report;
}

std::optional<ErrorInfo> Session::CheckUndo(const std::uint64_t toRevision, const std::string& intent,
                                            const CheckPolicy& checks) const
{
    if (toRevision > GetHeadRevision()) {
        return MakeError(error_code::k_unknownRevision,
                         "revision " + std::to_string(toRevision) + " doesn't exist; the head is " +
                             std::to_string(GetHeadRevision()),
                         "undo to a revision between 0 and the head");
    }
    if (toRevision == GetHeadRevision()) {
        return MakeError(error_code::k_nothingToUndo,
                         "the board is already at revision " + std::to_string(toRevision), "nothing to do");
    }
    if (checks.refillZones || checks.renderThumbnail) { // M5-T9: as Apply's planner refuses thumbnails
        return MakeError(error_code::k_unsupportedCheck, "an undo takes scoped_drc only of the checks",
                         "turn refill_zones and render_thumbnail off; refill with an Apply of its own");
    }
    if (intent.size() > k_maxTextBytes) {
        return MakeError(error_code::k_textTooLong,
                         "intent is longer than " + std::to_string(k_maxTextBytes) + " bytes",
                         "shorten the intent");
    }
    return std::nullopt; // the journal's room is asked once the undo's steps are known (CheckUndoRoom)
}

PourAge Session::PourAgeAfterEdit(const std::uint64_t revision,
                                  const std::vector<kicad::PlacementChange>& changes) const
{
    PourAge pours = m_pourAges.back(); // a placement edit never refills
    const bool isMoving = std::ranges::any_of(changes, [](const kicad::PlacementChange& change) {
        return change.anchor || change.angle || change.rotateBy || change.isOnBottom; // a lock moves nothing
    });
    if (isMoving && pours.hasPours && !pours.staleSince) {
        pours.staleSince = revision;
    }
    return pours;
}

ApplyResult Session::Undo(const std::uint64_t toRevision, const std::string& intent,
                          const CheckPolicy& checks)
{
    CheckUsable();
    const Clock::time_point start = Clock::now();
    ApplyResult result;
    result.newRevision = GetHeadRevision();
    result.metrics = m_metrics;
    result.pours = m_pourAges.back();
    result.transactionError = CheckUndo(toRevision, intent, checks);
    if (result.transactionError) {
        result.durationMs = MsSince(start);
        return result;
    }

    const core::Result<std::vector<UndoStep>> path = m_journal.UndoPath(toRevision);
    PB_ASSERT_ALWAYS(path.IsOk(), "Session::Undo: the revision was checked above");
    result.transactionError = CheckUndoRoom(MeasureSteps(path.GetValueConst()));
    if (result.transactionError) {
        result.durationMs = MsSince(start);
        return result;
    }
    JournalEntry entry;
    entry.kind = JournalEntry::Kind::k_Undo;
    entry.intent = intent;
    entry.undoneToRevision = toRevision;
    const std::vector<UndoStep>& steps = path.GetValueConst();
    std::vector<UndoStep> redo; // each step's reverse, in the order they were made
    std::vector<kicad::PartBox> boxesBefore;
    for (const UndoStep& step : steps) {
        try {
            redo.push_back(ApplyUndoStep(step, entry.after, boxesBefore, result));
        } catch (...) {
            m_isBroken = m_isBroken || !redo.empty(); // earlier steps changed the board without an entry
            throw;
        }
    }
    entry.undo.assign(redo.rbegin(), redo.rend()); // reverses this undo exactly: its last step first
    result.modifiedRefdes = ModifiedRefdes(entry.after);
    result.metricsDelta = MetricsChange(result.metrics, m_metrics);
    entry.fingerprint = EntryFingerprint();
    result.newRevision = m_journal.Append(std::move(entry));
    result.isCommitted = true;
    m_metrics = result.metrics;
    m_boxesBefore = std::move(boxesBefore);
    m_boxesRevision = result.newRevision;
    // The board, its fills too, is back at `toRevision`'s: so are the pours' age.
    FinishEdit(checks.scopedDrc, m_pourAges[toRevision], result);
    result.durationMs = MsSince(start);
    return result;
}

UndoStep Session::ApplyUndoStep(const UndoStep& step, std::vector<kicad::FootprintSnapshot>& after,
                                std::vector<kicad::PartBox>& boxesBefore, ApplyResult& result)
{
    if (const auto* record = std::get_if<kicad::UndoRecord>(&step)) {
        const kicad::CommitResult commit = m_editor->RestorePlacements(*record);
        RefreshAfterCommit(commit.after, result);
        for (const kicad::PartBox& box : commit.boxesBefore) { // each footprint's box before the whole undo
            if (std::ranges::find(boxesBefore, box.footprintId, &kicad::PartBox::footprintId) ==
                boxesBefore.end()) {
                boxesBefore.push_back(box);
            }
        }
        for (const kicad::FootprintSnapshot& footprint : commit.after) { // each footprint once, as it ends up
            std::erase_if(after, [&footprint](const kicad::FootprintSnapshot& kept) {
                return kept.id == footprint.id;
            });
            after.push_back(footprint);
        }
        result.metrics = commit.metrics;
        result.netsNotRestored += commit.netsNotRestored;
        std::set<std::string> stale(result.staleZoneIds.begin(), result.staleZoneIds.end());
        stale.insert(commit.staleZoneIds.begin(), commit.staleZoneIds.end());
        result.staleZoneIds.assign(stale.begin(), stale.end());
        return commit.undo;
    }
    const auto& routing = std::get<RoutingStep>(step);
    PB_ASSERT_ALWAYS(routing.record.has_value(),
                     "Session::Undo: a routing step without its record (a journal read from a file is only "
                     "replayed)");
    const kicad::RoutingResult restored = m_editor->RestoreRouting(*routing.record);
    result.metrics = restored.metrics;
    result.netsNotRestored += restored.netsNotRestored;
    result.routingMismatches += restored.overrideMismatches + restored.fillDigestMismatches;
    return RoutingStep{kicad::Summarize(restored.record), restored.record};
}

namespace {

ErrorInfo ReplayDiffers(const std::uint64_t revision, const std::string& what)
{
    return MakeError(error_code::k_replayDiffers, "revision " + std::to_string(revision) + ": " + what,
                     "the engine or KiCad version may differ from the one that made the journal");
}

// Journals saved before D1-T17c list the nets KiCad changed by itself in KiCad's own item order, which a DRC
// between edits changed (B173); RecordingCommit now sorts them by item ID. Undo needs only each item's own
// changes, in order, and a stable sort by item ID keeps those, so both kinds of journal compare equal here.
kicad::UndoRecord SortedByItem(kicad::UndoRecord record)
{
    std::stable_sort(
        record.netChanges.begin(), record.netChanges.end(),
        [](const kicad::NetChange& a, const kicad::NetChange& b) { return a.itemId < b.itemId; });
    return record;
}

// Whether a replayed entry's undo steps equal the recorded ones, net changes compared per item
// (SortedByItem).
bool IsSameUndo(const std::vector<UndoStep>& replayed, const std::vector<UndoStep>& recorded)
{
    if (replayed.size() != recorded.size()) {
        return false;
    }
    for (std::size_t i = 0; i < replayed.size(); ++i) {
        const auto* now = std::get_if<kicad::UndoRecord>(&replayed[i]);
        const auto* then = std::get_if<kicad::UndoRecord>(&recorded[i]);
        const bool isSame = (now != nullptr && then != nullptr) ? SortedByItem(*now) == SortedByItem(*then)
                                                                : replayed[i] == recorded[i];
        if (!isSame) {
            return false;
        }
    }
    return true;
}

// Re-runs one entry in `session`. Returns what differed, if anything.
std::optional<ErrorInfo> ReplayEntry(Session& session, const JournalEntry& entry)
{
    ApplyResult result;
    switch (entry.kind) {
    case JournalEntry::Kind::k_Apply: {
        Transaction transaction;
        transaction.intent = entry.intent;
        for (const JournalOp& applied : entry.ops) {
            transaction.ops.push_back(applied.op);
        }
        result = session.Apply(transaction);
        break;
    }
    case JournalEntry::Kind::k_Undo:
        result = session.Undo(entry.undoneToRevision, entry.intent);
        break;
    case JournalEntry::Kind::k_Route: // the session text or Loom's tracks again, never the router (ADR-0016
                                      // point 7)
        result =
            entry.router.router == k_loomName
                ? session.ImportTracksRoute(entry.router, entry.tracks, entry.intent, entry.expectRevision)
                      .apply
                : session.ImportRoute(entry.router, entry.session, entry.intent, entry.expectRevision).apply;
        break;
    case JournalEntry::Kind::k_Refill: // M5-T10: filled again; its fills must come out the same (below)
        result = session.Refill(entry.intent, entry.expectRevision);
        break;
    }
    if (!result.isCommitted || result.newRevision != entry.revision) {
        const std::string why = result.transactionError ? " (" + result.transactionError->message + ")" : "";
        return ReplayDiffers(entry.revision, "the entry did not commit as the same revision" + why);
    }
    const JournalEntry& replayed = session.GetJournalConst().GetEntriesConst().back();
    if (!IsSameUndo(replayed.undo, entry.undo) || !(replayed.after == entry.after)) {
        return ReplayDiffers(entry.revision,
                             "the footprints, nets, fills or routed items ended up different");
    }
    if (entry.fingerprint && !(session.ComputeFingerprint() == *entry.fingerprint)) {
        return ReplayDiffers(entry.revision, "the board's fingerprint differs");
    }
    return std::nullopt;
}

} // namespace

ReplayResult Session::Replay(const std::filesystem::path& boardPath, const JournalHeader& header,
                             const Journal& journal, const ReplayEnd& atEnd)
{
    ReplayResult result;
    if (header.itemIdSeed != kicad::k_itemIdSeed) {
        result.error =
            MakeError(error_code::k_boardMismatch, "the journal was made with another item-ID seed",
                      "replay it with the engine version that made it");
        return result;
    }
    Session session(boardPath, SessionOptions{header.engineCommit, header.kicadCommit, false});
    if (!(session.GetHeaderConst().loadFingerprint == header.loadFingerprint)) {
        result.error =
            MakeError(error_code::k_boardMismatch, "the board's load fingerprint differs from the journal's",
                      "replay on the same, unchanged board file");
        return result;
    }
    for (const JournalEntry& entry : journal.GetEntriesConst()) {
        if (auto error = ReplayEntry(session, entry)) {
            result.error = std::move(error);
            break;
        }
        ++result.entriesReplayed;
    }
    result.fingerprint = session.ComputeFingerprint();
    if (atEnd && !result.error) {
        atEnd(session, result);
    }
    return result;
}

void Session::SaveCopy(const std::filesystem::path& target)
{
    CheckUsable();
    kicad::SaveBoardCopy(m_loader->GetBoard(), target);
}

} // namespace perfboard::kernel
