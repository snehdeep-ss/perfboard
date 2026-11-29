// What perfboard-scoped-drc-check judges beside the scoped check of each edit (M5-T9):
// - KeptTally: each edit's new, changed and resolved findings and the kept findings after it (the edit was
//   made through Apply or Undo with scoped_drc), judged by the full DRCs around it (KeptFindingsJudge.hpp).
// - PartsPass (B499): RunDrc by items, the check of parts named (Session::RunScopedDrc(const DrcScope&)),
//   judged by a full DRC with the judge's own JudgeScoped: about 20 seeded parts, every part that carries a
//   board edge or a keepout, and one refdes several parts share, each named by refdes, at load and after
//   each hostile edit. Per check: the full DRC's findings that name the parts (or their place view) equal
//   the answer's, every field; every answer's finding is in the full DRC; unconnected_items per net on the
//   parts' nets; every answer's finding names a part of the scope, an item of its place view, or is
//   unconnected on one of their nets; the answer's board-edge flag says whether a part carries an edge.
// - RefillTally (M5-T10, B614): each refill of every copper pour between the edits, judged by the full DRCs
//   around it: committed as its own REFILL revision, the pours fresh at it and its report's age before right,
//   the kept findings reset (a refill changes the fills, and through them which pads are joined); if they
//   still claim a base, they are judged against the full DRC after the refill (JudgeKeptFindings with no new,
//   changed or resolved finding), so a refill that forgot to reset them shows as drift wherever the refill
//   changed a finding. Every second refill is undone and redone too: the fingerprints exact, neither checked.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "KeptFindingsJudge.hpp"
#include "ScopedDrcJudge.hpp"
#include "ScopedDrcOracle.hpp"
#include "perfboard/kernel/FindingSet.hpp"
#include "perfboard/kernel/Session.hpp"

#include <cstdint>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <vector>

namespace perfboard::bench {

class KeptTally
{
public:
    // One checked edit: `edit` its check's findings (EditFindings), `judgement` JudgeKeptFindings'.
    void Add(const oracle::KeptJudgement& judgement, const kernel::EditFindings& found,
             const oracle::Edit& edit);

    // Drift, sum and list problems, and an edit whose check had no base (every edit here is checked).
    [[nodiscard]] std::int64_t Problems() const noexcept;
    [[nodiscard]] nlohmann::json Report() const;

private:
    std::int64_t m_edits = 0;
    std::int64_t m_noBase = 0;
    std::int64_t m_keptCompared = 0;
    std::int64_t m_listedCompared = 0;
    std::int64_t m_halfCoveredCompared = 0; // JudgeKeptFindings' halfCoveredCompared, summed
    std::int64_t m_refreshed = 0;
    std::int64_t m_new = 0;
    std::int64_t m_changed = 0;
    std::int64_t m_resolved = 0;
    std::int64_t m_excluded = 0; // of them, findings the board excludes (kept marked)
    std::int64_t m_unconnectedChanges = 0;
    std::int64_t m_notKnownBefore = 0;
    std::int64_t m_madeStale = 0;
    std::int64_t m_drift = 0;
    std::int64_t m_netDrift = 0;
    std::int64_t m_sumProblems = 0;
    std::int64_t m_listProblems = 0;
    nlohmann::json m_samples = nlohmann::json::array();
    std::set<std::string> m_sampleKinds; // AddLines': one sample per kind
};

// One refill, as RefillTally judges it. The pointers are never null.
struct RefillStep
{
    const kernel::ApplyResult* refilled = nullptr;  // the refill's answer
    kernel::PourAge poursBefore;                    // the session's before it
    const kernel::FindingSet* keptBefore = nullptr; // the kept findings just before it
    const kernel::FindingSet* keptAfter = nullptr;  // and just after it
    const oracle::DrcResult* fullBefore = nullptr;  // full DRCs of the board before and after it
    const oracle::DrcResult* fullAfter = nullptr;
    bool isUndone = false;                 // it was undone and redone too
    std::vector<std::string> undoProblems; // what the undo and redo got wrong
};

class RefillTally
{
public:
    void Add(const RefillStep& step, const std::set<std::string>& pourIds);

    // A refill not committed or with no report, pours not fresh after it or a wrong age before it, kept
    // findings that still claim a base (B614) and their drift, undo and redo problems.
    [[nodiscard]] std::int64_t Problems() const noexcept;
    [[nodiscard]] nlohmann::json Report() const;

private:
    void AddProblem(const std::string& problem);

    std::int64_t m_refills = 0;
    std::int64_t m_undone = 0;
    std::int64_t m_zoneLayersChanged = 0;
    std::int64_t m_findingChanges = 0; // the full DRCs' changes across the refills (pours left out)
    std::int64_t m_netChanges = 0;     // and the nets whose unconnected count they changed
    std::int64_t m_keptWithBase = 0;   // refills after which the kept findings still claimed a base
    std::int64_t m_keptCompared = 0;
    std::int64_t m_drift = 0;
    std::int64_t m_problems = 0;
    nlohmann::json m_samples = nlohmann::json::array();
};

class PartsPass
{
public:
    // Picks the parts once, for the board as loaded (seed: which ~20 parts).
    PartsPass(const kernel::Session& session, std::uint64_t seed);

    // Every picked part's check, judged by `full` (a full DRC of the board as it is now). `when` names the
    // moment for the samples ("load", or the edit).
    void CheckAll(kernel::Session& session, const oracle::DrcResult& full, const std::string& when);

    [[nodiscard]] std::int64_t Problems() const noexcept;
    [[nodiscard]] nlohmann::json Report() const;

private:
    void CheckOne(kernel::Session& session, const std::string& refdes, const oracle::DrcResult& full,
                  const std::string& when);
    void AddProblem(const std::string& when, const std::string& refdes, const std::string& problem);

    std::vector<std::string> m_refdes;      // the scopes, each a refdes, sorted
    std::string m_sharedRefdes;             // one refdes several parts share, if the board has one
    std::int64_t m_edgeScopes = 0;          // scopes with a part that carries a board edge
    std::int64_t m_keepoutScopes = 0;       // scopes with a part that carries a keepout
    std::int64_t m_unnamedSpecialParts = 0; // edge or keepout parts with no refdes: not checked, counted
    std::int64_t m_rounds = 0;
    std::int64_t m_checks = 0;
    std::int64_t m_compared = 0;
    std::int64_t m_outsideCompared = 0;
    std::int64_t m_netsCompared = 0;
    std::int64_t m_problems = 0;
    oracle::CountByName m_comparedByType;
    nlohmann::json m_samples = nlohmann::json::array();
};

} // namespace perfboard::bench
