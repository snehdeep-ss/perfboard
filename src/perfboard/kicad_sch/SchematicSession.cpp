// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/SchematicSession.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/EmptyProject.hpp"
#include "perfboard/kicad_sch/SchematicEditor.hpp"
#include "perfboard/kicad_sch/SchematicErc.hpp"
#include "perfboard/kicad_sch/SchematicSessionDetail.hpp"
#include "perfboard/kicad_sch/SchematicSheets.hpp"
#include "perfboard/schematic/Digest.hpp"
#include "perfboard/schematic/NetlistCompare.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"
#include "perfboard/schematic/TransactionJson.hpp"

#include <format>
#include <fstream>
#include <functional>
#include <picosha2.h>
#include <sstream>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::kicad_sch {

namespace {

namespace fs = std::filesystem;
using schematic::JournalFacts;
using schematic::SchematicJournalEntry;
using schematic::SchErrorInfo;

std::string Sha256OfFile(const fs::path& file)
{
    const std::ifstream in(file, std::ios::binary);
    std::ostringstream bytes;
    bytes << in.rdbuf();
    if (!in || !bytes) {
        throw core::EngineException(core::ErrorCode::k_IoError, "can't read " + file.string());
    }
    return picosha2::hash256_hex_string(bytes.str());
}

// The sha256 of every .kicad_sch and .kicad_pro file under `folder`, by path relative to it.
std::map<std::string, std::string> HashProjectFiles(const fs::path& folder)
{
    std::map<std::string, std::string> hashes;
    std::error_code error;
    for (fs::recursive_directory_iterator entry(folder, error), end; !error && entry != end;
         entry.increment(error)) {
        const fs::path& path = entry->path();
        if (entry->is_regular_file() &&
            (path.extension() == ".kicad_sch" || path.extension() == ".kicad_pro")) {
            hashes.emplace(fs::relative(path, folder).generic_string(), Sha256OfFile(path));
        }
    }
    if (error) {
        throw core::EngineException(core::ErrorCode::k_IoError, "can't read the project's folder " +
                                                                    folder.string() + ": " + error.message());
    }
    return hashes;
}

} // namespace

namespace session_detail {

constexpr std::string_view k_replayHint =
    "the journal was made by another engine or KiCad version, or the replay is not exact: report it with the "
    "journal";

SchErrorInfo Differs(const std::uint64_t revision, const std::string& what)
{
    return SchErrorInfo{std::string(schematic::sch_error_code::k_replayDiffers),
                        std::format("revision {}: {}", revision, what), std::string(k_replayHint)};
}

SchErrorInfo ReadOnlyRefusal()
{
    return SchErrorInfo{
        std::string(schematic::sch_error_code::k_readOnlyProject),
        "the project was opened read only: it takes no change in this version",
        "start a new project to draw a design: an opened project is for reading, ERC and copies"};
}

} // namespace session_detail

using session_detail::ReadOnlyRefusal;

schematic::SchematicJournalHeader MakeNewProjectHeader(const SessionStamp& stamp)
{
    schematic::SchematicJournalHeader header;
    header.engineCommit = stamp.engineCommit;
    header.kicadPin = stamp.kicadPin;
    header.seed = k_editSeedBase;
    return header;
}

schematic::SchematicJournalHeader MakeOpenedProjectHeader(const std::filesystem::path& rootSheet,
                                                          const SessionStamp& stamp)
{
    if (!fs::is_regular_file(rootSheet)) {
        throw core::EngineException(core::ErrorCode::k_NotFound, "no such schematic: " + rootSheet.string());
    }
    schematic::SchematicJournalHeader header = MakeNewProjectHeader(stamp);
    const fs::path root = fs::absolute(rootSheet).lexically_normal();
    header.start.kind = schematic::JournalStart::Kind::k_Opened;
    header.start.path = root.string();
    header.start.filesSha256 = HashProjectFiles(root.parent_path());
    return header;
}

SchematicSession::SchematicSession(schematic::SchematicJournalHeader header) : m_journal(std::move(header))
{
    const schematic::SchematicJournalHeader& start = m_journal.GetHeaderConst();
    if (start.seed != k_editSeedBase) {
        throw core::EngineException(
            core::ErrorCode::k_InvalidArgument,
            std::format("the journal's seed is {}; this engine seeds KiCad's item IDs "
                        "from {}",
                        start.seed, k_editSeedBase));
    }
    switch (start.start.kind) {
    case schematic::JournalStart::Kind::k_Empty:
        Restart();
        m_startFacts = MakeFacts();
        break;
    case schematic::JournalStart::Kind::k_Opened: {
        const fs::path root(start.start.path);
        if (HashProjectFiles(root.parent_path()) != start.start.filesSha256) {
            throw core::EngineException(
                core::ErrorCode::k_Conflict,
                "the project's files are not the ones the journal names (their sha256 "
                "differ): " +
                    root.string());
        }
        m_loader = std::make_unique<SchematicLoader>(root);
        break;
    }
    }
}

SchematicSession::~SchematicSession() = default;

bool SchematicSession::IsReadOnly() const noexcept
{
    return m_journal.GetHeaderConst().start.kind == schematic::JournalStart::Kind::k_Opened;
}

const schematic::Design& SchematicSession::GetDesignConst() const
{
    PB_PRECONDITION(m_runner != nullptr, "SchematicSession: an opened project has no intended design");
    return m_runner->GetDesignConst();
}

