// License: GPL-3.0-or-later (links KiCad).

#include "ScopedDrcExtraPasses.hpp"

#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardEditor.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::bench {

namespace {

using nlohmann::json;

constexpr std::size_t k_maxSamples = 8;
constexpr std::size_t k_seededParts = 20;

void AddSample(json& samples, json sample)
{
    if (samples.size() < k_maxSamples) {
        samples.push_back(std::move(sample));
    }
}

// The kept findings' problems, one sample of each kind (what went wrong and the finding's type, the text up
// to the type's end), so a common kind can't hide a rare one.
void AddLines(json& samples, std::set<std::string>& kinds, const oracle::Edit& edit,
              const std::vector<std::string>& lines)
{
    constexpr std::size_t k_maxKinds = 24;
    for (const std::string& line : lines) {
        const std::string kind = line.substr(0, line.find(" | "));
        if (kinds.size() < k_maxKinds && kinds.insert(kind).second) {
            samples.push_back({{"edit", oracle::Describe(edit)}, {"problem", line}});
        }
    }
}

std::int64_t Count(const std::vector<std::string>& lines)
{
    return static_cast<std::int64_t>(lines.size());
}

std::int64_t ExcludedIn(const std::vector<kernel::Finding>& findings)
{
    return std::ranges::count_if(findings, [](const kernel::Finding& finding) { return finding.isExcluded; });
}

} // namespace

void KeptTally::Add(const oracle::KeptJudgement& judgement, const kernel::EditFindings& found,
                    const oracle::Edit& edit)
{
    ++m_edits;
    if (!found.hasBase) {
        ++m_noBase;
        AddSample(m_samples, {{"edit", oracle::Describe(edit)}, {"problem", "the check had no base"}});
    }
    m_keptCompared += judgement.keptCompared;
    m_listedCompared += judgement.listedCompared;
    m_halfCoveredCompared += judgement.halfCoveredCompared;
    m_refreshed += found.refreshed;
    m_new += static_cast<std::int64_t>(found.appeared.size());
    m_changed += static_cast<std::int64_t>(found.changed.size());
    m_resolved += static_cast<std::int64_t>(found.resolved.size());
    m_excluded += ExcludedIn(found.appeared) + ExcludedIn(found.changed) + ExcludedIn(found.resolved);
    m_unconnectedChanges += static_cast<std::int64_t>(found.unconnected.size());
    m_notKnownBefore += found.notKnownBefore;
    m_madeStale += found.madeStale;
    m_drift += Count(judgement.drift);
    m_netDrift += Count(judgement.netDrift);
    m_sumProblems += Count(judgement.sumProblems);
    m_listProblems += Count(judgement.listProblems);
    for (const std::vector<std::string>* lines :
         {&judgement.drift, &judgement.netDrift, &judgement.sumProblems, &judgement.listProblems}) {
        AddLines(m_samples, m_sampleKinds, edit, *lines);
    }
}

std::int64_t KeptTally::Problems() const noexcept
{
    return m_noBase + m_drift + m_netDrift + m_sumProblems + m_listProblems;
}

json KeptTally::Report() const
{
    return {{"edits", m_edits},
            {"no_base", m_noBase},
            {"kept_compared", m_keptCompared},
            {"listed_compared", m_listedCompared},
            {"half_covered_compared", m_halfCoveredCompared},
            {"refreshed", m_refreshed},
            {"new", m_new},
            {"changed", m_changed},
            {"resolved", m_resolved},
            {"excluded_among_them", m_excluded},
            {"unconnected_changes", m_unconnectedChanges},
            {"not_known_before", m_notKnownBefore},
            {"made_stale", m_madeStale},
            {"drift", m_drift},
            {"net_drift", m_netDrift},
            {"sum_problems", m_sumProblems},
            {"list_problems", m_listProblems},
            {"samples", m_samples},
            {"problems", Problems()}};
}

namespace {

// A full DRC's findings with no pour in them and no unconnected_items (counted per net instead: KiCad names
// other pairs from run to run, B284).
std::vector<oracle::Finding> Comparable(const oracle::DrcResult& full, const std::set<std::string>& pourIds)
{
    std::vector<oracle::Finding> kept = oracle::WithoutPours(full.violations, pourIds);
    std::erase_if(kept, [](const oracle::Finding& finding) { return finding.type == "unconnected_items"; });
    return kept;
}

} // namespace

void RefillTally::AddProblem(const std::string& problem)
{
    ++m_problems;
    AddSample(m_samples, {{"refill", m_refills}, {"problem", problem}});
}

