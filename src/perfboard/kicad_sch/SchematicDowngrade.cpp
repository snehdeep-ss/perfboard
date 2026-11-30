// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/SchematicDowngrade.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/KicadSchText.hpp"

#include <algorithm>
#include <compatibility_report.h>
#include <downgrade_target.h>
#include <eeschema_jobs_handler.h>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <jobs/job_sch_downgrade.h>
#include <kiid.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <project/project_file_downgrade.h>
#include <reporter.h>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>
#include <wildcards_and_files_ext.h>

namespace perfboard::kicad_sch {

namespace {

namespace fs = std::filesystem;
using schematic::SchDowngrade;
using schematic::SchDowngradeChange;
using schematic::SchDowngradeKind;
using schematic::SchDowngradeOutcome;

// KiCad's words when the written text still holds a word the release can't read (JobDowngrade). A match on
// KiCad's English text: safe because the worker loads no translation (its messages stay in English, as in
// kicad-cli under the C locale); with a translated KiCad the match would fail and such a refusal would be
// answered as an error (k_IoError) instead, still with KiCad's words and nothing written.
constexpr std::string_view k_noRuleWords = "Cannot export: the result still uses";

// The lines KiCad's job reports as errors, as kicad/project_downgrade.cpp's ERROR_COLLECTING_REPORTER keeps
// them: the job's own reason for a refusal or a failure.
class ErrorLines : public REPORTER
{
public:
    REPORTER& Report(const wxString& aText, SEVERITY aSeverity = RPT_SEVERITY_UNDEFINED) override
    {
        if (aSeverity == RPT_SEVERITY_ERROR) {
            wxString line = aText;
            line.Trim();
            if (!line.IsEmpty()) {
                m_lines += (m_lines.empty() ? "" : " ") + ToText(line);
            }
        }
        return *this;
    }

    [[nodiscard]] bool HasMessage() const override { return !m_lines.empty(); }
    [[nodiscard]] const std::string& GetLinesConst() const noexcept { return m_lines; }

private:
    std::string m_lines;
};

// KiCad's work on a thread of its own, its ID generator seeded first (see the header); an exception from the
// work is thrown again on the caller's thread. The board half's RunOnOwnKicadThread does the same; the two
// halves never meet in one program (ADR-0030), so these few lines are kept here too.
void RunOnOwnThread(const std::function<void()>& work)
{
    std::exception_ptr failure;
    std::thread thread([&work, &failure] {
        try {
            KIID::SeedGenerator(k_downgradeItemIdSeed);
            work();
        } catch (...) { // handed to the caller's thread, which throws it again below
            failure = std::current_exception();
        }
    });
    thread.join();
    if (failure) {
        std::rethrow_exception(failure);
    }
}

const DOWNGRADE_TARGET& TargetOf(const std::string& nameOrId)
{
    const DOWNGRADE_TARGET* target = FindDowngradeTarget(wxString::FromUTF8(nameOrId));
    if (target == nullptr) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "no KiCad target '" + nameOrId +
                                        "'; the targets: " + SchematicTargetNames());
    }
    return *target;
}

std::optional<SchDowngradeKind> KindOf(const DOWNGRADE_BUCKET bucket)
{
    switch (bucket) {
    case DOWNGRADE_BUCKET::KEEP:
        return std::nullopt;
    case DOWNGRADE_BUCKET::LOWER:
        return SchDowngradeKind::k_Approximate;
    case DOWNGRADE_BUCKET::DROP:
        return SchDowngradeKind::k_LeaveOut;
    case DOWNGRADE_BUCKET::BLOCK:
        return SchDowngradeKind::k_Block;
    }
    return SchDowngradeKind::k_Block; // not reached: every bucket is handled above
}

// KiCad's report as our changes, in its order; what it keeps as it is left out.
std::vector<SchDowngradeChange> ChangesOf(const COMPATIBILITY_REPORT& report)
{
    std::vector<SchDowngradeChange> changes;
    for (const COMPAT_ENTRY& entry : report.Entries()) {
        if (const std::optional<SchDowngradeKind> kind = KindOf(entry.m_bucket)) {
            changes.push_back({*kind, ToText(entry.m_feature), ToText(entry.m_detail), entry.m_count});
        }
    }
    return changes;
}

std::string ReadFile(const fs::path& file)
{
    const std::ifstream in(file, std::ios::binary);
    if (!in) {
        throw core::EngineException(core::ErrorCode::k_IoError, "can't read " + file.string());
    }
    std::ostringstream bytes;
    bytes << in.rdbuf(); // an empty file sets the stream's failbit: not an error here
    return bytes.str();
}

