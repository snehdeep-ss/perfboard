// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/TransactionRunner.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/SchematicSheets.hpp"
#include "perfboard/kicad_sch/SheetReadability.hpp"
#include "perfboard/schematic/PowerNets.hpp"
#include "perfboard/schematic/SchematicPlanner.hpp"
#include "perfboard/schematic/TidyLayout.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>

namespace perfboard::kicad_sch {

namespace {

using schematic::SchErrorInfo;
using schematic::SchOpResult;

constexpr std::size_t k_findingsInMessage = 3;

// A refused transaction applied nothing: an op the planner found valid is reported as skipped.
void MarkSkipped(std::vector<SchOpResult>& results)
{
    for (SchOpResult& result : results) {
        if (result.status == SchOpResult::Status::k_Ok) {
            result.status = SchOpResult::Status::k_Skipped;
        }
    }
}

std::optional<SchErrorInfo> FirstRejection(const std::vector<SchOpResult>& results)
{
    for (const SchOpResult& result : results) {
        if (result.status == SchOpResult::Status::k_Rejected && result.error) {
            return result.error;
        }
    }
    return std::nullopt;
}

SchErrorInfo ProofRefusal(const schematic::NetlistDiff& diff)
{
    std::string message =
        std::format("the drawing's netlist (KiCad's) differs from the intended design in {} "
                    "way(s); the drawing was taken back:",
                    diff.findings.size());
    for (std::size_t index = 0; index < diff.findings.size() && index < k_findingsInMessage; ++index) {
        message += " " + diff.findings[index].ToText() + ";";
    }
    message.pop_back();
    return SchErrorInfo{std::string(schematic::k_proofFailedCode), message,
                        "the engine's own drawing is wrong, not the transaction: report it with the "
                        "transaction; the findings name the nets"};
}

// T2.10 rule 2's guard refused the push: the points and the nets there.
SchErrorInfo WouldJoinRefusal(const std::vector<WouldJoin>& points)
{
    std::string message =
        std::format("KiCad would join nets at {} point(s) of the drawing (a point of 3 or more exits with no "
                    "junction); the drawing was taken back:",
                    points.size());
    for (std::size_t index = 0; index < points.size() && index < k_findingsInMessage; ++index) {
        const WouldJoin& point = points[index];
        std::string nets;
        for (const std::string& net : point.nets) {
            nets += (nets.empty() ? "" : ", ") + net;
        }
        message +=
            std::format(" at ({}, {}) nm on {}: {};", point.atNm.xNm, point.atNm.yNm,
                        point.sheet.empty() ? std::string("the root page") : "sheet " + point.sheet, nets);
    }
    message.pop_back();
    return SchErrorInfo{std::string(schematic::k_drawingWouldJoinCode), message,
                        "the engine's own drawing is wrong, not the change: report it with the design"};
}

// The refusal of a push that did not stay, or none.
std::optional<SchErrorInfo> RefusalOf(const EditResult& edit)
{
    if (!edit.wouldJoin.empty()) {
        return WouldJoinRefusal(edit.wouldJoin);
    }
    if (!edit.isProven) {
        return ProofRefusal(edit.diff);
    }
    return std::nullopt;
}

// The pages the edits touch, by the drawing's sheet name (a sheet symbol's is the root page).
std::vector<std::string> PagesOf(const std::vector<schematic::DrawEdit>& edits)
{
    std::set<std::string> pages;
    for (const schematic::DrawEdit& edit : edits) {
        pages.insert(edit.item.kind == schematic::DrawnKind::k_SheetSymbol ? std::string() : edit.item.sheet);
    }
    return {pages.begin(), pages.end()};
}

// The PWR_FLAGs the edits add, with their net and why (the planner's power nets).
std::vector<schematic::PwrFlagNote> FlagsAdded(const std::vector<schematic::DrawEdit>& edits,
                                               const std::vector<schematic::PowerNet>& powerNets)
{
    std::vector<schematic::PwrFlagNote> flags;
    for (const schematic::DrawEdit& edit : edits) {
        if (edit.action != schematic::DrawEdit::Action::k_Add ||
            edit.item.kind != schematic::DrawnKind::k_PwrFlag) {
            continue;
        }
        const schematic::PinRef pin{edit.item.owner, edit.item.pin};
        schematic::PwrFlagNote note{{}, pin, edit.item.reference, {}};
        for (const schematic::PowerNet& net : powerNets) {
            if (std::ranges::find(net.feedPins, pin) != net.feedPins.end()) {
                note.net = net.name;
                note.why = net.flagReason;
            }
        }
        flags.push_back(std::move(note));
    }
    return flags;
}

} // namespace

TransactionRunner::TransactionRunner(SchematicLoader& loader) : m_loader(loader), m_editor(loader)
{
    if (m_editor.HasAnyItem()) {
        throw core::EngineException(
            core::ErrorCode::k_InvalidArgument,
            "the schematic is not empty: part 1 draws only from nothing (the drawing's "
            "layout of an earlier session is kept by the journal from M8b-T7 on)");
    }
}

schematic::TransactionReport TransactionRunner::Run(const schematic::SchematicTransaction& transaction)
{
    return Run(transaction, m_revision, ProofMode::k_Prove);
}

schematic::TransactionReport TransactionRunner::Run(const schematic::SchematicTransaction& transaction,
                                                    const std::uint64_t headRevision, const ProofMode proof)
{
    const schematic::SymbolSource symbolSource =
        [this](const std::string& libId) -> std::optional<std::string> {
        const auto found = m_symbolTexts.find(libId);
        return found == m_symbolTexts.end() ? std::nullopt : std::optional<std::string>(found->second);
    };
    schematic::SchematicPlan plan =
        schematic::PlanSchematicTransaction(transaction, m_design, headRevision, symbolSource);
    schematic::TransactionReport report;
    report.revision = headRevision;
    report.results = plan.results;
    if (plan.transactionError) {
        report.refusal = plan.transactionError;
        return report;
    }
    if (!plan.HasChanges()) {
        report.refusal = FirstRejection(plan.results);
        report.isAccepted = !report.refusal.has_value();
        return report;
    }

    schematic::DrawResult drawn = schematic::DrawTransaction(m_layout, plan, m_symbolTexts);
    if (drawn.refusal) {
        report.refusal = std::move(drawn.refusal);
        MarkSkipped(report.results);
        return report;
    }
    if (m_editHookForTest) {
        m_editHookForTest(drawn.edits);
    }
    const EditResult edit =
        m_editor.Apply(drawn.edits, plan.designAfter, drawn.layoutAfter, PushChecks{proof});
    if (!edit.isProven) {
        report.refusal = RefusalOf(edit);
        report.findings = edit.diff.findings;
        MarkSkipped(report.results);
        return report;
    }

    Keep(plan, drawn, headRevision, report);
    return report;
}

void TransactionRunner::Keep(schematic::SchematicPlan& plan, schematic::DrawResult& drawn,
                             const std::uint64_t headRevision, schematic::TransactionReport& report)
{
    for (const schematic::SchChange& change : plan.changes) {
        if (const auto* add = std::get_if<schematic::AddSymbol>(&change.op)) {
            m_symbolTexts[add->symbolLibId] = add->symbolText;
        }
    }
    report.pwrFlags = FlagsAdded(drawn.edits, plan.powerNets);
    SetSheetPages(m_loader.GetSchematic(), m_layout, drawn.layoutAfter);
    report.pageNotes = schematic::GrownPageNotes(schematic::SheetPageNotes(drawn.sheetNotes));
    for (const schematic::LabelsRedrawn& redrawn : drawn.labelsRedrawn) {
        report.pageNotes.push_back(schematic::PageNote{schematic::PageNoteKind::k_LabelsRedrawn,
                                                       schematic::LabelsRedrawnNote(redrawn)});
    }
    // M8b2-T8f: a label teed off its own wire (T2.11 rule 5e) is a label the step drew again to make room for
    // it, so the same kind says it, in words of its own.
    for (const schematic::LabelTeed& teed : drawn.labelsTeed) {
        report.pageNotes.push_back(
            schematic::PageNote{schematic::PageNoteKind::k_LabelsRedrawn, schematic::LabelTeedNote(teed)});
    }
    m_design = std::move(plan.designAfter);
    m_layout = std::move(drawn.layoutAfter);
    m_revision = headRevision + 1;
    report.revision = m_revision;
    report.isAccepted = true;
    if (m_isOverlapChecked) {
        report.overlapPairs = CountKicadOverlaps(m_loader.GetSchematic(), m_design, PagesOf(drawn.edits));
    }
}

schematic::TransactionReport
TransactionRunner::RunWithLayout(const schematic::SchematicTransaction& transaction,
                                 const std::uint64_t headRevision,
                                 const schematic::SchematicLayout& layoutAfter)
{
    const schematic::SymbolSource symbolSource =
        [this](const std::string& libId) -> std::optional<std::string> {
        const auto found = m_symbolTexts.find(libId);
        return found == m_symbolTexts.end() ? std::nullopt : std::optional<std::string>(found->second);
    };
    schematic::SchematicPlan plan =
        schematic::PlanSchematicTransaction(transaction, m_design, headRevision, symbolSource);
    schematic::TransactionReport report;
    report.revision = headRevision;
    report.results = plan.results;
    if (plan.transactionError) {
        report.refusal = plan.transactionError;
        return report;
    }
    if (!plan.HasChanges()) {
        report.refusal = FirstRejection(plan.results);
        report.isAccepted = !report.refusal.has_value();
        return report;
    }
    schematic::SymbolTexts texts = m_symbolTexts;
    for (const schematic::SchChange& change : plan.changes) {
        if (const auto* add = std::get_if<schematic::AddSymbol>(&change.op)) {
            texts[add->symbolLibId] = add->symbolText;
        }
    }
    schematic::DrawResult drawn;
    drawn.layoutAfter = layoutAfter;
    drawn.edits = schematic::DiffLayouts(m_layout, layoutAfter, plan.designAfter, texts);
    const EditResult edit =
        m_editor.Apply(drawn.edits, plan.designAfter, drawn.layoutAfter, PushChecks{ProofMode::k_Skip});
    if (!edit.isProven) {
        report.refusal = RefusalOf(edit);
        MarkSkipped(report.results);
        return report;
    }
    Keep(plan, drawn, headRevision, report);
    return report;
}

schematic::TransactionReport TransactionRunner::DrawLayout(const schematic::DrawResult& laidOut,
                                                           const ProofMode proof)
{
    schematic::TransactionReport report;
    report.revision = m_revision;
    if (laidOut.refusal) {
        report.refusal = laidOut.refusal;
        return report;
    }
    // The edits from this runner's own layout, whatever the caller laid out on: the same as LayoutSheets'
    // when it was given GetLayoutConst().
    std::vector<schematic::DrawEdit> edits =
        schematic::DiffLayouts(m_layout, laidOut.layoutAfter, m_design, m_symbolTexts);
    if (m_editHookForTest) {
        m_editHookForTest(edits);
    }
    const EditResult edit = m_editor.Apply(edits, m_design, laidOut.layoutAfter, PushChecks{proof});
    if (!edit.isProven) {
        report.refusal = RefusalOf(edit);
        report.findings = edit.diff.findings;
        return report;
    }
    SetSheetPages(m_loader.GetSchematic(), m_layout, laidOut.layoutAfter);
    report.pageNotes = schematic::GrownPageNotes(schematic::SheetPageNotes(laidOut.sheetNotes));
    m_layout = laidOut.layoutAfter;
    report.isAccepted = true;
    if (m_isOverlapChecked) {
        report.overlapPairs = CountKicadOverlaps(m_loader.GetSchematic(), m_design, PagesOf(edits));
    }
    return report;
}

} // namespace perfboard::kicad_sch
