// Over the standard's 400 lines (567): each command's work moves into a file of its own (BACKLOG B562).
// perfboard-schematic: the schematic worker (ADR-0030). Entry point: wiring and argument parsing only
// (docs/STRUCTURE.md). It links KiCad's schematic half and never the board half; the engine will start it as
// a child process and talks to it over a pipe (M8b-T8: `serve-pipe`). Its other five commands are for
// M8b-T3's to M8b-T7's checks:
//
//   perfboard-schematic netlist <root.kicad_sch> [--out <file>] [--kicad-netlist <file>]
//       Opens the project read only, as kicad-cli opens it, and prints its canonical netlist (one net a line,
//       schematic/Netlist.hpp's ToCanonicalText), or writes it to --out. --kicad-netlist also writes KiCad's
//       own netlist text of the same load (KiCad's exporter with no footprint service: every pin kept), for
//       scripts/sch-crosscheck.sh. Neither file may exist yet.
//   perfboard-schematic save-copy <root.kicad_sch> <new folder> [--kicad-target <release>] [--accept-loss]
//       Opens the project read only and saves a copy of every sheet and the project file into the new folder
//       (kicad_sch/SchematicSaver.hpp): it must not exist or be empty, and is never the project's own folder.
//       Prints "saved: <folder>", then "file: <name>" for each file written, then a "note:" line for each
//       sheet an older KiCad wrote (KiCad's load can change such a file, so the first copy may differ from it
//       in more than its version: B516), and a "note:" line that the local settings (.kicad_prl) are not
//       copied. M8b3-T6: --kicad-target ("10.0", "9.0") writes the copy for that KiCad release instead, made
//       by KiCad's own downgrade (kicad_sch/SchematicDowngrade.hpp; the folder must not exist), with a
//       "target:" line and a "change:" line for each line of KiCad's report first; a copy KiCad would cut
//       down is refused (exit 1, nothing written) unless --accept-loss (KiCad's --force).
//   perfboard-schematic erc <root.kicad_sch> [--out <file>]
//       Opens the project read only and runs KiCad's ERC as `kicad-cli sch erc` runs it
//       (kicad_sch/SchematicErc.hpp); prints the findings as JSON (schematic/ErcJson.hpp; the form is in
//       src/perfboard/schematic/README.md, "The ERC JSON form"), or writes them to --out, which may not
//       exist yet. Exit 0 whatever ERC found.
//   perfboard-schematic run <new | project folder | root.kicad_sch> <requests.jsonl> [--journal <file>]
//                           [--save-copy <new folder>] [--check-overlaps]
//       A schematic session (kicad_sch/SchematicSession.hpp, M8b-T7; it replaced M8b-T6's `apply`). Reads
//       every request of the file first (one JSON object a line, schematic/TransactionJson.hpp: a
//       transaction, or {"undo_to": N}; blank lines and lines starting with '#' skipped; a line that does not
//       read stops it before anything runs), then answers each in turn with one JSON line: a transaction is
//       planned, drawn, put into KiCad and proved, an accepted one journaled; an undo replays the journal. A
//       refused request (the planner's refusal, or the request's own error, such as a symbol text KiCad can't
//       read: its answer names the code) changes nothing and the next one runs; only an internal error ends
//       the run (exit 1). "new" starts from a new, empty project (in a temporary folder removed at the end);
//       a project folder (one .kicad_pro) or a root sheet is opened read only: it takes no transaction and no
//       undo (READ_ONLY_PROJECT). The project is never written. --journal writes the session's journal into a
//       new file, a line at a time (the header first, then each entry as it is made); --save-copy saves the
//       schematic as it ends into the new folder, then prints "saved: <folder>" and a "file: <name>" line for
//       each file. --check-overlaps (M8b2-T6b, T2.10 rule 4): each accepted transaction's answer also says
//       how many pairs of items overlap by KiCad's own boxes on the pages it changed ("overlaps"; it costs
//       time, so it is off by default).
//   perfboard-schematic replay <journal> [--journal <file>] [--save-copy <new folder>]
//       Replays a journal in this new process from its header's start, every entry in turn, and checks that
//       each gives the journal's own line again (kicad_sch/SchematicSession.hpp, Replay). Prints "replayed: n
//       of m entries, the same journal" (exit 0), or the first difference on stderr as "error
//       (REPLAY_DIFFERS): revision r: ... (the journal was made by engine ... with KiCad ...; this build is
//       ...)" (exit 1). A "note:" line on stderr first when the journal's engine commit or KiCad pin is not
//       this build's. --journal writes the journal the replay made into a new file (on a difference or an
//       error too: what it made up to there); --save-copy saves the schematic as it ends. A journal made by
//       another drawing method (part 1's, form version 1) is refused by its header before any replay:
//       "error (OLD_DRAWING_METHOD): <journal>: line 1: ... (<hint>)" (exit 1; M8b2-T7).
//
//   perfboard-schematic readability <root.kicad_sch> [--signal-nets <file>] [--overlaps]
//       M8b2-T3: opens the project read only and prints the readability score of each page, one JSON line a
//       page (kicad_sch/SheetReadability.hpp; the counts, R1 to R5, the bar's verdicts, the shown numbers,
//       and since M8b2-T4 the groups and roles R4 was counted with). --signal-nets: Q98's list of pins,
//       "<refdes> <pin>" a line, for a sheet cut out of a project; --overlaps: H1's overlapping pairs by
//       KiCad's own boxes too, and apart the pairs with power symbols' whole boxes (shown, B882). Changes
//       nothing.
//
//   perfboard-schematic serve-pipe
//       M8b-T8: the worker the engine starts for one schematic session (kicad_sch/PipeServer.hpp): JSON
//       request lines on standard input, one answer line each on standard output (the protocol:
//       src/perfboard/kicad_sch/README.md, "The pipe protocol"), until `quit` or the end of its input. Its
//       standard output is taken for the answers before KiCad starts; anything else printed goes to standard
//       error. Exit 0, or 1 after a bug (answered with code INTERNAL first).
//
// It never opens a window, whatever the environment: no frame is ever made, and at its end it checks that no
// top-level window exists (else it fails, exit 1).
//
// Exit codes: 0 ok; 1 error (one line on stderr: "error (<code>): <message>"); 2 bad command line.
//
// License: GPL-3.0-or-later (links KiCad).

