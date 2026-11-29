// License: GPL-3.0-or-later (links KiCad).

#include "ScopedDrcJudge.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::oracle {

namespace {

constexpr std::string_view k_unconnected = "unconnected_items";

bool NamesPour(const Finding& finding, const std::set<std::string>& pourIds)
{
    return std::ranges::any_of(finding.items,
                               [&pourIds](const auto& item) { return pourIds.contains(item.id); });
}

// The types an edit's comparison leaves out: those the scoped answer lists as not checked, and any at KiCad's
// cut-off in the full DRC.
std::set<std::string> LeftOut(const kicad::ScopedDrcResult& scoped, const DrcResult& full)
{
    std::set<std::string> leftOut(full.cappedTypes.begin(), full.cappedTypes.end());
    for (const kicad::TypeNotChecked& type : scoped.typesNotChecked) {
        leftOut.insert(type.type);
    }
    return leftOut;
}

std::vector<std::string> Lines(const std::vector<Finding>& findings)
{
    std::vector<std::string> lines;
    std::ranges::transform(findings, std::back_inserter(lines), FindingLine);
    std::ranges::sort(lines);
    return lines;
}

// A line's type: FindingLine starts with it.
std::string TypeOfLine(const std::string& line)
{
    return line.substr(0, line.find(' '));
}

void AddDifferences(const std::vector<std::string>& from, const std::vector<std::string>& notIn,
                    const bool isInFullOnly, std::vector<LineDifference>& into)
{
    std::vector<std::string> only;
    std::ranges::set_difference(from, notIn, std::back_inserter(only));
    for (std::string& line : only) {
        into.push_back({.type = TypeOfLine(line), .isInFullOnly = isInFullOnly, .line = std::move(line)});
    }
}

} // namespace

bool IsPlaceFree(const Finding& finding)
{
    return finding.type == "silk_overlap" || finding.type == "silk_over_copper";
}

std::string FindingLine(const Finding& finding)
{
    std::string ids;
    for (const kicad::BoardInspector::ViolationItem& item : finding.items) {
        ids += item.id + "/" + item.refdes + "/" + item.net + " ";
    }
    const std::string place = IsPlaceFree(finding) ? "-" : std::format("{},{}", finding.xNm, finding.yNm);
    return std::format("{} | {}| {} | {} | {} | error {} | excluded {} '{}'", finding.type, ids,
                       finding.layer, finding.message, place, finding.isError, finding.isExcluded,
                       finding.exclusionComment);
}

std::vector<Finding> WithoutPours(const std::vector<Finding>& findings, const std::set<std::string>& pourIds)
{
    std::vector<Finding> kept;
    std::ranges::copy_if(findings, std::back_inserter(kept),
                         [&pourIds](const Finding& finding) { return !NamesPour(finding, pourIds); });
    return kept;
}

CountByName UnconnectedPerNet(const std::vector<Finding>& findings, const std::set<std::string>* nets)
{
    CountByName perNet;
    for (const Finding& finding : findings) {
        if (finding.type != k_unconnected || finding.items.empty()) {
            continue;
        }
        const std::string& net = finding.items.front().net;
        if (!net.empty() && (nets == nullptr || nets->contains(net))) {
            ++perNet[net];
        }
    }
    return perNet;
}

EditScope ScopeOf(const kernel::Session& session, std::set<std::string> parts,
                  const kicad::ScopedDrcResult& scoped)
{
    EditScope scope{.parts = std::move(parts), .reNetted = {}, .dangling = {}, .place = {}};
    for (const kicad::NetChange& change : ReNettedByLastEdit(session)) {
        scope.reNetted.insert(change.itemId);
    }
    scope.dangling.insert(scoped.danglingScope.begin(), scoped.danglingScope.end());
    scope.place.insert(scoped.placeScope.begin(), scoped.placeScope.end());
    return scope;
}

