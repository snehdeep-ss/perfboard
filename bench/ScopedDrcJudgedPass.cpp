// License: GPL-3.0-or-later (links KiCad).

#include "ScopedDrcJudgedPass.hpp"

#include "KeptFindingsJudge.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kernel/FindingSet.hpp"

#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::bench {

namespace {

using nlohmann::json;
using oracle::DrcResult;
using oracle::Edit;
using Session = kernel::Session;
using kicad::ScopedDrcResult;

// The check an edit's Apply or Undo carries. Its absence or a KiCad failure stops the run.
const kernel::EditCheck& CheckOf(const kernel::ApplyResult& applied, const Edit& edit)
{
    if (!applied.check) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "no check came with " + oracle::Describe(edit));
    }
    const kernel::EditCheck& check = applied.check.value();
    if (!check.scoped.drc.failure.empty()) {
        throw core::EngineException(core::ErrorCode::k_Internal, "scoped DRC failed after " +
                                                                     oracle::Describe(edit) + ": " +
                                                                     check.scoped.drc.failure);
    }
    return check;
}

} // namespace

DrcResult FullDrc(Session& session, const Session::FindingBase base)
{
    DrcResult result = session.RunDrc(base);
    if (!result.failure.empty()) {
        throw core::EngineException(core::ErrorCode::k_Internal, "full DRC failed: " + result.failure);
    }
    return result;
}

void SaveCopyIfAsked(Session& session, const ScopedDrcCheckOptions& options, json& report)
{
    if (!options.saveCopy.empty()) {
        session.SaveCopy(options.saveCopy);
        report["saved_copy"] = options.saveCopy.string();
    }
}

JudgedPass::JudgedPass(Session& session, const bool isChecked, const std::uint64_t seed)
    : m_session(&session), m_isChecked(isChecked),
      m_last(isChecked ? FullDrc(session, Session::FindingBase::k_Renew) : DrcResult{}),
      m_firstFullDrcMs(m_last.durationMs), m_parts(session, seed)
{
    if (m_isChecked) {
        m_parts.CheckAll(session, m_last, "load");
    }
}

void JudgedPass::Run(const Edit& edit, const bool isPlanted)
{
    ++m_kinds[std::string(oracle::EditKindName(edit.kind))];
    ++m_edits;
    if (!m_isChecked) {
        static_cast<void>(oracle::ApplyEdit(*m_session, edit));
        return;
    }
    const kernel::FindingSet keptBefore = m_session->GetFindingsConst();
    const kernel::ApplyResult applied = oracle::ApplyEdit(*m_session, edit, true);
    const kernel::EditCheck& check = CheckOf(applied, edit);
    const ScopedDrcResult& scoped = check.scoped;
    DrcResult after = FullDrc(*m_session, Session::FindingBase::k_Keep);
    const oracle::EditScope scope = oracle::ScopeOf(*m_session, oracle::RefdesOf(edit), scoped);
    const std::set<std::string>& pourIds = m_session->GetPourIdsConst();
    m_tally.AddClaims(m_claims.Check(scoped, oracle::IsEdgeEdit(edit, m_session->GetEdgePartIdsConst())),
                      edit);
    m_tally.AddJudgement(oracle::JudgeScoped(*m_session, scope, scoped, after), edit, scoped, after, pourIds);
    m_tally.AddSorting(oracle::SortChanges(m_last, after, scope, scoped, pourIds), edit, scoped);
    m_kept.Add(oracle::JudgeKeptFindings(keptBefore, check.findings, m_session->GetFindingsConst(), m_last,
                                         after, pourIds, oracle::NotCheckedTypes(scoped)),
               check.findings, edit);
    if (isPlanted || edit.kind == oracle::EditKind::k_Jump || edit.kind == oracle::EditKind::k_Flip) {
        m_parts.CheckAll(*m_session, after, oracle::Describe(edit));
    }
    m_last = std::move(after);
}

