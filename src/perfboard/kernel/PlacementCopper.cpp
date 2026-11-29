// No KiCad: part of perfboard_kernel.

#include "perfboard/kernel/PlacementCopper.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <set>
#include <string>
#include <vector>

namespace perfboard::kernel {

namespace {

using Finding = kicad::BoardInspector::DrcViolation;

// The first k_maxCopperFindings of `findings`.
std::vector<Finding> FirstOf(const std::vector<Finding>& findings)
{
    return {findings.begin(),
            findings.begin() + static_cast<std::ptrdiff_t>(std::min(findings.size(), k_maxCopperFindings))};
}

// A finding as a refusal names it: "R1 with U1 (shorting_items)"; an item of no part is "the board's copper".
std::string NameOf(const Finding& finding)
{
    std::vector<std::string> names;
    names.reserve(finding.items.size());
    for (const kicad::BoardInspector::ViolationItem& item : finding.items) {
        names.push_back(item.refdes.empty() ? "the board's copper" : item.refdes);
    }
    std::string text;
    for (std::size_t i = 0; i < names.size(); ++i) {
        text += (i == 0 ? "" : " with ") + names[i];
    }
    return text + " (" + finding.type + ")";
}

} // namespace

CopperTries OrderCopperTries(const solvers::SearchResult& found, const std::size_t cap)
{
    CopperTries tries;
    for (std::size_t i = 0; i < found.seeds.size(); ++i) {
        if (found.seeds[i].legal.isLegal && !found.seeds[i].isSkipped) {
            tries.seeds.push_back(i);
        }
    }
    // By cost, ties to the lower index: PickWinner's order among legal seeds, so the winner comes first.
    std::ranges::stable_sort(tries.seeds, [&found](const std::size_t a, const std::size_t b) {
        return found.seeds[a].cost < found.seeds[b].cost;
    });
    tries.legalSeeds = tries.seeds.size();
    tries.isCapped = tries.seeds.size() > cap;
    if (tries.isCapped) {
        tries.seeds.resize(cap);
    }
    return tries;
}

CopperCheckReport DecideCopper(const CopperTries& tries, const kicad::CopperCheckResult& checked)
{
    PB_PRECONDITION(checked.tries.size() <= tries.seeds.size(),
                    "DecideCopper: more tries checked than given");
    CopperCheckReport report;
    report.legalSeeds = static_cast<std::int32_t>(tries.legalSeeds);
    report.seedsChecked = static_cast<std::int32_t>(checked.tries.size());
    report.isCapped = tries.isCapped;
    report.hasPours = checked.hasPours;
    report.checkMs = checked.totalMs;
    if (!checked.tries.empty() && !checked.tries.front().IsClean()) {
        report.findings = FirstOf(checked.tries.front().findings);
        report.findingsTotal = static_cast<std::int64_t>(checked.tries.front().findings.size());
    }
    const std::int64_t clean = checked.FindCleanTry();
    if (clean < 0) {
        report.outcome = CopperCheckReport::Outcome::k_NoneClean;
        return report;
    }
    const auto at = static_cast<std::size_t>(clean);
    report.outcome =
        at == 0 ? CopperCheckReport::Outcome::k_CleanFirst : CopperCheckReport::Outcome::k_CleanLater;
    report.committed = static_cast<std::int64_t>(tries.seeds[at]);
    report.oldTrackFindings = FirstOf(checked.tries[at].oldTrackFindings);
    report.oldTrackTotal = static_cast<std::int64_t>(checked.tries[at].oldTrackFindings.size());
    return report;
}

ErrorInfo CopperNotLegalError(const model::Board& board, const CopperCheckReport& report,
                              const core::Nm gapNm)
{
    std::string named;
    for (std::size_t i = 0; i < std::min(report.findings.size(), k_maxCopperNamed); ++i) {
        named += (i == 0 ? "" : ", ") + NameOf(report.findings[i]);
    }
    if (report.findingsTotal > static_cast<std::int64_t>(k_maxCopperNamed)) {
        named +=
            std::format(" and {} more", report.findingsTotal - static_cast<std::int64_t>(k_maxCopperNamed));
    }
    // All legal seeds checked, or fewer (the cap, or a seed the planner would refuse ended the list).
    const std::string tried =
        report.seedsChecked < report.legalSeeds
            ? std::format("the {} checked of {} legal tries{}", report.seedsChecked, report.legalSeeds,
                          report.isCapped ? std::format(" (the best by cost: at most {})", k_maxCopperTries)
                                          : "")
            : std::format("all {} legal tries", report.seedsChecked);
    // A gap is suggested only to a job that kept less than 1 mm between parts.
    const std::string room =
        gapNm.GetValue() < k_suggestedGapNm ? "give the parts room (a gap of 1 mm), " : "";
    ErrorInfo error{
        std::string(error_code::k_placementNotLegal),
        std::format("not legal: copper. {} put copper too close by KiCad's own checks (clearance, "
                    "shorts, hole clearance); the best by cost has {} new finding{}: {}",
                    tried, report.findingsTotal, report.findingsTotal == 1 ? "" : "s", named),
        {},
        "nothing was changed; " + room +
            "keep the parts named where they are (fixed), or route the board as placed"};
    std::set<std::string> listed;
    for (const Finding& finding : report.findings) {
        for (const kicad::BoardInspector::ViolationItem& item : finding.items) {
            if (item.partId.empty() || !listed.insert(item.partId).second) {
                continue;
            }
            const bool isUnique = !item.refdes.empty() && board.FindPartsByRefdes(item.refdes).size() == 1;
            error.involved.push_back(isUnique ? ItemRef{ItemRef::Kind::k_Refdes, item.refdes}
                                              : ItemRef{ItemRef::Kind::k_Uuid, item.partId});
        }
    }
    return error;
}

} // namespace perfboard::kernel