// Every schematic sheet file under `folder`, by its path relative to it ('/' between folders), sorted.
std::set<std::string> SheetFilesIn(const fs::path& folder)
{
    std::set<std::string> sheets;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(folder)) {
        if (entry.is_regular_file() &&
            entry.path().extension() == "." + std::string(FILEEXT::KiCadSchematicFileExtension)) {
            sheets.insert(fs::relative(entry.path(), folder).generic_string());
        }
    }
    return sheets;
}

// Steps 2 and 4: KiCad's downgrade of a project document (DowngradeProjectFileJson); what it changes goes
// into `report`.
nlohmann::json DowngradeProject(const fs::path& file, const DOWNGRADE_TARGET& target,
                                COMPATIBILITY_REPORT& report)
{
    try {
        nlohmann::json project = nlohmann::json::parse(ReadFile(file));
        DowngradeProjectFileJson(project, target, report);
        return project;
    } catch (const nlohmann::json::exception& error) {
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    "the saved project " + file.filename().string() +
                                        " isn't JSON KiCad can read: " + error.what());
    }
}

// Step 3: KiCad's schematic job, as `kicad-cli sch downgrade <root> --to <release> --output <out>` runs it
// (with --force when the loss is accepted; with --dry-run when the answer is a refusal already, so nothing is
// written). Its exit code, its report and its error lines.
struct JobRun
{
    int code = 0;
    COMPATIBILITY_REPORT report;
    std::string errors;
};

JobRun RunKicadJob(const fs::path& rootSheet, const fs::path& outFolder, const DOWNGRADE_TARGET& target,
                   const bool shouldAcceptLoss, const bool isDryRun)
{
    JOB_SCH_DOWNGRADE job;
    job.m_filename = ToWx(rootSheet);
    job.m_outputDir = ToWx(outFolder);
    job.m_target = target.m_id;
    job.m_force = shouldAcceptLoss;
    job.m_dryRun = isDryRun;
    ErrorLines errors;
    EESCHEMA_JOBS_HANDLER handler(nullptr); // the downgrade job uses no KIWAY: it loads its own private copy
    JobRun run;
    run.code = handler.RunJob(&job, &errors, nullptr);
    run.report = job.m_report;
    run.errors = errors.GetLinesConst();
    return run;
}

// After step 3: the answer's outcome and reason from the whole report (the project's lines and the
// schematic's) and the job's end. Throws when the job failed for another reason than a refusal.
void JudgeRun(const COMPATIBILITY_REPORT& report, const JobRun& run, const bool shouldAcceptLoss,
              SchDowngrade& answer)
{
    if (report.IsBlocked()) {
        answer.outcome = SchDowngradeOutcome::k_RefusedBlocked;
        answer.reason = run.errors.empty()
                            ? "Cannot export: the schematic uses features the target cannot represent."
                            : run.errors;
        return;
    }
    if (report.IsLossy() && !shouldAcceptLoss) {
        answer.outcome = SchDowngradeOutcome::k_RefusedLoss;
        answer.reason =
            "Export would lose data: ask again accepting the loss (KiCad's --force) to export anyway.";
        return;
    }
    if (run.code == 0) {
        answer.outcome = SchDowngradeOutcome::k_Written;
        return;
    }
    if (run.errors.find(k_noRuleWords) != std::string::npos) {
        answer.outcome = SchDowngradeOutcome::k_RefusedNoRule;
        answer.reason = run.errors;
        return;
    }
    throw core::EngineException(core::ErrorCode::k_IoError,
                                "KiCad could not write the schematic for " + answer.target + ": " +
                                    (run.errors.empty() ? "it gave no reason" : run.errors));
}