#include "BuildStamp.hpp"
#include "CommandLine.hpp"
#include "ProjectCommands.hpp"
#include "WorkerOutput.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad_sch/PipeServer.hpp"
#include "perfboard/kicad_sch/ProjectFolder.hpp"
#include "perfboard/kicad_sch/SchematicErc.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicNetlist.hpp"
#include "perfboard/kicad_sch/SchematicProgram.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/kicad_sch/SchematicSession.hpp"
#include "perfboard/kicad_sch/SheetReadability.hpp"
#include "perfboard/schematic/ErcJson.hpp"
#include "perfboard/schematic/KicadNetlist.hpp"
#include "perfboard/schematic/Netlist.hpp"
#include "perfboard/schematic/ReadabilityReport.hpp"
#include "perfboard/schematic/SchematicJournal.hpp"
#include "perfboard/schematic/TransactionJson.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

namespace {

using perfboard::core::EngineException;
using perfboard::core::ErrorCode;
namespace kicad_sch = perfboard::kicad_sch;
namespace schematic = perfboard::schematic;
using perfboard::schematic_worker::CheckNewFile;
using perfboard::schematic_worker::CommandLine;
using perfboard::schematic_worker::k_usage;
using perfboard::schematic_worker::ParseCommandLine;
using perfboard::schematic_worker::Print;
using perfboard::schematic_worker::PrintError;
using perfboard::schematic_worker::RunErcCommand;
using perfboard::schematic_worker::RunNetlist;
using perfboard::schematic_worker::RunReadability;
using perfboard::schematic_worker::RunSaveCopy;
using perfboard::schematic_worker::WriteNewFile;

// Every request of the file, read before any runs.
std::vector<schematic::SchematicRequest> ReadRequests(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        throw EngineException(ErrorCode::k_NotFound, "can't read the requests file " + file.string());
    }
    std::vector<schematic::SchematicRequest> requests;
    std::string text;
    for (std::size_t lineNumber = 1; std::getline(in, text); ++lineNumber) {
        if (text.empty() || text.front() == '#') {
            continue;
        }
        auto read = schematic::ReadRequestJson(text);
        if (auto* reason = std::get_if<std::string>(&read)) {
            throw EngineException(ErrorCode::k_InvalidArgument,
                                  std::format("{} line {}: {}", file.string(), lineNumber, *reason));
        }
        requests.push_back(std::get<schematic::SchematicRequest>(std::move(read)));
    }
    return requests;
}