void JudgedPass::Refill(oracle::EditMaker& maker)
{
    maker.ForgetLast(); // an undo of the last edit would now go back over the refill
    if (!m_isChecked) {
        if (!m_session->Refill("check: refill", std::nullopt).isCommitted) {
            throw core::EngineException(core::ErrorCode::k_Internal, "the speed pass's refill was refused");
        }
        return;
    }
    const kernel::PourAge poursBefore = m_session->GetPourAgeConst();
    const kernel::FindingSet keptBefore = m_session->GetFindingsConst();
    const std::uint64_t before = m_session->GetHeadRevision();
    const kicad::BoardFingerprint atBefore = m_session->ComputeFingerprint();
    const kernel::ApplyResult refilled = m_session->Refill("check: refill", std::nullopt);
    const kernel::FindingSet keptAfter = m_session->GetFindingsConst();
    const bool isUndone = refilled.isCommitted && m_refills++ % 2 == 1;
    std::vector<std::string> undoProblems;
    if (isUndone) {
        undoProblems = UndoAndRedo(before, atBefore, refilled.newRevision);
    }
    DrcResult after = FullDrc(*m_session, Session::FindingBase::k_Renew); // also the next edits' base
    m_refillTally.Add({.refilled = &refilled,
                       .poursBefore = poursBefore,
                       .keptBefore = &keptBefore,
                       .keptAfter = &keptAfter,
                       .fullBefore = &m_last,
                       .fullAfter = &after,
                       .isUndone = isUndone,
                       .undoProblems = std::move(undoProblems)},
                      m_session->GetPourIdsConst());
    m_last = std::move(after);
}

std::int64_t JudgedPass::Problems() const noexcept
{
    return m_tally.Problems() + m_kept.Problems() + m_parts.Problems() + m_refillTally.Problems();
}

json JudgedPass::Report() const
{
    if (!m_isChecked) {
        return {{"problems", 0}, {"kinds", m_kinds}, {"is_checked", false}};
    }
    json report = m_tally.Report();
    const bool isEmpty = m_tally.Judged() != m_edits || m_tally.FindingsCompared() == 0;
    report["is_empty"] = isEmpty;
    report["kept"] = m_kept.Report();
    report["parts"] = m_parts.Report();
    report["refills"] = m_refillTally.Report();
    report["problems"] = Problems() + (isEmpty ? 1 : 0);
    report["kinds"] = m_kinds;
    report["is_checked"] = true;
    // B609: what one full DRC right after the board opened cost here (a shared machine's time, not a
    // result: the price of giving the first checked edit a base).
    report["first_full_drc_ms"] = m_firstFullDrcMs;
    return report;
}

std::vector<std::string> JudgedPass::UndoAndRedo(const std::uint64_t before,
                                                 const kicad::BoardFingerprint& atBefore,
                                                 const std::uint64_t filled)
{
    std::vector<std::string> problems;
    const kicad::BoardFingerprint atFill = m_session->ComputeFingerprint();
    kernel::CheckPolicy checks;
    checks.scopedDrc = true;
    for (const auto& [to, wanted] : {std::pair{before, atBefore}, std::pair{filled, atFill}}) {
        const kernel::ApplyResult undone = m_session->Undo(to, "check: undo or redo of the refill", checks);
        if (!undone.isCommitted || undone.routingMismatches != 0 || undone.netsNotRestored != 0 ||
            !(m_session->ComputeFingerprint() == wanted)) {
            problems.emplace_back("the undo to revision " + std::to_string(to) +
                                  " did not give that revision's board exactly");
        }
        if (undone.check.has_value() || undone.whyNotChecked.empty()) {
            problems.emplace_back("an undo over a refill came with a check, or didn't say why not");
        }
    }
    const kernel::PourAge& pours = m_session->GetPourAgeConst();
    if (pours.IsStale() || pours.filledAtRevision != filled) {
        problems.emplace_back("the pours are not fresh at the refill's revision after its redo");
    }
    return problems;
}

} // namespace perfboard::bench