// Step 4 and the answer's files: every sheet KiCad wrote (each sheet of the saved copy, or a failure) and the
// project file through KiCad's project downgrade.
void ReadWritten(const fs::path& newestFolder, const fs::path& outFolder, const std::string& projectFile,
                 const DOWNGRADE_TARGET& target, SchDowngrade& answer)
{
    const std::set<std::string> sheets = SheetFilesIn(outFolder);
    for (const std::string& sheet : SheetFilesIn(newestFolder)) {
        if (!sheets.contains(sheet)) {
            throw core::EngineException(core::ErrorCode::k_IoError,
                                        "KiCad's downgrade wrote no " + sheet + " for " + answer.target);
        }
    }
    for (const std::string& sheet : sheets) {
        answer.files.emplace(sheet, ReadFile(outFolder / sheet));
    }
    // KiCad 10.0's job writes the project file itself (with the bus aliases and top-level sheets); for an
    // older release it is the saved copy's, as KiCad's project export copies it. Either goes through KiCad's
    // project downgrade, as there; its report was taken in step 2.
    if (!fs::is_regular_file(newestFolder / projectFile)) {
        // No project file in the copy (SchematicSaver writes none when the source has none, so KiCad's
        // default project is left alone): none in this copy either, though KiCad 10.0's job writes one.
        return;
    }
    fs::path project = outFolder / projectFile;
    if (!fs::is_regular_file(project)) {
        project = newestFolder / projectFile;
    }
    COMPATIBILITY_REPORT seen;
    answer.files.emplace(projectFile, DowngradeProject(project, target, seen).dump(2) + "\n");
}

// The steps of the header, on the thread that calls it.
SchDowngrade DowngradeOnThisThread(const fs::path& newestFolder, const std::string& rootSheet,
                                   const fs::path& outFolder, const DOWNGRADE_TARGET& target,
                                   const bool shouldAcceptLoss)
{
    SchDowngrade answer;
    answer.target = ToText(target.m_name);
    answer.fileVersion = target.m_schVersion;
    const std::string projectFile =
        fs::path(rootSheet).replace_extension("." + std::string(FILEEXT::ProjectFileExtension)).string();
    COMPATIBILITY_REPORT report; // the project first, as KiCad's export: its guards come before the schematic
    if (fs::is_regular_file(newestFolder / projectFile)) {
        static_cast<void>(DowngradeProject(newestFolder / projectFile, target, report));
    }
    if (report.IsBlocked()) { // KiCad's export stops here too, before the schematic
                              // (ClassifyProjectForDowngrade)
        answer.changes = ChangesOf(report);
        answer.outcome = SchDowngradeOutcome::k_RefusedBlocked;
        answer.reason = "Cannot export: the project file uses settings the target cannot represent.";
        return answer;
    }
    const bool isRefusedAlready = report.IsLossy() && !shouldAcceptLoss;
    const JobRun run =
        RunKicadJob(newestFolder / rootSheet, outFolder, target, shouldAcceptLoss, isRefusedAlready);
    report.Merge(run.report);
    answer.changes = ChangesOf(report);
    JudgeRun(report, run, shouldAcceptLoss, answer);
    if (answer.outcome == SchDowngradeOutcome::k_Written) {
        ReadWritten(newestFolder, outFolder, projectFile, target, answer);
    }
    return answer;
}

} // namespace

std::optional<std::string> FindSchematicTarget(const std::string& nameOrId)
{
    const DOWNGRADE_TARGET* target = FindDowngradeTarget(wxString::FromUTF8(nameOrId));
    return target == nullptr ? std::nullopt : std::optional(ToText(target->m_name));
}

std::string SchematicTargetNames()
{
    return ToText(DowngradeTargetNames());
}

SchDowngrade DowngradeSchematicCopy(const fs::path& newestFolder, const std::string& rootSheet,
                                    const fs::path& outFolder, const schematic::SaveCopyParams& ask)
{
    const DOWNGRADE_TARGET& target = TargetOf(ask.kicadTarget);
    if (!fs::is_regular_file(newestFolder / rootSheet)) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "the saved copy has no root sheet " +
                                        (newestFolder / rootSheet).string());
    }
    std::error_code error;
    if (fs::exists(outFolder, error) || error) {
        throw core::EngineException(core::ErrorCode::k_Conflict,
                                    "the folder for the older KiCad's files is there already: " +
                                        outFolder.string());
    }
    SchDowngrade answer;
    RunOnOwnThread([&] {
        try {
            answer = DowngradeOnThisThread(newestFolder, rootSheet, outFolder, target, ask.shouldAcceptLoss);
        } catch (const IO_ERROR& failure) {
            throw core::EngineException(core::ErrorCode::k_IoError, "KiCad could not make the copy for " +
                                                                        ToText(target.m_name) + ": " +
                                                                        ErrorText(failure));
        } catch (const fs::filesystem_error& failure) {
            throw core::EngineException(core::ErrorCode::k_IoError,
                                        std::string("the copy's files: ") + failure.what());
        }
    });
    return answer;
}

} // namespace perfboard::kicad_sch