// --save-copy's folder must be new or empty: checked before any work.
void CheckSaveFolder(const std::filesystem::path& folder)
{
    if (!folder.empty() && std::filesystem::exists(folder) && !std::filesystem::is_empty(folder)) {
        throw EngineException(ErrorCode::k_Conflict,
                              "--save-copy's folder is not new or empty: " + folder.string());
    }
}

void SaveAndList(kicad_sch::SchematicSession& session, const std::filesystem::path& folder)
{
    const kicad_sch::SavedCopy saved = session.SaveCopy(folder);
    Print(stdout, "saved: " + saved.folder.string() + "\n");
    for (const std::string& file : saved.files) {
        Print(stdout, "file: " + file + "\n");
    }
}

// The journal written as it grows: the header at once, then each new entry after each request.
class JournalWriter
{
public:
    explicit JournalWriter(const std::filesystem::path& file) : m_file(file)
    {
        if (!file.empty()) {
            CheckNewFile(file);
            m_out.open(file, std::ios::binary);
        }
    }

    // Writes what `journal` has that is not written yet.
    void Write(const schematic::SchematicJournal& journal)
    {
        if (m_file.empty()) {
            return;
        }
        if (!m_isHeaderWritten) {
            m_out << schematic::ToJournalLine(journal.GetHeaderConst()) << '\n';
            m_isHeaderWritten = true;
        }
        const std::vector<schematic::SchematicJournalEntry>& entries = journal.GetEntriesConst();
        for (; m_entriesWritten < entries.size(); ++m_entriesWritten) {
            m_out << schematic::ToJournalLine(entries[m_entriesWritten]) << '\n';
        }
        m_out.flush();
        if (!m_out) {
            throw EngineException(ErrorCode::k_IoError, "can't write the journal " + m_file.string());
        }
    }

private:
    std::filesystem::path m_file;
    std::ofstream m_out;
    bool m_isHeaderWritten = false;
    std::size_t m_entriesWritten = 0;
};

kicad_sch::SessionStamp BuildStamp()
{
    return kicad_sch::SessionStamp{perfboard::schematic_app::BuildEngineCommit(),
                                   perfboard::schematic_app::BuildKicadCommit()};
}

void RunSession(const CommandLine& line)
{
    const std::vector<schematic::SchematicRequest> requests = ReadRequests(line.requests);
    CheckSaveFolder(line.newFolder);
    JournalWriter journal(line.journalFile);
    schematic::SchematicJournalHeader header;
    if (line.rootSheet == "new") {
        header = kicad_sch::MakeNewProjectHeader(BuildStamp());
    } else {
        const std::filesystem::path root = std::filesystem::is_directory(line.rootSheet)
                                               ? kicad_sch::ProjectRootIn(line.rootSheet)
                                               : line.rootSheet;
        header = kicad_sch::MakeOpenedProjectHeader(root, BuildStamp());
    }
    kicad_sch::SchematicSession session(std::move(header));
    session.SetOverlapCheck(line.isOverlapChecked);
    journal.Write(session.GetJournalConst());
    for (std::size_t index = 0; index < requests.size(); ++index) {
        Print(stdout, kicad_sch::AnswerRequest(session, index + 1, requests[index]) + "\n");
        journal.Write(session.GetJournalConst());
    }
    if (!line.newFolder.empty()) {
        SaveAndList(session, line.newFolder);
    }
}

