// ScopedDrcTally: what perfboard-scoped-drc-check's judging of many edits found (M5-T7b), as counts by type
// and a few samples of each problem, for its JSON report.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "ScopedDrcJudge.hpp"
#include "ScopedDrcOracle.hpp"
#include "perfboard/kicad/ScopedDrc.hpp"

#include <cstdint>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <vector>

namespace perfboard::bench {

class ScopedDrcTally
{
public:
    // T3's measure for one edit (JudgeScoped's judgement), P2 for the scoped findings outside the edit, and
    // every net's unconnected count in the scoped answer against the full DRC's less the findings that name a
    // pour (KiCad's provider counts the whole board's, so every net must agree, not only the touched ones).
    // An edit that moved a board edge is counted, with the full DRC's findings of the types it left
    // unchecked; so is an edit that moved a place part, with the items its place view named (M5-T8a).
    void AddJudgement(const oracle::Judgement& judgement, const oracle::Edit& edit,
                      const kicad::ScopedDrcResult& scoped, const oracle::DrcResult& full,
                      const std::set<std::string>& pourIds);

    // P1's first half for one edit (SortChanges' sorting); on an edit that moved a board edge, also how many
    // changes of the outline types the rule left to the full DRC.
    void AddSorting(const oracle::ChangeSorting& sorting, const oracle::Edit& edit,
                    const kicad::ScopedDrcResult& scoped);

    // What AnswerClaims found wrong with one answer's own claims; each is a problem.
    void AddClaims(const std::vector<std::string>& problems, const oracle::Edit& edit);

    // Everything that must be 0: differences, findings outside the edit not in the full DRC, unconnected
    // mismatches, misses, wrong claims.
    [[nodiscard]] std::int64_t Problems() const noexcept;

    [[nodiscard]] std::int64_t FindingsCompared() const noexcept;
    [[nodiscard]] std::int64_t Judged() const noexcept { return m_judged; }

    [[nodiscard]] nlohmann::json Report() const;

private:
    oracle::CountByName m_compared;
    oracle::CountByName m_appearedOrGone; // M5-T11 (exit check 4): ChangeSorting::appearedOrGone, summed
    std::set<std::string> m_checkedTypes; // the types the answers of edits that moved no board edge checked
    oracle::CountByName m_differencesByType;
    std::map<std::string, oracle::CountByName> m_changes;
    nlohmann::json m_differenceSamples = nlohmann::json::array();
    nlohmann::json m_unconnectedSamples = nlohmann::json::array();
    nlohmann::json m_missSamples = nlohmann::json::array();
    nlohmann::json m_claimSamples = nlohmann::json::array();
    std::int64_t m_judged = 0;
    std::int64_t m_differences = 0;
    std::int64_t m_outsideCompared = 0;
    std::int64_t m_outsideNotInFull = 0;
    std::int64_t m_touchedNetsCompared = 0;
    std::int64_t m_allNetsCompared = 0;
    std::int64_t m_touchedNetMismatches = 0;
    std::int64_t m_allNetMismatches = 0;
    std::int64_t m_misses = 0;
    std::int64_t m_netsMissed = 0;
    std::int64_t m_wrongClaims = 0;
    std::int64_t m_edgeMovedEdits = 0;   // edits that moved a board edge (outline types not checked)
    std::int64_t m_edgeTypeFindings = 0; // the full DRC's findings of those types after such edits
    std::int64_t m_edgeTypeChanges = 0;  // the full DRC's changes of those types there: what the rule hid
    std::int64_t m_placeEdits = 0;       // edits that moved a place part (M5-T8a: placeScope not empty)
    std::int64_t m_placeItems = 0;       // the items their place views named, summed
    // Their pair views' sizes (tracks, parts, drawings) and the board's, summed over those edits: what share
    // of the board a place edit's pair checks see (counts only, M5-T8a's review).
    std::int64_t m_placePairViewItems = 0;
    std::int64_t m_placeBoardItems = 0;
};

} // namespace perfboard::bench