Judgement JudgeScoped(const kernel::Session& session, const EditScope& scope,
                      const kicad::ScopedDrcResult& scoped, const DrcResult& full)
{
    const std::set<std::string> leftOut = LeftOut(scoped, full);
    const std::vector<Finding> fullKept = WithoutPours(full.violations, session.GetPourIdsConst());
    const std::vector<Finding> fullAbout = AboutEdit(fullKept, scope, leftOut);
    const std::vector<std::string> fullLines = Lines(fullAbout);
    const std::vector<std::string> scopedLines = Lines(AboutEdit(scoped.drc.violations, scope, leftOut));

    Judgement judgement;
    for (const Finding& finding : fullAbout) {
        ++judgement.comparedByType[finding.type];
    }
    AddDifferences(fullLines, scopedLines, true, judgement.differences);
    AddDifferences(scopedLines, fullLines, false, judgement.differences);
    std::ranges::sort(judgement.differences, {}, &LineDifference::line);

    // P2 outside the edit: a scoped finding about unmoved items only must be one the full DRC has too.
    std::vector<Finding> outside;
    std::ranges::copy_if(scoped.drc.violations, std::back_inserter(outside), [&](const Finding& finding) {
        return finding.type != k_unconnected && !leftOut.contains(finding.type) &&
               !IsAboutEdit(finding, scope);
    });
    const std::vector<std::string> allFullLines = Lines(fullKept);
    for (const std::string& line : Lines(outside)) {
        ++judgement.outsideCompared;
        if (!std::ranges::binary_search(allFullLines, line)) {
            judgement.outsideNotInFull.push_back(line);
        }
    }

    // KiCad names other pairs from run to run (B284), so unconnected items are compared as counts per net.
    if (!leftOut.contains(std::string(k_unconnected))) {
        const std::set<std::string> touched(scoped.touchedNets.begin(), scoped.touchedNets.end());
        const CountByName fullCounts = UnconnectedPerNet(fullKept, &touched);
        const CountByName scopedCounts = UnconnectedPerNet(scoped.drc.violations, &touched);
        judgement.isUnconnectedEqual = fullCounts == scopedCounts;
        std::set<std::string> nets;
        for (const CountByName* counts : {&fullCounts, &scopedCounts}) {
            for (const auto& [net, count] : *counts) {
                nets.insert(net);
            }
        }
        judgement.unconnectedNetsCompared = static_cast<std::int64_t>(nets.size());
    }
    return judgement;
}

namespace {

// Where one change of a full DRC belongs. `unconnected_items` is left to the per-net counts.
std::string_view SortOne(const std::set<std::string>& notChecked, const FindingChange& change,
                         const EditScope& scope, const std::set<std::string>& pourIds)
{
    const Finding& finding = change.finding;
    if (notChecked.contains(finding.type)) {
        return "not_checked";
    }
    if (NamesPour(finding, pourIds)) {
        return "pending_refill";
    }
    if (IsAboutEdit(finding, scope)) {
        return "about_edit";
    }
    if (change.how == ChangeKind::k_Changed && change.isSameText && IsPlaceFree(finding)) {
        return "place_only";
    }
    return "missed";
}

} // namespace

ChangeSorting SortChanges(const DrcResult& before, const DrcResult& after, const EditScope& scope,
                          const kicad::ScopedDrcResult& scoped, const std::set<std::string>& pourIds)
{
    const std::set<std::string> notChecked = LeftOut(scoped, after);
    ChangeSorting sorting;
    for (FindingChange& change : DiffFindings(before.violations, after.violations)) {
        if (change.finding.type == k_unconnected) {
            continue;
        }
        const std::string_view where = SortOne(notChecked, change, scope, pourIds);
        ++sorting.byType[change.finding.type][std::string(where)];
        if (where == "about_edit" && change.how != ChangeKind::k_Changed) {
            ++sorting.appearedOrGone[change.finding.type];
        }
        if (where == "missed") {
            sorting.misses.push_back(std::move(change));
        }
    }
    if (notChecked.contains(std::string(k_unconnected))) {
        return sorting;
    }
    const CountByName was = UnconnectedPerNet(WithoutPours(before.violations, pourIds));
    const CountByName now = UnconnectedPerNet(WithoutPours(after.violations, pourIds));
    std::set<std::string> nets;
    for (const CountByName* counts : {&was, &now}) {
        for (const auto& [net, count] : *counts) {
            nets.insert(net);
        }
    }
    const std::set<std::string> touched(scoped.touchedNets.begin(), scoped.touchedNets.end());
    const auto countIn = [](const CountByName& counts, const std::string& net) {
        const auto found = counts.find(net);
        return found == counts.end() ? std::int64_t{0} : found->second;
    };
    for (const std::string& net : nets) {
        const std::int64_t wasCount = countIn(was, net);
        const std::int64_t nowCount = countIn(now, net);
        if (wasCount != nowCount) {
            sorting.appearedOrGone[std::string(k_unconnected)] += std::abs(nowCount - wasCount);
        }
        if (wasCount != nowCount && !touched.contains(net)) {
            sorting.netsMissed.push_back(std::format("{} {} -> {}", net, wasCount, nowCount));
        }
    }
    return sorting;
}

const std::set<std::string>& OutlineTypes()
{
    static const std::set<std::string> types{"copper_edge_clearance", "copper_outside_board",
                                             "silk_edge_clearance",   "invalid_outline",
                                             "silk_overlap",          "silk_over_copper"};
    return types;
}