// Returns the exit code: 0 the same journal, 1 a difference (printed on stderr).
int ReplaySession(const CommandLine& line)
{
    const std::ifstream in(line.rootSheet, std::ios::binary);
    std::ostringstream bytes;
    bytes << in.rdbuf();
    if (!in || !bytes) {
        throw EngineException(ErrorCode::k_NotFound, "can't read the journal " + line.rootSheet.string());
    }
    const std::string text = bytes.str();
    auto read = schematic::ReadJournalText(text);
    if (const auto* old = std::get_if<schematic::SchErrorInfo>(&read)) {
        // M8b2-T7 (T2.11 T7 rule 7): a journal of another drawing method is refused by its version.
        PrintError(old->code, std::format("{}: {} ({})", line.rootSheet.string(), old->message, old->hint));
        return 1;
    }
    if (auto* reason = std::get_if<std::string>(&read)) {
        throw EngineException(ErrorCode::k_InvalidArgument, line.rootSheet.string() + ": " + *reason);
    }
    const auto& given = std::get<schematic::SchematicJournal>(read);
    CheckSaveFolder(line.newFolder);
    JournalWriter journal(line.journalFile);
    const schematic::SchematicJournalHeader& header = given.GetHeaderConst();
    const kicad_sch::SessionStamp build = BuildStamp();
    const std::string builds =
        std::format("the journal was made by engine {} with KiCad {}; this build is engine {} with KiCad {}",
                    header.engineCommit, header.kicadPin, build.engineCommit, build.kicadPin);
    if (header.engineCommit != build.engineCommit || header.kicadPin != build.kicadPin) {
        Print(stderr, "note: " + builds + "\n");
    }
    kicad_sch::SchematicSession session(header);
    kicad_sch::ReplayOutcome outcome;
    try {
        outcome = session.Replay(given);
    } catch (...) {
        journal.Write(session.GetJournalConst()); // what the replay made up to the throw
        throw;
    }
    journal.Write(session.GetJournalConst());
    if (outcome.refusal) {
        PrintError(outcome.refusal->code, outcome.refusal->message + " (" + builds + ")");
        return 1;
    }
    Print(stdout, std::format("replayed: {} of {} entries, the same journal\n", outcome.entriesReplayed,
                              given.GetEntriesConst().size()));
    if (!line.newFolder.empty()) {
        SaveAndList(session, line.newFolder);
    }
    return 0;
}

// Runs the command while KiCad runs, then checks that no window was made. Returns the exit code.
int RunWithKicad(const CommandLine& line, int argc, char** argv)
{
    const kicad_sch::SchematicProgram program(argc, argv);
    int exitCode = 0;
    try {
        if (line.command == "netlist") {
            RunNetlist(line);
        } else if (line.command == "erc") {
            RunErcCommand(line);
        } else if (line.command == "run") {
            RunSession(line);
        } else if (line.command == "replay") {
            exitCode = ReplaySession(line);
        } else if (line.command == "readability") {
            RunReadability(line);
        } else if (line.command == "serve-pipe") {
            exitCode = kicad_sch::ServePipe(STDIN_FILENO, line.answerFd, BuildStamp());
        } else {
            RunSaveCopy(line);
        }
    } catch (const EngineException& error) {
        PrintError(perfboard::core::ToString(error.GetCode()), error.what());
        exitCode = 1;
    } catch (const std::exception& error) {
        PrintError("internal", error.what());
        exitCode = 1;
    }
    static_cast<void>(std::fflush(stdout));
    if (const std::size_t windows = kicad_sch::CountTopLevelWindows(); windows != 0) {
        PrintError("internal",
                   std::format("{} window(s) were opened; the worker must never open one", windows));
        exitCode = 1;
    }
    return exitCode;
}

} // namespace

int main(int argc, char** argv)
{
    // No exception may leave main (docs/CODING_STANDARD.md §3.3, Zone C). The kicad_sch library turns KiCad's
    // own errors into EngineException, so main needs no KiCad headers.
    try {
        std::optional<CommandLine> line =
            ParseCommandLine(std::span<char*>(argv, static_cast<std::size_t>(argc)));
        if (!line) {
            Print(stderr, k_usage);
            return 2;
        }
        if (line->command == "serve-pipe") { // before KiCad starts: nothing it prints reaches the answers
            line->answerFd = kicad_sch::TakeStdoutForAnswers();
        }
        return RunWithKicad(*line, argc, argv);
    } catch (const EngineException& error) {
        PrintError(perfboard::core::ToString(error.GetCode()), error.what());
    } catch (const std::exception& error) {
        PrintError("internal", error.what());
    } catch (...) {
        PrintError("internal", "unknown exception");
    }
    return 1;
}
