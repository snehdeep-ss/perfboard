// License: GPL-3.0-or-later (links KiCad).

#include "ScopedDrcTally.hpp"

#include <cstddef>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::bench {

namespace {

using nlohmann::json;

constexpr std::size_t k_maxSamples = 8;

void AddSample(json& samples, json sample)
{
    if (samples.size() < k_maxSamples) {
        samples.push_back(std::move(sample));
    }
}

// The types this answer left out because its edit moved a board edge.
std::set<std::string> EdgeTypes(const kicad::ScopedDrcResult& scoped)
{
    std::set<std::string> types;
    for (const kicad::TypeNotChecked& type : scoped.typesNotChecked) {
        if (type.reason == kicad::NotCheckedReason::k_BoardEdgeMoved) {
            types.insert(type.type);
        }
    }
    return types;
}

std::int64_t NetsIn(const oracle::CountByName& first, const oracle::CountByName& second)
{
    std::set<std::string> nets;
    for (const oracle::CountByName* counts : {&first, &second}) {
        for (const auto& [net, count] : *counts) {
            nets.insert(net);
        }
    }
    return static_cast<std::int64_t>(nets.size());
}

} // namespace

void ScopedDrcTally::AddJudgement(const oracle::Judgement& judgement, const oracle::Edit& edit,
                                  const kicad::ScopedDrcResult& scoped, const oracle::DrcResult& full,
                                  const std::set<std::string>& pourIds)
{
    ++m_judged;
    if (!scoped.isBoardEdgeMoved) {
        m_checkedTypes.insert(scoped.checkedTypes.begin(), scoped.checkedTypes.end());
    }
    for (const auto& [type, count] : judgement.comparedByType) {
        m_compared[type] += count;
    }
    for (const oracle::LineDifference& difference : judgement.differences) {
        ++m_differencesByType[difference.type];
        AddSample(m_differenceSamples, {{"edit", oracle::Describe(edit)},
                                        {"side", difference.isInFullOnly ? "full_only" : "scoped_only"},
                                        {"line", difference.line}});
    }
    m_differences += static_cast<std::int64_t>(judgement.differences.size());
    m_outsideCompared += judgement.outsideCompared;
    m_outsideNotInFull += static_cast<std::int64_t>(judgement.outsideNotInFull.size());
    for (const std::string& line : judgement.outsideNotInFull) {
        AddSample(
            m_differenceSamples,
            {{"edit", oracle::Describe(edit)}, {"side", "scoped_only_outside_the_edit"}, {"line", line}});
    }
    m_touchedNetsCompared += judgement.unconnectedNetsCompared;
    m_touchedNetMismatches += judgement.isUnconnectedEqual ? 0 : 1;
    const oracle::CountByName fullCounts =
        oracle::UnconnectedPerNet(oracle::WithoutPours(full.violations, pourIds));
    const oracle::CountByName scopedCounts = oracle::UnconnectedPerNet(scoped.drc.violations);
    m_allNetsCompared += NetsIn(fullCounts, scopedCounts);
    if (fullCounts != scopedCounts) {
        ++m_allNetMismatches;
        AddSample(m_unconnectedSamples,
                  {{"edit", oracle::Describe(edit)}, {"full", fullCounts}, {"scoped", scopedCounts}});
    }
    if (!scoped.placeScope.empty()) { // M5-T8a: the edit moved a place part
        ++m_placeEdits;
        m_placeItems += static_cast<std::int64_t>(scoped.placeScope.size());
        m_placePairViewItems += scoped.pairViewItems;
        m_placeBoardItems += scoped.boardItems;
    }
    if (scoped.isBoardEdgeMoved) {
        // Not compared, but in plain sight: how much the board-edge rule left to the full DRC.
        ++m_edgeMovedEdits;
        const std::set<std::string> edgeTypes = EdgeTypes(scoped);
        for (const oracle::Finding& finding : full.violations) {
            m_edgeTypeFindings += edgeTypes.contains(finding.type) ? 1 : 0;
        }
    }
}

void ScopedDrcTally::AddSorting(const oracle::ChangeSorting& sorting, const oracle::Edit& edit,
                                const kicad::ScopedDrcResult& scoped)
{
    const std::set<std::string> edgeTypes = EdgeTypes(scoped);
    for (const auto& [type, counts] : sorting.byType) {
        for (const auto& [where, count] : counts) {
            m_changes[type][where] += count;
            m_edgeTypeChanges += edgeTypes.contains(type) && where == "not_checked" ? count : 0;
        }
    }
    for (const auto& [type, count] : sorting.appearedOrGone) {
        m_appearedOrGone[type] += count;
    }
    m_misses += static_cast<std::int64_t>(sorting.misses.size());
    for (const oracle::FindingChange& miss : sorting.misses) {
        AddSample(m_missSamples,
                  {{"edit", oracle::Describe(edit)}, {"line", oracle::FindingLine(miss.finding)}});
    }
    m_netsMissed += static_cast<std::int64_t>(sorting.netsMissed.size());
    for (const std::string& net : sorting.netsMissed) {
        AddSample(m_missSamples, {{"edit", oracle::Describe(edit)}, {"untouched_net_unconnected", net}});
    }
}

void ScopedDrcTally::AddClaims(const std::vector<std::string>& problems, const oracle::Edit& edit)
{
    m_wrongClaims += static_cast<std::int64_t>(problems.size());
    for (const std::string& problem : problems) {
        AddSample(m_claimSamples, {{"edit", oracle::Describe(edit)}, {"problem", problem}});
    }
}

std::int64_t ScopedDrcTally::Problems() const noexcept
{
    return m_differences + m_outsideNotInFull + m_touchedNetMismatches + m_allNetMismatches + m_misses +
           m_netsMissed + m_wrongClaims;
}

std::int64_t ScopedDrcTally::FindingsCompared() const noexcept
{
    std::int64_t compared = 0;
    for (const auto& [type, count] : m_compared) {
        compared += count;
    }
    return compared;
}

json ScopedDrcTally::Report() const
{
    return {{"judged", m_judged},
            {"findings_compared", FindingsCompared()},
            {"compared_by_type", m_compared},
            {"differences", m_differences},
            {"differences_by_type", m_differencesByType},
            {"difference_samples", m_differenceSamples},
            {"outside_edit_compared", m_outsideCompared},
            {"outside_edit_not_in_full", m_outsideNotInFull},
            {"unconnected_net_counts_compared_touched", m_touchedNetsCompared},
            {"unconnected_net_counts_compared_all", m_allNetsCompared},
            {"unconnected_mismatches_touched_nets", m_touchedNetMismatches},
            {"unconnected_mismatches_all_nets", m_allNetMismatches},
            {"unconnected_samples", m_unconnectedSamples},
            {"changes_by_type", m_changes},
            {"appeared_or_gone_by_type", m_appearedOrGone},
            {"checked_types", m_checkedTypes},
            {"misses", m_misses},
            {"untouched_nets_count_changed", m_netsMissed},
            {"miss_samples", m_missSamples},
            {"wrong_claims", m_wrongClaims},
            {"claim_samples", m_claimSamples},
            {"edge_moved_edits", m_edgeMovedEdits},
            {"edge_type_findings_not_checked", m_edgeTypeFindings},
            {"edge_type_changes_not_checked", m_edgeTypeChanges},
            {"place_edits", m_placeEdits},
            {"place_items", m_placeItems},
            {"place_pair_view_items", m_placePairViewItems},
            {"place_board_items", m_placeBoardItems},
            {"problems", Problems()}};
}

} // namespace perfboard::bench
