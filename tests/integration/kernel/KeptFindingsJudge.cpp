// License: GPL-3.0-or-later (links KiCad).

#include "KeptFindingsJudge.hpp"

#include <algorithm>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string_view>
#include <utility>

namespace perfboard::oracle {

namespace {

constexpr std::string_view k_unconnected = "unconnected_items";

using KeyedLine = std::pair<kernel::FindingSet::Key, std::string>;

bool IsCovered(const Finding& finding, const std::set<std::string>& uncovered)
{
    return finding.type != k_unconnected && !uncovered.contains(finding.type);
}

// A finding's line as the kept findings are judged: FindingLine, but unless `withNets` the items' nets left
// out (a re-netted item is the same finding, the plan's key; the kept finding takes the new net from the
// check).
std::string JudgedLine(Finding finding, const bool withNets)
{
    if (!withNets) {
        for (kicad::BoardInspector::ViolationItem& item : finding.items) {
            item.net.clear();
        }
    }
    return FindingLine(finding);
}

// The findings of covered types as (key, line), sorted.
std::vector<KeyedLine> Keyed(const std::vector<Finding>& findings, const std::set<std::string>& uncovered,
                             const bool withNets = true)
{
    std::vector<KeyedLine> lines;
    for (const Finding& finding : findings) {
        if (IsCovered(finding, uncovered)) {
            lines.emplace_back(kernel::FindingSet::KeyOf(finding), JudgedLine(finding, withNets));
        }
    }
    std::ranges::sort(lines);
    return lines;
}

std::vector<std::string> LinesOf(const std::vector<KeyedLine>& keyed)
{
    std::vector<std::string> lines;
    std::ranges::transform(keyed, std::back_inserter(lines), &KeyedLine::second);
    std::ranges::sort(lines);
    return lines;
}

// `what` + each line in `from` and not in `notIn` (multisets), into `into`.
void AddOnly(const std::vector<std::string>& from, const std::vector<std::string>& notIn,
             const std::string& what, std::vector<std::string>& into)
{
    std::vector<std::string> only;
    std::ranges::set_difference(from, notIn, std::back_inserter(only));
    for (const std::string& line : only) {
        into.push_back(what + line);
    }
}

void AddBothWays(const std::vector<std::string>& listed, const std::vector<std::string>& truth,
                 const std::string& name, std::vector<std::string>& into)
{
    AddOnly(listed, truth, name + " (not what the full DRCs say): ", into);
    AddOnly(truth, listed, name + " missing (the full DRCs have it): ", into);
}

// The sum: before, less resolved and the old form of the changed ones, plus new and changed, is after.
std::vector<std::string> CheckSum(const std::vector<KeyedLine>& before, const kernel::EditFindings& edit,
                                  const std::vector<KeyedLine>& after, const std::set<std::string>& uncovered)
{
    std::vector<KeyedLine> left = before;
    const auto takeOut = [&left](const KeyedLine& line, const bool isByKey) {
        const auto found = std::ranges::find_if(
            left, [&](const KeyedLine& kept) { return isByKey ? kept.first == line.first : kept == line; });
        if (found == left.end()) {
            return false;
        }
        left.erase(found);
        return true;
    };
    std::vector<std::string> problems;
    for (const KeyedLine& resolved : Keyed(edit.resolved, uncovered, false)) {
        if (!takeOut(resolved, false)) {
            problems.push_back("resolved but not kept before: " + resolved.second);
        }
    }
    for (const KeyedLine& changed : Keyed(edit.changed, uncovered, false)) {
        if (!takeOut(changed, true)) {
            problems.push_back("changed but its key was not kept before: " + changed.second);
        }
    }
    for (std::vector<KeyedLine> added :
         {Keyed(edit.appeared, uncovered, false), Keyed(edit.changed, uncovered, false)}) {
        left.insert(left.end(), added.begin(), added.end());
    }
    std::ranges::sort(left);
    AddOnly(LinesOf(left), LinesOf(after), "the sum has, the kept findings after haven't: ", problems);
    AddOnly(LinesOf(after), LinesOf(left), "the kept findings after have, the sum hasn't: ", problems);
    return problems;
}

// What the full DRCs say the edit made, changed and took away, as lines (resolved ones as they were).
struct FullChanges
{
    std::vector<std::string> appeared;
    std::vector<std::string> changed;
    std::vector<std::string> resolved;
};

// `isJudged`: which types to keep.
FullChanges ChangesOf(const DrcResult& before, const std::set<std::string>& pourIds, const DrcResult& after,
                      const std::function<bool(const std::string& type)>& isJudged)
{
    FullChanges changes;
    for (const FindingChange& change :
         DiffFindings(WithoutPours(before.violations, pourIds), WithoutPours(after.violations, pourIds))) {
        const bool isPlaceOnly =
            change.how == ChangeKind::k_Changed && change.isSameText && IsPlaceFree(change.finding);
        if (!isJudged(change.finding.type) || isPlaceOnly) {
            continue; // a silk finding whose place alone moved: no change (M5-T3's Q2 a)
        }
        switch (change.how) {
        case ChangeKind::k_Appeared:
            changes.appeared.push_back(JudgedLine(change.finding, true));
            break;
        case ChangeKind::k_Changed:
            changes.changed.push_back(JudgedLine(change.finding, true));
            break;
        case ChangeKind::k_Resolved:
            changes.resolved.push_back(JudgedLine(change.finding, true));
            break;
        }
    }
    for (std::vector<std::string>* lines : {&changes.appeared, &changes.changed, &changes.resolved}) {
        std::ranges::sort(*lines);
    }
    return changes;
}

void CheckUnconnected(const kernel::FindingSet& after, const kernel::EditFindings& edit,
                      const DrcResult& fullBefore, const DrcResult& fullAfter,
                      const std::set<std::string>& pourIds, KeptJudgement& judgement)
{
    const CountByName was = UnconnectedPerNet(WithoutPours(fullBefore.violations, pourIds));
    const CountByName now = UnconnectedPerNet(WithoutPours(fullAfter.violations, pourIds));
    const std::map<std::string, std::int64_t>& kept = after.GetUnconnectedPerNetConst();
    std::set<std::string> nets;
    for (const std::map<std::string, std::int64_t>* counts : {&was, &now, &kept}) {
        for (const auto& [net, count] : *counts) {
            nets.insert(net);
        }
    }
    const auto countIn = [](const std::map<std::string, std::int64_t>& counts, const std::string& net) {
        const auto found = counts.find(net);
        return found == counts.end() ? std::int64_t{0} : found->second;
    };
    std::vector<std::string> fullChanges;
    for (const std::string& net : nets) {
        if (countIn(kept, net) != countIn(now, net)) {
            judgement.netDrift.push_back(
                std::format("{} kept {}, full {}", net, countIn(kept, net), countIn(now, net)));
        }
        if (countIn(was, net) != countIn(now, net)) {
            fullChanges.push_back(std::format("{} {} -> {}", net, countIn(was, net), countIn(now, net)));
        }
    }
    std::vector<std::string> listed;
    listed.reserve(edit.unconnected.size());
    for (const kernel::UnconnectedChange& change : edit.unconnected) {
        listed.push_back(std::format("{} {} -> {}", change.net, change.before, change.after));
    }
    std::ranges::sort(listed);
    AddBothWays(listed, fullChanges, "unconnected change", judgement.listProblems);
}

struct FullPair
{
    const DrcResult* before = nullptr;
    const DrcResult* after = nullptr;
};

// The types this edit's check looked at that an earlier one didn't (a board edge moved, or a type only some
// checks leave out): the kept findings of these types aren't all known, so they are left out of drift and the
// lists above, but what the edit says about them is judged here. Every resolved or changed one must be what
// the full DRCs say; no new one may be called new (they come as "not known before"); every truly new one is
// "not known before" or a stale one found again; and no finding that was stale before the edit may be
// resolved.
void JudgeHalfCovered(const kernel::FindingSet& before, const kernel::EditFindings& edit,
                      const std::set<std::string>& uncovered, const std::set<std::string>& notCheckedNow,
                      const FullPair& full, const std::set<std::string>& pourIds, KeptJudgement& judgement)
{
    std::set<std::string> half;
    std::ranges::set_difference(uncovered, notCheckedNow, std::inserter(half, half.end()));
    half.erase(std::string(k_unconnected));
    const auto isHalf = [&half](const std::string& type) { return half.contains(type); };
    const auto linesOf = [&isHalf](const std::vector<Finding>& findings) {
        std::vector<std::string> lines;
        for (const Finding& finding : findings) {
            if (isHalf(finding.type)) {
                lines.push_back(JudgedLine(finding, true));
            }
        }
        std::ranges::sort(lines);
        return lines;
    };
    const FullChanges truth = ChangesOf(*full.before, pourIds, *full.after, isHalf);
    AddOnly(
        linesOf(edit.resolved), truth.resolved,
        "resolved, of a type not known everywhere (not what the full DRCs say): ", judgement.listProblems);
    AddOnly(linesOf(edit.changed), truth.changed,
            "changed, of a type not known everywhere (not what the full DRCs say): ", judgement.listProblems);
    for (const std::string& line : linesOf(edit.appeared)) {
        judgement.listProblems.push_back(
            "new, of a type not known everywhere (must be \"not known before\"): " + line);
    }
    if (std::cmp_greater(truth.appeared.size(), edit.notKnownBefore + edit.refreshed)) {
        judgement.listProblems.push_back(std::format("{} findings of types not known everywhere appeared, "
                                                     "but only {} came as not known before or found again",
                                                     truth.appeared.size(),
                                                     edit.notKnownBefore + edit.refreshed));
    }
    const std::vector<Finding> staleBefore = before.ListStaleFindings();
    std::vector<std::string> stale;
    stale.reserve(staleBefore.size());
    for (const Finding& finding : staleBefore) {
        stale.push_back(JudgedLine(finding, true));
    }
    std::ranges::sort(stale);
    std::vector<std::string> resolved;
    resolved.reserve(edit.resolved.size());
    for (const Finding& finding : edit.resolved) {
        resolved.push_back(JudgedLine(finding, true));
    }
    std::ranges::sort(resolved);
    std::vector<std::string> staleResolved;
    std::ranges::set_intersection(resolved, stale, std::back_inserter(staleResolved));
    for (const std::string& line : staleResolved) {
        judgement.listProblems.push_back("a stale finding given as resolved: " + line);
    }
    judgement.halfCoveredCompared +=
        static_cast<std::int64_t>(truth.appeared.size() + truth.changed.size() + truth.resolved.size());
}

} // namespace

KeptJudgement JudgeKeptFindings(const kernel::FindingSet& before, const kernel::EditFindings& edit,
                                const kernel::FindingSet& after, const DrcResult& fullBefore,
                                const DrcResult& fullAfter, const std::set<std::string>& pourIds,
                                const std::set<std::string>& notCheckedNow)
{
    KeptJudgement judgement;
    const std::set<std::string>& uncovered = after.GetUncoveredTypesConst(); // grows only: before's are in it
    const std::vector<KeyedLine> keptAfter = Keyed(after.ListFindings(), uncovered);
    const std::vector<std::string> keptLines = LinesOf(keptAfter);
    const std::vector<std::string> fullLines =
        LinesOf(Keyed(WithoutPours(fullAfter.violations, pourIds), uncovered));
    judgement.keptCompared = static_cast<std::int64_t>(keptLines.size());
    AddOnly(keptLines, fullLines, "kept only: ", judgement.drift);
    AddOnly(fullLines, keptLines, "full only: ", judgement.drift);

    judgement.sumProblems = CheckSum(Keyed(before.ListFindings(), uncovered, false), edit,
                                     Keyed(after.ListFindings(), uncovered, false), uncovered);

    const FullChanges truth =
        ChangesOf(fullBefore, pourIds, fullAfter, [&uncovered](const std::string& type) {
            return type != k_unconnected && !uncovered.contains(type);
        });
    const std::vector<std::string> appeared = LinesOf(Keyed(edit.appeared, uncovered));
    const std::vector<std::string> changed = LinesOf(Keyed(edit.changed, uncovered));
    const std::vector<std::string> resolved = LinesOf(Keyed(edit.resolved, uncovered));
    judgement.listedCompared = static_cast<std::int64_t>(appeared.size() + changed.size() + resolved.size());
    AddBothWays(appeared, truth.appeared, "new", judgement.listProblems);
    AddBothWays(changed, truth.changed, "changed", judgement.listProblems);
    AddBothWays(resolved, truth.resolved, "resolved", judgement.listProblems);
    if (!uncovered.contains(std::string(k_unconnected))) {
        CheckUnconnected(after, edit, fullBefore, fullAfter, pourIds, judgement);
    }
    JudgeHalfCovered(before, edit, uncovered, notCheckedNow, {.before = &fullBefore, .after = &fullAfter},
                     pourIds, judgement);
    std::ranges::sort(judgement.drift);
    std::ranges::sort(judgement.listProblems);
    return judgement;
}

std::set<std::string> NotCheckedTypes(const kicad::ScopedDrcResult& scoped)
{
    std::set<std::string> types;
    for (const kicad::TypeNotChecked& type : scoped.typesNotChecked) {
        types.insert(type.type);
    }
    return types;
}

} // namespace perfboard::oracle
