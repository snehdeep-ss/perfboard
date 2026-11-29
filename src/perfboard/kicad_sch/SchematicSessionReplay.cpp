// License: GPL-3.0-or-later (links KiCad).
//
// The session's undo and replay (split from SchematicSession.cpp by meaning, BACKLOG B884, M8b2-T7): a step
// replayed (its layout drawn again, or since M8b2-T7 taken from the journal: T2.11 T7 rule 8), a rebuild to a
// revision, the head rebuilt, UndoTo and Replay. A layout entry's step is in SchematicSessionLayout.cpp
// (M8b2-T8). See SchematicSession.hpp.

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/SchematicSession.hpp"
#include "perfboard/kicad_sch/SchematicSessionDetail.hpp"
#include "perfboard/schematic/NetlistCompare.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"

#include <format>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::kicad_sch {

using schematic::JournalFacts;
using schematic::SchematicJournalEntry;
using schematic::SchErrorInfo;
using session_detail::Differs;
using session_detail::ReadOnlyRefusal;

std::optional<SchErrorInfo> SchematicSession::ReplayApply(const SchematicJournalEntry& entry,
                                                          schematic::TransactionReport& report,
                                                          const LayoutSource source)
{
    if (source == LayoutSource::k_FromJournal) {
        auto layout = schematic::ReadLayoutText(entry.after.layoutText);
        if (const auto* reason = std::get_if<std::string>(&layout)) {
            return Differs(entry.revision, "the journal's layout does not read: " + *reason);
        }
        report = m_runner->RunWithLayout(entry.transaction, entry.revision - 1,
                                         std::get<schematic::SchematicLayout>(layout));
    } else {
        report = m_runner->Run(entry.transaction, entry.revision - 1, ProofMode::k_Skip);
    }
    if (!report.isAccepted || report.revision != entry.revision) {
        return Differs(entry.revision, report.refusal
                                           ? std::format("the transaction was refused on replay: {}: {}",
                                                         report.refusal->code, report.refusal->message)
                                           : std::string("the transaction changed nothing on replay"));
    }
    if (report.results != entry.results || report.pwrFlags != entry.pwrFlags) {
        return Differs(entry.revision, "the ops' results or the PWR_FLAGs added differ from the journal's");
    }
    return schematic::CheckReplayStep(entry.revision, entry.after, MakeFactsWithoutSheets(),
                                      schematic::SheetCheck::k_Skip);
}

std::optional<SchErrorInfo> SchematicSession::Rebuild(const std::uint64_t targetRevision,
                                                      const JournalFacts& target)
{
    const std::vector<std::uint64_t> plan = schematic::MakeReplayPlan(m_journal, targetRevision);
    Restart();
    for (const std::uint64_t revision : plan) {
        if (std::optional<SchErrorInfo> difference = ReplayFromJournal(revision)) {
            return difference;
        }
    }
    if (const schematic::NetlistDiff proof = m_runner->Prove(); !proof.IsEqual()) {
        return Differs(targetRevision, "the proof after the replay differs: " + proof.ToText());
    }
    return schematic::CheckReplayStep(targetRevision, target, MakeFacts(), schematic::SheetCheck::k_Compare);
}

void SchematicSession::RebuildHead()
{
    m_runner.reset(); // nothing of the old state is used again, whatever happens below
    try {
        const std::uint64_t head = GetHeadRevision();
        if (const std::optional<SchErrorInfo> difference = Rebuild(head, FactsOf(head))) {
            throw core::EngineException(
                core::ErrorCode::k_Internal,
                "the schematic session could not rebuild its head from its journal: " + difference->message);
        }
    } catch (...) {
        m_isBroken = true;
        throw;
    }
}

