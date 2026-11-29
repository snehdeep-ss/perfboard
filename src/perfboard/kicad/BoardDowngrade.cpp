// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/BoardDowngrade.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/OwnKicadThread.hpp"
#include "perfboard/kicad/ScratchFolder.hpp"
#include "perfboard/kicad/ViaProtection.hpp"

#include <algorithm>
#include <board.h>
#include <compatibility_report.h>
#include <cstdint>
#include <downgrade/board_downgrade.h>
#include <downgrade_target.h>
#include <drc_rules_downgrade.h>
#include <filesystem>
#include <ki_exception.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <pcb_io/kicad_sexpr/pcb_io_kicad_sexpr.h>
#include <project/project_file_downgrade.h>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <wildcards_and_files_ext.h>
#include <wx/string.h>

namespace perfboard::kicad {

namespace {

// The written files' folder inside the scratch folder (the newest files are at its top).
constexpr std::string_view k_outFolder = "for-target";

KicadTarget TargetOf(const DOWNGRADE_TARGET& target)
{
    return {ToText(target.m_name), ToText(target.m_id), target.m_boardVersion};
}

const DOWNGRADE_TARGET& KicadTargetOf(const std::string& nameOrId)
{
    const DOWNGRADE_TARGET* target = FindDowngradeTarget(wxString::FromUTF8(nameOrId));
    if (target == nullptr) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "no KiCad target '" + nameOrId + "'; the targets: " + KicadTargetNames());
    }
    return *target;
}

std::string FileName(const std::string& name, const std::string& extension)
{
    return name + "." + extension;
}

std::optional<DowngradeChangeKind> KindOf(const DOWNGRADE_BUCKET bucket)
{
    switch (bucket) {
    case DOWNGRADE_BUCKET::KEEP:
        return std::nullopt;
    case DOWNGRADE_BUCKET::LOWER:
        return DowngradeChangeKind::k_Approximate;
    case DOWNGRADE_BUCKET::DROP:
        return DowngradeChangeKind::k_LeaveOut;
    case DOWNGRADE_BUCKET::BLOCK:
        return DowngradeChangeKind::k_Block;
    }
    return DowngradeChangeKind::k_Block; // not reached: every bucket is handled above
}

// KiCad's report as our changes, in its order; what it keeps as it is left out.
std::vector<DowngradeChange> ChangesOf(const COMPATIBILITY_REPORT& report)
{
    std::vector<DowngradeChange> changes;
    for (const COMPAT_ENTRY& entry : report.Entries()) {
        if (const std::optional<DowngradeChangeKind> kind = KindOf(entry.m_bucket)) {
            changes.push_back({*kind, ToText(entry.m_feature), ToText(entry.m_detail), entry.m_count});
        }
    }
    return changes;
}

// Step 2, the board: KiCad's report on a private copy read from the file (as JobDowngrade reads one), after
// the one judgement of our own (ClearViaProtectionSwitchedOff); the vias it cleared, for the answer's note.
struct BoardReport
{
    COMPATIBILITY_REPORT report;
    std::int32_t viasSwitchedOff = 0;
};

BoardReport ClassifyBoardFile(const std::filesystem::path& file, const DOWNGRADE_TARGET& target)
{
    try {
        PCB_IO_KICAD_SEXPR loader;
        const std::unique_ptr<BOARD> board = loader.LoadBoard(wxString::FromUTF8(file.string()));
        if (!board) {
            throw core::EngineException(core::ErrorCode::k_IoError, "KiCad read no board from the export");
        }
        BoardReport classified;
        classified.viasSwitchedOff = ClearViaProtectionSwitchedOff(*board, target);
        classified.report = ClassifyBoardForDowngrade(board.get(), target);
        return classified;
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    "KiCad can't read the exported board again: " + KicadErrorText(error));
    }
}

// Step 2, the project: KiCad's downgrade of the project document (the twin of its upgrade steps), changed in
// place; what it changes goes into `report`.
nlohmann::json DowngradeProject(const std::string& text, const DOWNGRADE_TARGET& target,
                                COMPATIBILITY_REPORT& report)
{
    try {
        nlohmann::json project = nlohmann::json::parse(text);
        DowngradeProjectFileJson(project, target, report);
        return project;
    } catch (const nlohmann::json::exception& error) {
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    std::string("the exported project isn't JSON KiCad can read: ") +
                                        error.what());
    }
}

