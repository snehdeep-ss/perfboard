#include "perfboard/kernel/FindingSet.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>

namespace perfboard::kernel {

namespace {

constexpr std::string_view k_unconnected = "unconnected_items";

bool IsPlaceFree(const Finding& finding)
{
    return finding.type == "silk_overlap" || finding.type == "silk_over_copper";
}

bool IsDanglingType(const std::string& type)
{
    return type == "track_dangling" || type == "via_dangling";
}

// The reasons that make a type's findings stale anywhere on the board, not only near the edit. (The judge's
// IsBoardWide in ScopedDrcJudge.cpp differs on purpose: it asks which reasons hold on every edit, not where.)
bool IsBoardWide(const kicad::NotCheckedReason reason)
{
    return reason == kicad::NotCheckedReason::k_BoardEdgeMoved ||
           reason == kicad::NotCheckedReason::k_FromToRule ||
           reason == kicad::NotCheckedReason::k_RulesUnreadable;
}

bool NamesAny(const Finding& finding, const std::set<std::string>& ids)
{
    return std::ranges::any_of(finding.items, [&ids](const auto& item) { return ids.contains(item.id); });
}

// The order two findings with one key are paired in, and every list is sorted in.
bool IsBefore(const Finding& left, const Finding& right)
{
    return std::tie(left.message, left.xNm, left.yNm) < std::tie(right.message, right.xNm, right.yNm);
}

// The same order for kept findings (FindingSet's private Kept has a `finding`).
template <typename TKept> bool IsKeptBefore(const TKept& left, const TKept& right)
{
    return IsBefore(left.finding, right.finding);
}

// Pairs the findings of one key before (`old`) and after (`now`, both in pairing order): first each exact
// match
// (`isSame`), then what is left of both in order, so before [A, B] and after [B] give "A resolved", not "A
// changed into B, B resolved". For each of `now`, the index of its pair in `old`, or nothing (it is new).
template <typename TOld, typename TSame>
std::vector<std::optional<std::size_t>> PairByKey(const std::vector<TOld>& old,
                                                  const std::vector<Finding>& now, const TSame& isSame)
{
    std::vector<std::optional<std::size_t>> pairs(now.size());
    std::vector<bool> isTaken(old.size(), false);
    for (std::size_t i = 0; i < now.size(); ++i) {
        for (std::size_t j = 0; j < old.size(); ++j) {
            if (!isTaken[j] && isSame(old[j], now[i])) {
                pairs[i] = j;
                isTaken[j] = true;
                break;
            }
        }
    }
    std::size_t next = 0;
    for (std::size_t i = 0; i < now.size(); ++i) {
        if (pairs[i]) {
            continue;
        }
        while (next < old.size() && isTaken[next]) {
            ++next;
        }
        if (next < old.size()) {
            pairs[i] = next;
            isTaken[next] = true;
        }
    }
    return pairs;
}

void SortByKey(std::vector<Finding>& findings)
{
    std::ranges::sort(findings, [](const Finding& left, const Finding& right) {
        const FindingSet::Key leftKey = FindingSet::KeyOf(left);
        const FindingSet::Key rightKey = FindingSet::KeyOf(right);
        return leftKey != rightKey ? leftKey < rightKey : IsBefore(left, right);
    });
}

std::map<std::string, kicad::NotCheckedReason> NotChecked(const kicad::ScopedDrcResult& check)
{
    std::map<std::string, kicad::NotCheckedReason> types;
    for (const kicad::TypeNotChecked& type : check.typesNotChecked) {
        types.emplace(type.type, type.reason);
    }
    return types;
}

} // namespace

FindingSet::Key FindingSet::KeyOf(const Finding& finding)
{
    std::vector<std::string> ids;
    ids.reserve(finding.items.size());
    for (const kicad::BoardInspector::ViolationItem& item : finding.items) {
        ids.push_back(item.id);
    }
    return {finding.type, std::move(ids), finding.layer};
}

bool FindingSet::IsSameFinding(const Finding& left, const Finding& right)
{
    const bool isSamePlace = IsPlaceFree(left) || (left.xNm == right.xNm && left.yNm == right.yNm);
    return isSamePlace && left.message == right.message && left.isError == right.isError &&
           left.isExcluded == right.isExcluded && left.exclusionComment == right.exclusionComment;
}

std::string FindingSet::NetOfUnconnected(const Finding& finding)
{
    return finding.items.empty() ? std::string() : finding.items.front().net;
}

void FindingSet::Reset(const kicad::BoardInspector::DrcResult& full, const std::uint64_t revision,
                       const std::set<std::string>& pourIds)
{
    Forget();
    if (!full.failure.empty()) {
        return; // a partial list can't be a base
    }
    for (const Finding& finding : full.violations) {
        if (NamesAny(finding, pourIds)) {
            continue; // pending refill: never kept
        }
        if (finding.type == k_unconnected) {
            if (const std::string net = NetOfUnconnected(finding); !net.empty()) {
                ++m_unconnected[net];
            }
            continue;
        }
        m_kept[KeyOf(finding)].push_back({.finding = finding, .isStale = false});
    }
    for (auto& [key, group] : m_kept) {
        std::ranges::sort(
            group, [](const Kept& left, const Kept& right) { return IsBefore(left.finding, right.finding); });
    }
    m_hasBase = true;
    m_baseRevision = revision;
}

void FindingSet::Forget() noexcept
{
    m_hasBase = false;
    m_baseRevision = 0;
    m_kept.clear();
    m_unconnected.clear();
    m_uncovered.clear();
}

bool FindingSet::IsAboutEdit(const Finding& finding, const FindingScope& scope)
{
    return std::ranges::any_of(finding.items,
                               [&scope](const auto& item) {
                                   return (!item.partId.empty() && scope.partIds.contains(item.partId)) ||
                                          scope.itemIds.contains(item.id);
                               }) ||
           (IsDanglingType(finding.type) && NamesAny(finding, scope.danglingIds));
}

std::int64_t FindingSet::MarkStale(const FindingScope& scope, const kicad::ScopedDrcResult& check)
{
    const std::map<std::string, kicad::NotCheckedReason> notChecked = NotChecked(check);
    std::int64_t made = 0;
    for (auto& [key, group] : m_kept) {
        const std::string& type = std::get<0>(key);
        const auto reason = notChecked.find(type);
        if (reason == notChecked.end()) {
            continue;
        }
        for (Kept& kept : group) {
            if (!kept.isStale && (IsBoardWide(reason->second) || IsAboutEdit(kept.finding, scope))) {
                kept.isStale = true;
                ++made;
            }
        }
    }
    for (const auto& [type, reason] : notChecked) {
        m_uncovered.insert(type);
    }
    return made;
}

void FindingSet::UpdateUnconnected(const FindingScope& scope, const kicad::ScopedDrcResult& check,
                                   EditFindings& out)
{
    if (m_uncovered.contains(std::string(k_unconnected))) {
        return; // not checked now or by an earlier check since the base (MarkStale): the counts aren't known
    }
    std::map<std::string, std::int64_t> now;
    for (const Finding& finding : check.drc.violations) {
        if (finding.type == k_unconnected) {
            if (const std::string net = NetOfUnconnected(finding); scope.nets.contains(net)) {
                ++now[net];
            }
        }
    }
    for (const std::string& net : scope.nets) { // sorted: the changes come out sorted by net
        const auto before = m_unconnected.find(net);
        const std::int64_t was = before == m_unconnected.end() ? 0 : before->second;
        const auto after = now.find(net);
        const std::int64_t is = after == now.end() ? 0 : after->second;
        if (was != is) {
            out.unconnected.push_back({.net = net, .before = was, .after = is});
        }
        if (is == 0) {
            m_unconnected.erase(net);
        } else {
            m_unconnected[net] = is;
        }
    }
}

std::map<FindingSet::Key, std::vector<FindingSet::Kept>>
FindingSet::TakeOut(const std::function<bool(const Finding&)>& isCompared)
{
    std::map<Key, std::vector<Kept>> taken;
    for (auto& [key, group] : m_kept) {
        std::vector<Kept> stay;
        for (Kept& kept : group) {
            (isCompared(kept.finding) ? taken[key] : stay).push_back(std::move(kept));
        }
        group = std::move(stay);
    }
    std::erase_if(m_kept, [](const auto& entry) { return entry.second.empty(); });
    for (auto& [key, group] : taken) {
        std::ranges::sort(group, IsKeptBefore<Kept>);
    }
    return taken;
}

void FindingSet::AddResolved(const std::map<Key, std::vector<Kept>>& before,
                             const std::map<Key, std::vector<Finding>>& after, EditFindings& out)
{
    for (const auto& [key, group] : before) {
        const auto now = after.find(key);
        std::vector<bool> isPaired(group.size(), false);
        if (now != after.end()) {
            for (const std::optional<std::size_t>&pair :
                 PairByKey(group, now->second, [](const Kept& was, const Finding& is) {
                     return IsSameFinding(was.finding, is);
                 })) {
                if (pair) {
                    isPaired[*pair] = true;
                }
            }
        }
        for (std::size_t i = 0; i < group.size(); ++i) {
            if (!isPaired[i] && !group[i].isStale) { // a stale one may have gone at an earlier edit
                out.resolved.push_back(group[i].finding);
            }
        }
    }
}

void FindingSet::PutIn(const std::map<Key, std::vector<Kept>>& before,
                       std::map<Key, std::vector<Finding>>& after, EditFindings& out)
{
    const std::vector<Kept> none;
    for (auto& [key, group] : after) {
        std::ranges::sort(group, IsBefore);
        const auto found = before.find(key);
        const std::vector<Kept>& old = found == before.end() ? none : found->second;
        const std::vector<std::optional<std::size_t>> pairs = PairByKey(
            old, group, [](const Kept& was, const Finding& now) { return IsSameFinding(was.finding, now); });
        std::vector<Kept>& kept = m_kept[key];
        for (std::size_t i = 0; i < group.size(); ++i) {
            const std::size_t was = pairs[i].value_or(old.size()); // old.size(): none, it is new
            if (was == old.size()) {
                // Unknown, not new, where an earlier check didn't look at the type (a far change can't be
                // told from this edit's).
                if (m_uncovered.contains(std::get<0>(key))) {
                    ++out.notKnownBefore;
                } else {
                    out.appeared.push_back(group[i]);
                }
            } else if (old[was].isStale) {
                ++out.refreshed; // known again, but whether it changed (and when) isn't
            } else if (!IsSameFinding(old[was].finding, group[i])) {
                out.changed.push_back(group[i]);
            }
            kept.push_back({.finding = group[i], .isStale = false});
        }
        std::ranges::sort(kept, IsKeptBefore<Kept>); // in pairing order again
    }
    AddResolved(before, after, out);
}

EditFindings FindingSet::Update(const FindingScope& scope, const kicad::ScopedDrcResult& check)
{
    EditFindings out;
    if (!m_hasBase || !check.drc.failure.empty()) {
        Forget(); // a check that stopped early leaves nothing known
        return out;
    }
    out.hasBase = true;
    out.baseRevision = m_baseRevision;
    out.madeStale = MarkStale(scope, check);
    const std::map<std::string, kicad::NotCheckedReason> notChecked = NotChecked(check);
    const auto isCompared = [&](const Finding& finding) {
        return finding.type != k_unconnected && !notChecked.contains(finding.type) &&
               IsAboutEdit(finding, scope);
    };
    // The kept findings about the edit come out; the check's come in their place.
    const std::map<Key, std::vector<Kept>> before = TakeOut(isCompared);
    std::map<Key, std::vector<Finding>> after;
    for (const Finding& finding : check.drc.violations) {
        if (isCompared(finding)) {
            after[KeyOf(finding)].push_back(finding);
        }
    }
    PutIn(before, after, out);
    UpdateUnconnected(scope, check, out);
    SortByKey(out.appeared);
    SortByKey(out.changed);
    SortByKey(out.resolved);
    for (const auto& [key, group] : m_kept) {
        out.staleTotal += std::ranges::count_if(group, [](const Kept& kept) { return kept.isStale; });
    }
    return out;
}

std::vector<Finding> FindingSet::ListFindings() const
{
    std::vector<Finding> list;
    for (const auto& [key, group] : m_kept) {
        for (const Kept& kept : group) {
            if (!kept.isStale) {
                list.push_back(kept.finding);
            }
        }
    }
    SortByKey(list);
    return list;
}

std::vector<Finding> FindingSet::ListStaleFindings() const
{
    std::vector<Finding> list;
    for (const auto& [key, group] : m_kept) {
        for (const Kept& kept : group) {
            if (kept.isStale) {
                list.push_back(kept.finding);
            }
        }
    }
    SortByKey(list);
    return list;
}

} // namespace perfboard::kernel
