// KeptFindingsJudge (M5-T9): an edit's new, changed and resolved findings (kernel::FindingSet, through an
// Apply or Undo with scoped_drc) judged by the full DRC before and after the edit. Shared by the kernel tests
// and perfboard-scoped-drc-check, so both judge with one code.
//
// Per edit, on the covered types (those every check since the last full DRC looked at; never
// unconnected_items, which is per net), findings that name a pour left out:
// - drift (P3): the kept findings after the edit equal the full DRC's after it, line for line (FindingLine:
//   every field but the place of the two silk types); the kept unconnected counts equal the full DRC's on
//   every net;
// - the sum: the kept findings before, less the resolved ones and the old form of the changed ones, plus the
//   new and changed ones, are the kept findings after;
// - the lists: new, changed and resolved equal what the two full DRCs say appeared, changed and went away
//   (a silk finding whose place alone moved is no change), each with its excluded mark; the per-net
//   unconnected changes equal the full DRCs' on the touched nets;
// - the types this edit's check looked at but an earlier one didn't (after a moved board edge, say): their
//   resolved and changed findings are the full DRCs', none is called new, every truly new one is "not known
//   before" or a stale one found again, and no stale finding is ever resolved.
//
// No KiCad types here.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "ScopedDrcJudge.hpp"
#include "perfboard/kernel/FindingSet.hpp"

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace perfboard::oracle {

struct KeptJudgement
{
    std::int64_t keptCompared = 0;   // kept findings (covered types) compared with the full DRC after
    std::int64_t listedCompared = 0; // new, changed and resolved findings compared with the full DRCs
    // The full DRCs' changes of types this edit's check looked at but an earlier one didn't
    // (JudgeHalfCovered)
    std::int64_t halfCoveredCompared = 0;
    std::vector<std::string> drift;        // "kept only: ..." or "full only: ...", sorted
    std::vector<std::string> netDrift;     // "NET kept a, full b"
    std::vector<std::string> sumProblems;  // lines the sum gets wrong
    std::vector<std::string> listProblems; // "new: ... (not in the full DRC's)" and the like, sorted

    [[nodiscard]] std::int64_t Problems() const noexcept
    {
        return static_cast<std::int64_t>(drift.size() + netDrift.size() + sumProblems.size() +
                                         listProblems.size());
    }
};

// `before` and `after`: the session's kept findings just before and after the edit (copies); `edit`: what the
// edit's check said (ApplyResult::check->findings, with a base); `fullBefore`, `fullAfter`: full DRCs of the
// board around the edit, made without renewing the kept findings (Session::FindingBase::k_Keep);
// `notCheckedNow`: the types this edit's check listed as not checked.
[[nodiscard]] KeptJudgement
JudgeKeptFindings(const kernel::FindingSet& before, const kernel::EditFindings& edit,
                  const kernel::FindingSet& after, const DrcResult& fullBefore, const DrcResult& fullAfter,
                  const std::set<std::string>& pourIds, const std::set<std::string>& notCheckedNow);

// The types a scoped answer lists as not checked, as JudgeKeptFindings takes them.
[[nodiscard]] std::set<std::string> NotCheckedTypes(const kicad::ScopedDrcResult& scoped);

} // namespace perfboard::oracle
