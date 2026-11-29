// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/PlacedCopperCheck.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardWriter.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/OwnKicadThread.hpp"
#include "perfboard/kicad/ScopedDrc.hpp"
#include "perfboard/kicad/ScratchFolder.hpp"

#include <algorithm>
#include <board.h>
#include <board_design_settings.h>
#include <board_item.h>
#include <chrono>
#include <drc/drc_engine.h>
#include <drc/drc_test_provider.h>
#include <filesystem>
#include <ki_exception.h>
#include <memory>
#include <pcb_io/pcb_io_mgr.h>
#include <pcb_marker.h>
#include <project.h>
#include <set>
#include <settings/settings_manager.h>
#include <string>
#include <unordered_set>
#include <vector>
#include <wildcards_and_files_ext.h>
#include <wx/filename.h>
#include <wx/string.h>

namespace perfboard::kicad {

namespace {

using Clock = std::chrono::steady_clock;
using Finding = BoardInspector::DrcViolation;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// The board copy, read back with a settings manager of its own (never KiCad's shared one, which holds the
// session's project: BoardLoader.hpp, "only ONE BoardLoader"). The board goes before its project.
class PrivateCopy
{
public:
    PrivateCopy() = default;
    ~PrivateCopy() { m_board.reset(); } // then the settings manager, which drops its projects unsaved
    PrivateCopy(const PrivateCopy&) = delete;
    PrivateCopy& operator=(const PrivateCopy&) = delete;
    PrivateCopy(PrivateCopy&&) = delete;
    PrivateCopy& operator=(PrivateCopy&&) = delete;

    // Reads `boardFile` and its project beside it, and sets the board up as KiCad's loader does
    // (BOARD_LOADER::initializeLoadedBoard at our pin), less the drawing sheet and the layer-name list it
    // writes into KiCad's globals: the DRC engine with the board's rules, the exclusions as markers, the
    // connectivity, the nets and their classes, the component classes, the tuning profiles, the units.
    void Load(const std::filesystem::path& boardFile)
    {
        const wxString boardPath = wxString::FromUTF8(boardFile.string());
        wxFileName projectFile(boardPath);
        projectFile.SetExt(FILEEXT::ProjectFileExtension);
        // Passive: KiCad only looks at the lock file, it writes none. `false` back means the project didn't
        // read; KiCad then gives a default project, as for the live board (BoardLoader).
        static_cast<void>(m_settings.LoadProject(projectFile.GetFullPath(), /* aSetActive */ false));
        PROJECT* project = m_settings.GetProject(projectFile.GetFullPath());
        if (project == nullptr) {
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        "the copper check's copy: KiCad loaded no project");
        }
        try {
            m_board = PCB_IO_MGR::Load(PCB_IO_MGR::KICAD_SEXP, boardPath, nullptr, project);
        } catch (const IO_ERROR& error) {
            throw core::EngineException(core::ErrorCode::k_IoError,
                                        "the copper check can't read its copy: " + KicadErrorText(error));
        }
        if (!m_board) {
            throw core::EngineException(core::ErrorCode::k_IoError,
                                        "the copper check read no board from its copy");
        }
        BOARD& board = *m_board;
        board.SetProject(project);
        BOARD_DESIGN_SETTINGS& settings = board.GetDesignSettings();
        settings.m_DRCEngine = std::make_shared<DRC_ENGINE>(&board, &settings);
        wxFileName rules(boardPath);
        rules.SetExt(FILEEXT::DesignRulesFileExtension);
        try {
            settings.m_DRCEngine->InitEngine(rules);
        } catch (const IO_ERROR& error) {
            // As KiCad's loader does for the live board: a rules file that doesn't read leaves KiCad's own
            // rules, and the scoped check, which reads the file again, says every type "not checked"
            // (k_RulesUnreadable), on the copy as on the live board.
            m_rulesError = KicadErrorText(error);
        }
        for (PCB_MARKER* marker : board.ResolveDRCExclusions(/* aCreateMarkers */ true)) {
            board.Add(marker);
        }
        board.BuildConnectivity();
        board.BuildListOfNets();
        board.SynchronizeNetsAndNetClasses(/* aResetTrackAndViaSizes */ true);
        static_cast<void>(board.SynchronizeComponentClasses(std::unordered_set<wxString>()));
        board.SynchronizeTuningProfileProperties();
        board.UpdateUserUnits(&board, nullptr);
    }