void RefillTally::Add(const RefillStep& step, const std::set<std::string>& pourIds)
{
    ++m_refills;
    m_undone += step.isUndone ? 1 : 0;
    const kernel::ApplyResult& refilled = *step.refilled;
    if (!refilled.isCommitted || !refilled.refill) {
        AddProblem("the refill was not committed, or came with no report");
        return;
    }
    m_zoneLayersChanged += refilled.refill->zoneLayersChanged;
    if (refilled.pours.IsStale() || refilled.pours.filledAtRevision != refilled.newRevision) {
        AddProblem("the pours are not fresh at the refill's revision");
    }
    if (!(refilled.refill->poursBefore == step.poursBefore)) {
        AddProblem("the report's age of the pours before it is not the session's");
    }
    // What the refill changed, as the full DRCs see it: a kept base would have had to follow all of it.
    m_findingChanges += static_cast<std::int64_t>(
        oracle::DiffFindings(Comparable(*step.fullBefore, pourIds), Comparable(*step.fullAfter, pourIds))
            .size());
    const oracle::CountByName netsBefore = oracle::UnconnectedPerNet(step.fullBefore->violations);
    const oracle::CountByName netsAfter = oracle::UnconnectedPerNet(step.fullAfter->violations);
    std::set<std::string> nets;
    for (const oracle::CountByName* counts : {&netsBefore, &netsAfter}) {
        for (const auto& entry : *counts) {
            nets.insert(entry.first);
        }
    }
    const auto count = [](const oracle::CountByName& counts, const std::string& net) {
        const auto found = counts.find(net);
        return found == counts.end() ? std::int64_t{0} : found->second;
    };
    for (const std::string& net : nets) {
        m_netChanges += count(netsBefore, net) == count(netsAfter, net) ? 0 : 1;
    }
    // B614: the kept findings must be reset. If they still claim a base, judge them as an edit with no new,
    // changed or resolved finding: wherever the refill changed a finding, that is drift.
    if (step.keptAfter->HasBase()) {
        ++m_keptWithBase;
        AddProblem("the kept findings still claim a base after the refill (B614)");
        kernel::EditFindings none;
        none.hasBase = true;
        none.baseRevision = step.keptBefore->GetBaseRevision();
        const oracle::KeptJudgement judgement = oracle::JudgeKeptFindings(
            *step.keptBefore, none, *step.keptAfter, *step.fullBefore, *step.fullAfter, pourIds, {});
        m_keptCompared += judgement.keptCompared;
        m_drift += judgement.Problems();
        for (const std::vector<std::string>* lines :
             {&judgement.drift, &judgement.netDrift, &judgement.sumProblems, &judgement.listProblems}) {
            for (const std::string& line : *lines) {
                AddProblem("kept after the refill: " + line);
            }
        }
    }
    for (const std::string& problem : step.undoProblems) {
        AddProblem(problem);
    }
}

std::int64_t RefillTally::Problems() const noexcept
{
    return m_problems;
}

json RefillTally::Report() const
{
    return {{"refills", m_refills},
            {"undone_and_redone", m_undone},
            {"zone_layers_changed", m_zoneLayersChanged},
            {"full_drc_changes", m_findingChanges},
            {"unconnected_nets_changed", m_netChanges},
            {"kept_with_base", m_keptWithBase},
            {"kept_compared", m_keptCompared},
            {"drift", m_drift},
            {"samples", m_samples},
            {"problems", Problems()}};
}

PartsPass::PartsPass(const kernel::Session& session, const std::uint64_t seed)
{
    const std::vector<kicad::FootprintInfo> parts = session.ListFootprints(); // sorted by ID
    std::map<std::string, std::int64_t> uses;
    std::map<std::string, std::string> refdesOf;
    for (const kicad::FootprintInfo& part : parts) {
        ++uses[part.refdes];
        refdesOf[part.id] = part.refdes;
    }
    std::set<std::string> picked;
    std::mt19937_64 generator(seed);
    for (std::size_t tries = 0;
         picked.size() < std::min(k_seededParts, parts.size()) && tries < 10 * k_seededParts; ++tries) {
        const std::string& refdes = parts[generator() % parts.size()].refdes;
        if (!refdes.empty() && std::cmp_less_equal(uses[refdes], kernel::Session::k_maxScopeParts)) {
            picked.insert(refdes);
        }
    }
    const auto addAll = [&](const std::set<std::string>& ids, std::int64_t& scopes) {
        for (const std::string& id : ids) {
            if (const std::string& refdes = refdesOf[id]; !refdes.empty()) {
                picked.insert(refdes);
                ++scopes;
            } else {
                ++m_unnamedSpecialParts; // a part with no refdes can't be named by one: counted, not checked
            }
        }
    };
    addAll(session.GetEdgePartIdsConst(), m_edgeScopes);
    addAll(session.GetKeepoutPartIdsConst(), m_keepoutScopes);
    for (const auto& [refdes, count] : uses) {
        if (!refdes.empty() && count > 1 && std::cmp_less_equal(count, kernel::Session::k_maxScopeParts)) {
            m_sharedRefdes = refdes;
            picked.insert(refdes);
            break;
        }
    }
    m_refdes.assign(picked.begin(), picked.end());
}