const std::set<std::string>& NotShownTypes()
{
    static const std::set<std::string> types{"annular_width",
                                             "assertion_failure",
                                             "drill_out_of_range",
                                             "footprint",
                                             "footprint_scaled_with_pads",
                                             "footprint_type_mismatch",
                                             "generic_error",
                                             "generic_warning",
                                             "invalid_outline",
                                             "item_on_disabled_layer",
                                             "malformed_courtyard",
                                             "microvia_drill_out_of_range",
                                             "mirrored_text_on_front_layer",
                                             "missing_courtyard",
                                             "missing_tuning_profile",
                                             "nonmirrored_text_on_back_layer",
                                             "npth_inside_courtyard",
                                             "padstack",
                                             "padstack_invalid",
                                             "text_height",
                                             "text_on_edge_cuts",
                                             "text_thickness",
                                             "through_hole_pad_without_hole",
                                             "track_not_centered_on_via",
                                             "track_on_post_machined_layer",
                                             "track_width",
                                             "tracks_crossing",
                                             "unresolved_variable",
                                             "via_diameter"};
    return types;
}

bool IsEdgeEdit(const Edit& edit, const std::set<std::string>& edgePartIds)
{
    return std::ranges::any_of(edit.parts, [&edgePartIds](const EditedPart& part) {
        return edgePartIds.contains(part.footprintId);
    });
}

namespace {

// The reasons that hold on every edit of a board (M5-T8a): only these may leave an outline type out on an
// edit that moved no board edge. M5-T11: a type the proof hasn't shown yet is left out on every edit too.
// (FindingSet.cpp's IsBoardWide differs on purpose: it asks which reasons make findings stale everywhere.)
bool IsBoardWide(const kicad::NotCheckedReason reason)
{
    return reason == kicad::NotCheckedReason::k_FromToRule ||
           reason == kicad::NotCheckedReason::k_RulesUnreadable ||
           reason == kicad::NotCheckedReason::k_NotShownYet;
}

std::string ListText(const std::vector<kicad::TypeNotChecked>& types)
{
    std::string text;
    for (const kicad::TypeNotChecked& type : types) {
        text += std::format("{}:{} ", type.type, static_cast<int>(type.reason));
    }
    return text;
}

} // namespace

std::vector<std::string> AnswerClaims::Check(const kicad::ScopedDrcResult& scoped, const bool isEdgeEdit)
{
    std::vector<std::string> problems;
    if (scoped.isBoardEdgeMoved != isEdgeEdit) {
        problems.push_back(std::format("the answer says a board edge moved: {}; the edit moved one: {}",
                                       scoped.isBoardEdgeMoved, isEdgeEdit));
    }
    std::vector<kicad::TypeNotChecked> rest;
    std::vector<kicad::TypeNotChecked> outline;
    for (const kicad::TypeNotChecked& type : scoped.typesNotChecked) {
        (OutlineTypes().contains(type.type) ? outline : rest).push_back(type);
    }
    std::ranges::sort(outline, {}, &kicad::TypeNotChecked::type);
    if (isEdgeEdit) {
        std::vector<kicad::TypeNotChecked> outlineWanted;
        for (const std::string& type : OutlineTypes()) {
            outlineWanted.push_back({.type = type, .reason = kicad::NotCheckedReason::k_BoardEdgeMoved});
        }
        if (outline != outlineWanted) {
            problems.push_back("the outline types not checked are " + ListText(outline) + "; wanted " +
                               ListText(outlineWanted));
        }
    } else if (std::ranges::any_of(
                   outline, [](const kicad::TypeNotChecked& type) { return !IsBoardWide(type.reason); })) {
        problems.push_back("on an edit that moved no board edge the answer leaves out the outline types " +
                           ListText(outline) + ", not for a reason of the whole board's");
    } else if (!m_outlineBaseline) {
        m_outlineBaseline = outline; // none, but on a board where nothing is checked (M5-T8a)
    } else if (outline != *m_outlineBaseline) {
        problems.push_back("the outline types not checked differ from the board's first answer: " +
                           ListText(outline));
    }
    if (!m_baseline) {
        m_baseline = rest;
    } else if (rest != *m_baseline) {
        problems.push_back("the other types not checked differ from the board's first answer: " +
                           ListText(rest));
    }
    std::set<std::string> notChecked;
    for (const kicad::TypeNotChecked& type : scoped.typesNotChecked) {
        notChecked.insert(type.type);
        if (type.reason == kicad::NotCheckedReason::k_NotShownYet && !NotShownTypes().contains(type.type)) {
            problems.push_back("the answer leaves out " + type.type +
                               " as not shown by the proof; it was shown");
        }
    }
    for (const std::string& type : scoped.checkedTypes) {
        if (NotShownTypes().contains(type)) {
            problems.push_back("the answer checks " + type + ", which the proof hasn't shown yet");
        }
    }
    for (const Finding& finding : scoped.drc.violations) {
        if (notChecked.contains(finding.type)) {
            problems.push_back("the answer lists " + finding.type + " as not checked and still reports one");
        }
    }
    return problems;
}

} // namespace perfboard::oracle