void SchematicSession::CheckUsable() const
{
    if (m_isBroken) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "the schematic session could not rebuild its head from its journal and "
                                    "takes nothing more: replay the journal in a new worker");
    }
}

std::filesystem::path SchematicSession::NextScratchPath(const char* what)
{
    return m_scratch.GetPathConst() / std::format("{}-{}", what, ++m_scratchCount);
}

void SchematicSession::Restart()
{
    m_runner.reset();
    m_loader.reset(); // KiCad keeps one project: the old one goes before the new one is made
    if (!m_startFolder.empty()) {
        std::error_code error;
        fs::remove_all(m_startFolder, error); // a scratch folder: a leftover goes with the session's
    }
    m_startFolder = NextScratchPath("start");
    m_loader = std::make_unique<SchematicLoader>(MakeEmptyProject(m_startFolder, k_newProjectName));
    m_runner = std::make_unique<TransactionRunner>(*m_loader);
    m_runner->SetOverlapCheck(m_isOverlapChecked);
}

void SchematicSession::SetOverlapCheck(const bool isChecked)
{
    m_isOverlapChecked = isChecked;
    if (m_runner != nullptr) {
        m_runner->SetOverlapCheck(isChecked);
    }
}

JournalFacts SchematicSession::MakeFactsWithoutSheets() const
{
    PB_PRECONDITION(m_runner != nullptr, "SchematicSession: an opened project has no facts");
    JournalFacts facts;
    facts.layoutText = schematic::ToLayoutText(m_runner->GetLayoutConst());
    facts.designDigest = schematic::Digest(m_runner->GetDesignConst());
    facts.pushCount = m_runner->GetPushCount();
    return facts;
}

std::map<std::string, std::string> SchematicSession::HashSavedSheets()
{
    const fs::path folder = NextScratchPath("save");
    // The scratch save is removed on every path, a throw too (a leftover would go with the scratch folder).
    const auto remove = [&folder] {
        std::error_code error;
        fs::remove_all(folder, error);
    };
    std::map<std::string, std::string> hashes;
    try {
        if (m_saveHookForTest) {
            m_saveHookForTest();
        }
        const SavedCopy saved = SaveSchematicCopy(*m_loader, folder);
        for (const std::string& file : saved.files) {
            if (fs::path(file).extension() == ".kicad_sch") {
                hashes.emplace(file, Sha256OfFile(folder / file));
            }
        }
    } catch (...) {
        remove();
        throw;
    }
    remove();
    return hashes;
}

JournalFacts SchematicSession::MakeFacts()
{
    JournalFacts facts = MakeFactsWithoutSheets();
    facts.sheetsSha256 = HashSavedSheets();
    return facts;
}

const JournalFacts& SchematicSession::FactsOf(const std::uint64_t revision) const
{
    if (revision == 0) {
        return m_startFacts;
    }
    const JournalFacts* facts = m_journal.FindFactsPtrConst(revision);
    PB_ASSERT_ALWAYS(facts != nullptr, "SchematicSession::FactsOf: a revision above the head");
    return *facts;
}

schematic::TransactionReport
SchematicSession::PushGuarded(const std::function<schematic::TransactionReport()>& push)
{
    m_runner->SetEditHookForTest(m_editHookForTest);
    schematic::TransactionReport report;
    try {
        report = push();
    } catch (const core::EngineException& error) {
        m_runner->SetEditHookForTest({});
        // A user's own error (a symbol text KiCad can't read, ...) is found before anything is pushed: the
        // schematic is as it was, so it needs no rebuild. k_Internal may come after the push (B533's check,
        // and K8's guard on a re-layout, B886): the head is made again from the journal, then the error goes
        // on.
        if (error.GetCode() == core::ErrorCode::k_Internal) {
            RebuildHead();
        }
        throw;
    } catch (...) {
        m_runner->SetEditHookForTest({});
        RebuildHead(); // KiCad's own error, or the proof's: no telling what changed
        throw;
    }
    m_runner->SetEditHookForTest({});
    return report;
}

schematic::TransactionReport SchematicSession::Apply(const schematic::SchematicTransaction& transaction)
{
    CheckUsable();
    const std::uint64_t head = GetHeadRevision();
    schematic::TransactionReport report;
    if (IsReadOnly()) {
        report.revision = head;
        for (const schematic::SchOp& op : transaction.ops) {
            schematic::SchOpResult result;
            result.opId = op.opId;
            result.status = schematic::SchOpResult::Status::k_Skipped;
            report.results.push_back(std::move(result));
        }
        report.refusal = ReadOnlyRefusal();
        return report;
    }
    report = PushGuarded([&] { return m_runner->Run(transaction, head, ProofMode::k_Prove); });
    if (!report.isAccepted || report.revision == head) {
        return report; // refused, or nothing changed: no entry
    }
    // The push stayed: KiCad is at head + 1. If the facts can't be made (a save that fails: a full disk), the
    // journal stays at the head, so KiCad goes back to it too.
    try {
        SchematicJournalEntry entry;
        entry.kind = SchematicJournalEntry::Kind::k_Apply;
        entry.transaction = transaction;
        entry.results = report.results;
        entry.pwrFlags = report.pwrFlags;
        entry.after = MakeFacts();
        m_journal.Append(std::move(entry));
    } catch (...) {
        RebuildHead();
        throw;
    }
    return report;
}

} // namespace perfboard::kicad_sch