// Step 2, the rules: KiCad's filter of the rules file. A rule the target can't read with the same meaning
// becomes a comment and a line in the report; a file KiCad can't read blocks (both as its project export).
std::string FilterRules(const std::string& text, const DOWNGRADE_TARGET& target, COMPATIBILITY_REPORT& report)
{
    const DRC_RULES_FILTER_RESULT filtered = FilterDrcRulesForTarget(wxString::FromUTF8(text), target);
    if (!filtered.m_error.IsEmpty()) {
        report.Add(DOWNGRADE_BUCKET::BLOCK, wxS("Invalid custom DRC rules"), filtered.m_error);
        return {};
    }
    for (const wxString& name : filtered.m_dropped) {
        report.Add(
            DOWNGRADE_BUCKET::DROP,
            wxString::Format(wxS("Custom DRC rule '%s'"), name.IsEmpty() ? wxString(wxS("unnamed")) : name),
            wxS("The target cannot evaluate it with the same meaning. The rule is kept as a comment."), 1);
    }
    return ToText(filtered.m_text);
}

// Step 4: the board written for the target by KiCad (a fresh copy read with its project, KiCad's second
// report on it, downgraded, written by that release's writer, read back): whether it was written, KiCad's
// second report, and the word the read-back found the target can't read.
struct Written
{
    bool isWritten = false;
    COMPATIBILITY_REPORT report;
    std::string badToken;
};

Written WriteBoard(const std::filesystem::path& source, const std::filesystem::path& target,
                   const DOWNGRADE_TARGET& release)
{
    Written written;
    wxString badToken;
    try {
        written.isWritten = ExportBoardToOlderVersion(wxString::FromUTF8(source.string()),
                                                      wxString::FromUTF8(target.string()), release,
                                                      written.report, &badToken);
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_IoError, "KiCad couldn't write the board for " +
                                                                    ToText(release.m_name) + ": " +
                                                                    KicadErrorText(error));
    }
    written.badToken = ToText(badToken);
    return written;
}

// KiCad's second report as our changes, less its via-protection line when step 2 judged those vias no loss
// (that report is made on a fresh copy, which our step never saw).
std::vector<DowngradeChange> SecondChanges(const Written& written, const BoardReport& board)
{
    std::vector<DowngradeChange> changes = ChangesOf(written.report);
    if (board.viasSwitchedOff > 0) {
        std::erase_if(changes, [](const DowngradeChange& change) {
            return change.kind == DowngradeChangeKind::k_LeaveOut && change.feature == k_viaProtectionFeature;
        });
    }
    return changes;
}

// After step 4: why the board must not be given back, if it must not. KiCad's own refusals (a word the target
// can't read; a block its second report found), and our cheap guard: a line in KiCad's second report that the
// first one, which the caller saw or accepted, did not have (KiCad's own job throws the second report away).
std::optional<Downgrade> RefusalAfterWrite(const Written& written, const std::vector<DowngradeChange>& first,
                                           const BoardReport& board, const DOWNGRADE_TARGET& release)
{
    Downgrade refused;
    if (!written.badToken.empty()) {
        refused.outcome = DowngradeOutcome::k_RefusedNoRule;
        refused.changes = first;
        refused.reason = "Cannot export: the result still uses '" + written.badToken + "', which " +
                         ToText(release.m_name) + " cannot open. This feature has no downgrade rule yet.";
        return refused;
    }
    std::vector<DowngradeChange> second = SecondChanges(written, board);
    if (!written.isWritten) {
        if (!written.report.IsBlocked()) {
            throw core::EngineException(core::ErrorCode::k_IoError,
                                        "KiCad could not export the board for " + ToText(release.m_name));
        }
        refused.outcome = DowngradeOutcome::k_RefusedBlocked;
        refused.changes = std::move(second);
        refused.reason = "Cannot export: the board uses features the target cannot represent.";
        return refused;
    }
    std::erase_if(second, [&](const DowngradeChange& change) {
        return std::ranges::any_of(first, [&](const DowngradeChange& seen) {
            return seen.kind == change.kind && seen.feature == change.feature;
        });
    });
    if (second.empty()) {
        return std::nullopt;
    }
    refused.outcome = DowngradeOutcome::k_RefusedLoss;
    refused.changes = std::move(second);
    refused.reason =
        "KiCad's second look at the board, with its project loaded, found what its first did not: "
        "nothing written.";
    return refused;
}

// Step 2 for the whole project: the project file, the board, the rules file, into one report.
struct Classified
{
    COMPATIBILITY_REPORT report;
    BoardReport board;
    std::optional<nlohmann::json> project;
    std::optional<std::string> rules;
};

