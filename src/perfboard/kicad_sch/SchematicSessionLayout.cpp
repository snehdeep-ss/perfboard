// License: GPL-3.0-or-later (links KiCad).
//
// The session's re-layout op (M8b2-T8, "tidy the whole sheet"; the lead's rules: T2.11 T8 of
// docs/plan/milestones/M8b2-readable-drawing.md): Layout and its replay step. Split from the other session
// files by meaning. See SchematicSession.hpp.

#include "perfboard/kicad_sch/SchematicSession.hpp"
#include "perfboard/kicad_sch/SchematicSessionDetail.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"
#include "perfboard/schematic/SchematicRelayout.hpp"

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::kicad_sch {

using schematic::SchematicJournalEntry;
using schematic::SchErrorInfo;
using session_detail::Differs;
using session_detail::ReadOnlyRefusal;

namespace {

// The op's one result (T2.11 T8 rule 5): skipped until the re-layout stays.
schematic::SchOpResult LayoutResult()
{
    schematic::SchOpResult result;
    result.opId = std::string(schematic::k_layoutOpId);
    result.status = schematic::SchOpResult::Status::k_Skipped;
    return result;
}

} // namespace

schematic::TransactionReport SchematicSession::Layout(const std::vector<std::string>& sheets)
{
    CheckUsable();
    const std::uint64_t head = GetHeadRevision();
    schematic::TransactionReport report;
    report.revision = head;
    report.results.push_back(LayoutResult());
    if (IsReadOnly()) {
        report.refusal = ReadOnlyRefusal();
        return report;
    }
    const schematic::Relayout relayout = schematic::RelayoutSheets(
        m_runner->GetLayoutConst(), m_runner->GetDesignConst(), m_runner->GetSymbolTextsConst(), sheets);
    if (relayout.drawn.refusal) {
        report.refusal = relayout.drawn.refusal;
        return report;
    }
    schematic::TransactionReport drawn = PushGuarded([&] { return m_runner->DrawLayout(relayout.drawn); });
    if (!drawn.isAccepted) {
        report.refusal = std::move(drawn.refusal);
        report.findings = std::move(drawn.findings);
        return report;
    }
    try {
        SchematicJournalEntry entry;
        entry.kind = SchematicJournalEntry::Kind::k_Layout;
        entry.sheets = relayout.requested;
        entry.after = MakeFacts();
        report.revision = m_journal.Append(std::move(entry));
    } catch (...) {
        RebuildHead(); // the push stayed but the facts could not be made: KiCad goes back to the head too
        throw;
    }
    report.isAccepted = true;
    report.results.front().status = schematic::SchOpResult::Status::k_Ok;
    report.results.front().notes.push_back(relayout.note);
    report.pageNotes = relayout.pageNotes;
    report.overlapPairs = drawn.overlapPairs;
    return report;
}

std::optional<SchErrorInfo> SchematicSession::ReplayLayout(const SchematicJournalEntry& entry,
                                                           const LayoutSource source)
{
    schematic::DrawResult laidOut;
    if (source == LayoutSource::k_FromJournal) {
        auto layout = schematic::ReadLayoutText(entry.after.layoutText);
        if (const auto* reason = std::get_if<std::string>(&layout)) {
            return Differs(entry.revision, "the journal's layout does not read: " + *reason);
        }
        laidOut.layoutAfter = std::get<schematic::SchematicLayout>(std::move(layout));
    } else {
        schematic::Relayout relayout =
            schematic::RelayoutSheets(m_runner->GetLayoutConst(), m_runner->GetDesignConst(),
                                      m_runner->GetSymbolTextsConst(), entry.sheets);
        laidOut = std::move(relayout.drawn);
    }
    const schematic::TransactionReport report = m_runner->DrawLayout(laidOut, ProofMode::k_Skip);
    if (!report.isAccepted) {
        const SchErrorInfo why = report.refusal.value_or(SchErrorInfo{});
        return Differs(entry.revision,
                       std::format("the re-layout was refused on replay: {}: {}", why.code, why.message));
    }
    return schematic::CheckReplayStep(entry.revision, entry.after, MakeFactsWithoutSheets(),
                                      schematic::SheetCheck::k_Skip);
}

std::optional<SchErrorInfo> SchematicSession::ReplayFromJournal(const std::uint64_t revision)
{
    const SchematicJournalEntry& entry = m_journal.GetEntriesConst()[revision - 1];
    if (entry.kind == SchematicJournalEntry::Kind::k_Layout) {
        return ReplayLayout(entry, LayoutSource::k_FromJournal);
    }
    schematic::TransactionReport report;
    return ReplayApply(entry, report, LayoutSource::k_FromJournal);
}

} // namespace perfboard::kicad_sch