schematic::UndoReport SchematicSession::UndoTo(const std::uint64_t revision)
{
    CheckUsable();
    const std::uint64_t head = GetHeadRevision();
    schematic::UndoReport report{false, revision, head, std::nullopt};
    if (IsReadOnly()) {
        report.refusal = ReadOnlyRefusal();
        return report;
    }
    if (revision > head) {
        report.refusal =
            SchErrorInfo{std::string(schematic::sch_error_code::k_unknownRevision),
                         std::format("revision {} doesn't exist; the head is {}", revision, head),
                         "undo to a revision between 0 and the head"};
        return report;
    }
    if (revision == head) {
        report.refusal =
            SchErrorInfo{std::string(schematic::sch_error_code::k_nothingToUndo),
                         std::format("the schematic is at revision {} already", revision), "nothing to do"};
        return report;
    }
    std::optional<SchErrorInfo> difference;
    try {
        difference = Rebuild(revision, FactsOf(revision));
    } catch (...) {
        RebuildHead(); // the replay threw half way: the head is made again, then the error goes on
        throw;
    }
    if (difference) {
        report.refusal = std::move(difference);
        RebuildHead();
        return report;
    }
    SchematicJournalEntry entry;
    entry.kind = SchematicJournalEntry::Kind::k_UndoTo;
    entry.undoTo = revision;
    entry.after = FactsOf(revision); // a copy: equal to the replay's, sheets and all (checked above)
    report.revision = m_journal.Append(std::move(entry));
    report.isDone = true;
    return report;
}

ReplayOutcome SchematicSession::Replay(const schematic::SchematicJournal& journal)
{
    CheckUsable();
    PB_PRECONDITION(GetHeadRevision() == 0 && journal.GetHeaderConst() == m_journal.GetHeaderConst(),
                    "SchematicSession::Replay: the session must be new and made from the journal's header");
    ReplayOutcome outcome;
    for (const SchematicJournalEntry& entry : journal.GetEntriesConst()) {
        std::optional<SchErrorInfo> difference;
        if (IsReadOnly()) {
            difference =
                Differs(entry.revision, "an opened project takes no change, but the journal has one");
        } else if (entry.kind == SchematicJournalEntry::Kind::k_Apply) {
            schematic::TransactionReport report;
            difference = ReplayApply(entry, report, LayoutSource::k_DrawAgain);
            if (!difference) {
                SchematicJournalEntry ours;
                ours.kind = SchematicJournalEntry::Kind::k_Apply;
                ours.transaction = entry.transaction;
                ours.results = report.results;
                ours.pwrFlags = report.pwrFlags;
                ours.after = MakeFacts();
                m_journal.Append(std::move(ours));
            }
        } else if (entry.kind == SchematicJournalEntry::Kind::k_Layout) {
            difference = ReplayLayout(entry, LayoutSource::k_DrawAgain);
            if (!difference) {
                SchematicJournalEntry ours;
                ours.kind = SchematicJournalEntry::Kind::k_Layout;
                ours.sheets = entry.sheets;
                ours.after = MakeFacts();
                m_journal.Append(std::move(ours));
            }
        } else {
            const schematic::UndoReport undo = UndoTo(entry.undoTo);
            if (!undo.isDone) {
                const SchErrorInfo why = undo.refusal.value_or(SchErrorInfo{});
                difference =
                    Differs(entry.revision, std::format("the undo to {} was refused on replay: {}: {}",
                                                        entry.undoTo, why.code, why.message));
            }
        }
        if (!difference &&
            schematic::ToJournalLine(m_journal.GetEntriesConst().back()) != schematic::ToJournalLine(entry)) {
            difference =
                Differs(entry.revision,
                        schematic::FindFactsDifference(entry.after, m_journal.GetEntriesConst().back().after,
                                                       schematic::SheetCheck::k_Compare)
                            .value_or("the journal line differs"));
        }
        if (difference) {
            outcome.refusal = std::move(difference);
            return outcome;
        }
        ++outcome.entriesReplayed;
    }
    if (m_runner != nullptr && outcome.entriesReplayed > 0) {
        if (const schematic::NetlistDiff proof = m_runner->Prove(); !proof.IsEqual()) {
            outcome.refusal = Differs(GetHeadRevision(), "the proof at the end differs: " + proof.ToText());
        }
    }
    return outcome;
}

} // namespace perfboard::kicad_sch