Classified ClassifyProject(const ScratchFolder& folder, const std::string& name,
                           const DOWNGRADE_TARGET& target)
{
    const std::filesystem::path& path = folder.GetPathConst();
    const std::string projectFile = FileName(name, FILEEXT::ProjectFileExtension);
    const std::string rulesFile = FileName(name, FILEEXT::DesignRulesFileExtension);
    Classified classified; // the project first, as KiCad's project export: its guards come before the board
    if (std::filesystem::is_regular_file(path / projectFile)) {
        classified.project = DowngradeProject(folder.ReadFile(projectFile), target, classified.report);
    }
    classified.board = ClassifyBoardFile(path / FileName(name, FILEEXT::KiCadPcbFileExtension), target);
    classified.report.Merge(classified.board.report);
    if (std::filesystem::is_regular_file(path / rulesFile)) {
        classified.rules = FilterRules(folder.ReadFile(rulesFile), target, classified.report);
    }
    return classified;
}

std::filesystem::path MakeOutFolder(const std::filesystem::path& path)
{
    const std::filesystem::path out = path / k_outFolder;
    std::error_code error;
    std::filesystem::create_directory(out, error);
    if (error) {
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    "can't make the scratch folder " + out.string() + ": " + error.message());
    }
    return out;
}

// The steps of the header, in `folder` (which holds the newest files), on the thread that calls it.
Downgrade DowngradeInFolder(const ScratchFolder& folder, const std::string& name,
                            const DOWNGRADE_TARGET& target, const bool shouldAcceptLoss)
{
    Classified classified = ClassifyProject(folder, name, target);
    Downgrade answer;
    answer.changes = ChangesOf(classified.report);
    answer.notes = ViaProtectionNotes(classified.board.viasSwitchedOff, target);
    if (classified.report.IsBlocked()) {
        answer.outcome = DowngradeOutcome::k_RefusedBlocked;
        answer.reason = "Cannot export: the board uses features the target cannot represent.";
        return answer;
    }
    if (classified.report.IsLossy() && !shouldAcceptLoss) {
        answer.outcome = DowngradeOutcome::k_RefusedLoss;
        answer.reason =
            "Export would lose data: ask again accepting the loss (KiCad's --force) to export anyway.";
        return answer;
    }
    const std::string boardFile = FileName(name, FILEEXT::KiCadPcbFileExtension);
    const std::filesystem::path out = MakeOutFolder(folder.GetPathConst());
    const Written written = WriteBoard(folder.GetPathConst() / boardFile, out / boardFile, target);
    if (std::optional<Downgrade> refused =
            RefusalAfterWrite(written, answer.changes, classified.board, target)) {
        refused->notes = std::move(answer.notes);
        return *std::move(refused);
    }
    answer.outcome = DowngradeOutcome::k_Written;
    answer.files.push_back({boardFile, folder.ReadFile(out / boardFile)});
    if (classified.project) { // as KiCad's project export writes it
        answer.files.push_back(
            {FileName(name, FILEEXT::ProjectFileExtension), classified.project->dump(2) + "\n"});
    }
    if (classified.rules) {
        answer.files.push_back({FileName(name, FILEEXT::DesignRulesFileExtension), *classified.rules});
    }
    std::ranges::sort(answer.files, {}, &ExportedFile::name);
    return answer;
}

} // namespace

std::vector<KicadTarget> ListKicadTargets()
{
    std::vector<KicadTarget> targets;
    for (const DOWNGRADE_TARGET& target : GetDowngradeTargets()) {
        targets.push_back(TargetOf(target));
    }
    return targets;
}

std::optional<KicadTarget> FindKicadTarget(const std::string& nameOrId)
{
    const DOWNGRADE_TARGET* target = FindDowngradeTarget(wxString::FromUTF8(nameOrId));
    return target == nullptr ? std::nullopt : std::optional(TargetOf(*target));
}

std::string KicadTargetNames()
{
    return ToText(DowngradeTargetNames());
}

Downgrade DowngradeBoardFiles(const std::vector<ExportedFile>& newest, const std::string& name,
                              const DowngradeAsk& ask)
{
    const DOWNGRADE_TARGET& target = KicadTargetOf(ask.target);
    const std::string boardFile = FileName(name, FILEEXT::KiCadPcbFileExtension);
    if (std::ranges::none_of(newest, [&](const ExportedFile& file) { return file.name == boardFile; })) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "the files to downgrade have no " + boardFile);
    }
    Downgrade answer;
    RunOnOwnKicadThread([&] { // KiCad's per-thread state stays the caller's (OwnKicadThread.hpp)
        const ScratchFolder folder("downgrade");
        for (const ExportedFile& file : newest) {
            static_cast<void>(folder.WriteFile(file.name, file.bytes));
        }
        answer = DowngradeInFolder(folder, name, target, ask.shouldAcceptLoss);
    });
    answer.target = TargetOf(target);
    return answer;
}

} // namespace perfboard::kicad