void PartsPass::AddProblem(const std::string& when, const std::string& refdes, const std::string& problem)
{
    ++m_problems;
    AddSample(m_samples, {{"when", when}, {"part", refdes}, {"problem", problem}});
}

void PartsPass::CheckOne(kernel::Session& session, const std::string& refdes, const oracle::DrcResult& full,
                         const std::string& when)
{
    const kernel::DrcScope scope{.kind = kernel::DrcScope::Kind::k_Items,
                                 .items = {{.kind = kernel::ItemRef::Kind::k_Refdes, .value = refdes}},
                                 .region = {}};
    const kernel::ScopedDrcAnswer answer = session.RunScopedDrc(scope);
    ++m_checks;
    if (answer.error) {
        AddProblem(when, refdes, "refused: " + answer.error->message);
        return;
    }
    if (!answer.check.drc.failure.empty()) {
        AddProblem(when, refdes, "failed: " + answer.check.drc.failure);
        return;
    }
    const oracle::EditScope judged{.parts = {refdes},
                                   .reNetted = {},
                                   .dangling = {},
                                   .place = {answer.check.placeScope.begin(), answer.check.placeScope.end()}};
    const oracle::Judgement judgement = oracle::JudgeScoped(session, judged, answer.check, full);
    for (const auto& [type, count] : judgement.comparedByType) {
        m_comparedByType[type] += count;
        m_compared += count;
    }
    m_outsideCompared += judgement.outsideCompared;
    m_netsCompared += judgement.unconnectedNetsCompared;
    for (const oracle::LineDifference& difference : judgement.differences) {
        AddProblem(when, refdes,
                   (difference.isInFullOnly ? "missed: " : "not in the full DRC: ") + difference.line);
    }
    for (const std::string& line : judgement.outsideNotInFull) {
        AddProblem(when, refdes, "a finding the full DRC hasn't: " + line);
    }
    if (!judgement.isUnconnectedEqual) {
        AddProblem(when, refdes, "unconnected_items per net differ from the full DRC's");
    }
    const std::set<std::string> nets(answer.check.touchedNets.begin(), answer.check.touchedNets.end());
    for (const oracle::Finding& finding : answer.check.drc.violations) {
        const bool isNamed = std::ranges::any_of(finding.items, [&](const auto& item) {
            return item.refdes == refdes || judged.place.contains(item.id);
        });
        const bool isOnNet = finding.type == "unconnected_items" && !finding.items.empty() &&
                             nets.contains(finding.items.front().net);
        if (!isNamed && !isOnNet) {
            AddProblem(when, refdes, "names no part of the scope: " + oracle::FindingLine(finding));
        }
    }
    const std::set<std::string>& edgeParts = session.GetEdgePartIdsConst();
    const bool hasEdge = std::ranges::any_of(answer.scopePartIds,
                                             [&](const std::string& id) { return edgeParts.contains(id); });
    if (hasEdge != answer.check.isBoardEdgeMoved) {
        AddProblem(when, refdes, "the board-edge flag is wrong");
    }
}

void PartsPass::CheckAll(kernel::Session& session, const oracle::DrcResult& full, const std::string& when)
{
    ++m_rounds;
    for (const std::string& refdes : m_refdes) {
        CheckOne(session, refdes, full, when);
    }
}

std::int64_t PartsPass::Problems() const noexcept
{
    // An empty pass (nothing compared over the whole run) can't show anything.
    return m_problems + (m_rounds > 0 && m_compared == 0 ? 1 : 0);
}

json PartsPass::Report() const
{
    return {{"scopes", m_refdes.size()},
            {"shared_refdes", m_sharedRefdes},
            {"edge_scopes", m_edgeScopes},
            {"keepout_scopes", m_keepoutScopes},
            {"edge_or_keepout_parts_without_refdes", m_unnamedSpecialParts},
            {"rounds", m_rounds},
            {"checks", m_checks},
            {"findings_compared", m_compared},
            {"compared_by_type", m_comparedByType},
            {"outside_compared", m_outsideCompared},
            {"unconnected_nets_compared", m_netsCompared},
            {"samples", m_samples},
            {"problems", Problems()}};
}

} // namespace perfboard::bench