    [[nodiscard]] BOARD& GetBoard() { return *m_board; }

private:
    SETTINGS_MANAGER m_settings; // declared first: it outlives the board
    std::unique_ptr<BOARD> m_board;
    std::string m_rulesError; // kept for a debugger; the scoped check reads the file again itself
};

bool IsCopperType(const std::string& type)
{
    return std::ranges::find(k_copperTypes, type) != k_copperTypes.end();
}

enum class TrackKind : std::uint8_t {
    k_None,     // no item of the finding is a track, arc or via
    k_Unlocked, // one is, and none of those is locked: it goes at a route that clears the old tracks
    k_Locked,   // one is locked: it stays at such a route
};

TrackKind FindTracks(const BOARD& board, const Finding& finding)
{
    TrackKind kind = TrackKind::k_None;
    for (const BoardInspector::ViolationItem& item : finding.items) {
        if (!IsWellFormedId(item.id)) { // KiCad would draw a random ID for it (ScopedDrc::FindScopeItem)
            continue;
        }
        const BOARD_ITEM* found = board.ResolveItem(IdOf(item.id), /* aAllowNullptrReturn */ true);
        if (found == nullptr) {
            continue;
        }
        const KICAD_T type = found->Type();
        if (type != PCB_TRACE_T && type != PCB_ARC_T && type != PCB_VIA_T) {
            continue;
        }
        if (found->IsLocked()) {
            return TrackKind::k_Locked;
        }
        kind = TrackKind::k_Unlocked;
    }
    return kind;
}

// Whether every item of `finding` belongs to one and the same part: then it moved with the part, so the
// placement did not make it (a part's own pads of two nets, as esp32-poe's jumper Class4_EN1).
bool IsInsideOnePart(const Finding& finding)
{
    return !finding.items.empty() && !finding.items.front().partId.empty() &&
           std::ranges::all_of(finding.items, [&finding](const BoardInspector::ViolationItem& item) {
               return item.partId == finding.items.front().partId;
           });
}

// One try on the copy: moved, checked, put back.
CopperTryResult CheckTry(BOARD& copy, BoardEditor& editor, const ScopedDrc& check, const CopperTry& one)
{
    const Clock::time_point start = Clock::now();
    if (one.changes.empty()) { // nothing moves: nothing new can be found
        return {};
    }
    const CommitResult moved = editor.ApplyPlacements(one.changes);
    const ScopedDrcResult found = check.RunOnParts(one.movedPartIds);
    const std::set<std::string> movedIds(one.movedPartIds.begin(), one.movedPartIds.end());
    CopperTryResult result;
    for (const Finding& finding : found.drc.violations) {
        if (!IsCopperType(finding.type) || finding.isExcluded || IsInsideOnePart(finding) ||
            std::ranges::none_of(finding.items, [&movedIds](const BoardInspector::ViolationItem& item) {
                return movedIds.contains(item.partId);
            })) {
            continue;
        }
        (FindTracks(copy, finding) == TrackKind::k_Unlocked ? result.oldTrackFindings : result.findings)
            .push_back(finding);
    }
    static_cast<void>(editor.RestorePlacements(moved.undo));
    std::ranges::sort(result.findings, IsDrcOrderBefore);
    std::ranges::sort(result.oldTrackFindings, IsDrcOrderBefore);
    result.checkMs = MsSince(start);
    return result;
}

// Everything after the save, on the check's own thread.
void CheckOnCopy(const std::filesystem::path& boardFile, const std::vector<CopperTry>& tries,
                 const std::function<bool()>& isCancelled, CopperCheckResult& result)
{
    const Clock::time_point loadStart = Clock::now();
    PrivateCopy copy;
    copy.Load(boardFile);
    const ScopedDrc check(copy.GetBoard());
    result.hasPours = !check.GetPourIdsConst().empty();
    result.loadMs = MsSince(loadStart);
    BoardEditor editor(copy.GetBoard());
    for (const CopperTry& one : tries) {
        result.isCancelled = isCancelled && isCancelled();
        if (result.isCancelled) {
            return;
        }
        result.tries.push_back(CheckTry(copy.GetBoard(), editor, check, one));
        if (result.tries.back().IsClean()) {
            return;
        }
    }
}

// KiCad's DRC providers are one set for the whole process (DRC_TEST_PROVIDER_REGISTRY), and an engine's
// InitEngine points every one of them at itself. The copy's engine does so, and dies with the copy: without
// this, the next DRC of the live board would run its providers on a dead engine (it crashed, the first time
// round). So on every way out of the check, each provider points at the live board's engine again, as the
// live board's load left them. Nothing else of the providers changes: each run sets the rest up itself.
class LiveProviders
{
public:
    explicit LiveProviders(BOARD& board) : m_engine(board.GetDesignSettings().m_DRCEngine.get()) {}
    ~LiveProviders()
    {
        for (DRC_TEST_PROVIDER* provider : DRC_TEST_PROVIDER_REGISTRY::Instance().GetTestProviders()) {
            provider->SetDRCEngine(m_engine);
        }
    }
    LiveProviders(const LiveProviders&) = delete;
    LiveProviders& operator=(const LiveProviders&) = delete;
    LiveProviders(LiveProviders&&) = delete;
    LiveProviders& operator=(LiveProviders&&) = delete;

private:
    DRC_ENGINE* m_engine; // the live board's; may be null (then the providers point nowhere, as at start-up)
};

// Saves `board` into a fresh scratch folder and runs `work` on the copy's file, all on a thread of its own,
// with KiCad's DRC providers pointed back at the live board's engine on every way out. Returns the save's
// time.
double OnPrivateCopy(BOARD& board, const std::function<void(const std::filesystem::path&)>& work)
{
    double saveMs = 0.0;
    const LiveProviders providers(board);
    RunOnOwnKicadThread([&] { // the copy draws KiCad IDs; the caller's thread must not (OwnKicadThread.hpp)
        const ScratchFolder folder("copper-check");
        const std::filesystem::path boardFile =
            folder.GetPathConst() / ("board." + std::string(FILEEXT::KiCadPcbFileExtension));
        const Clock::time_point saveStart = Clock::now();
        SaveBoardCopy(board, boardFile);
        saveMs = MsSince(saveStart);
        work(boardFile);
    });
    return saveMs;
}

} // namespace

CopperCheckResult CheckPlacedCopper(BOARD& board, const std::vector<CopperTry>& tries,
                                    const std::function<bool()>& isCancelled)
{
    const Clock::time_point start = Clock::now();
    CopperCheckResult result;
    result.saveMs = OnPrivateCopy(board, [&](const std::filesystem::path& boardFile) {
        CheckOnCopy(boardFile, tries, isCancelled, result);
    });
    result.totalMs = MsSince(start);
    return result;
}

CopyCheck RunScopedDrcOnCopy(BOARD& board, const std::vector<std::string>& partIds)
{
    CopyCheck result;
    result.saveMs = OnPrivateCopy(board, [&](const std::filesystem::path& boardFile) {
        const Clock::time_point loadStart = Clock::now();
        PrivateCopy copy;
        copy.Load(boardFile);
        const ScopedDrc check(copy.GetBoard());
        result.loadMs = MsSince(loadStart);
        const Clock::time_point checkStart = Clock::now();
        result.findings = check.RunOnParts(partIds).drc.violations;
        result.checkMs = MsSince(checkStart);
    });
    return result;
}

} // namespace perfboard::kicad
