// FindingSet (M5-T9, B41): the DRC findings of the board at the head, kept from the last full DRC and brought
// up to date by the scoped check of each edit, so an edit's answer can say which findings it made new, which
// it resolved and which it changed. Plain data, no KiCad: unit tested alone (tests/unit/kernel).
//
// How it stays true (the plan's P3): a scoped check finds exactly the full DRC's findings about the edit
// (those that name a moved part, an item KiCad re-netted, an item of the place view, or a dangling end it
// looked at), and every other change a full DRC would see is of a type the check lists as not checked or
// names a copper pour (P1, judged by perfboard-scoped-drc-check). So Update takes out the kept findings about
// the edit, puts in the check's, and nothing else can have changed for a type the check covered.
//
// - A finding's key is its type, every item ID (in ID order) and its layer; not the nets, so a re-netted
//   item is still the same finding. Two findings with one key are paired in (message, place) order. The same
//   key with another message, place, severity or exclusion is one changed finding, not a new and a resolved
//   one; for silk_overlap and silk_over_copper the place is left out (KiCad reports one point of many,
//   M5-T3's Q2 a).
// - unconnected_items is kept per net, never by pair: KiCad names other pairs from run to run with the same
//   count per net (B284). Its changes are per-net counts.
// - Findings that name a copper pour are never kept: their fills are stale after a move ("pending refill"),
//   and a scoped check never looks at them.
// - Kept findings of a type the check doesn't look at that name an item of the edit (or, when the edit moved
//   a board edge, any finding of a type that reads the outline) become stale: they stay, marked, and the
//   answer counts them. The library types too: the plan read KiCad as turning its library copy to match, but
//   M5-T9's judged run saw a 45-degree turn of a part make a new lib_footprint_mismatch.
// - With no full DRC since load, or after an edit made without a check, nothing is known: Update keeps
//   nothing and says so (EditFindings::hasBase false). A full DRC starts it again.
//
// Excluded findings (the board's own exclusions) are kept marked, and new, changed and resolved ones keep
// their mark: the caller keeps them apart from the real ones. Deterministic: every list is sorted.

#pragma once

#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/ScopedDrc.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace perfboard::kernel {

using Finding = kicad::BoardInspector::DrcViolation;

// What a scoped check of an edit covered, as the kept findings need it.
struct FindingScope
{
    std::set<std::string> partIds;     // the parts the edit moved, by ID
    std::set<std::string> itemIds;     // the items KiCad re-netted, and the place view's items
    std::set<std::string> danglingIds; // the tracks and vias whose dangling ends the check looked at
    std::set<std::string> nets;        // the nets the edit touched (unconnected_items is kept per net)
};

// One net whose count of unconnected_items an edit changed.
struct UnconnectedChange
{
    std::string net;
    std::int64_t before = 0;
    std::int64_t after = 0;

    bool operator==(const UnconnectedChange&) const = default;
};

// What one checked edit did to the kept findings. Never in a journal.
struct EditFindings
{
    // The kept findings come from a full DRC (at baseRevision) and every edit since was checked. False: no
    // new, changed or resolved findings are known, and the lists below are empty.
    bool hasBase = false;
    std::uint64_t baseRevision = 0;
    std::vector<Finding> appeared; // the edit made them; excluded ones marked; sorted
    std::vector<Finding> changed;  // the same finding, now with another message, place, severity or exclusion
    std::vector<Finding> resolved; // the edit took them away, as they were before; sorted
    std::vector<UnconnectedChange> unconnected; // per net, sorted by net
    // Findings about the edit of a type an earlier edit left unknown (a board edge moved): whether they are
    // new isn't known, so they are in none of the lists above.
    std::int64_t notKnownBefore = 0;
    std::int64_t refreshed =
        0; // stale kept findings this edit's check found again (known again, not compared)
    std::int64_t madeStale = 0;  // kept findings this edit made stale (a type it didn't look at)
    std::int64_t staleTotal = 0; // all kept findings stale now
};

class FindingSet
{
public:
    // Starts again from a full DRC of the board at `revision`. Findings that name one of `pourIds` are left
    // out. A full DRC that stopped early (`full.failure`) leaves nothing known.
    void Reset(const kicad::BoardInspector::DrcResult& full, std::uint64_t revision,
               const std::set<std::string>& pourIds);

    // Nothing known any more: an edit was made without a check, a route changed the copper, or (M5-T10, B614)
    // a refill changed the pours' fills, which decide which pads are joined.
    void Forget() noexcept;

    [[nodiscard]] bool HasBase() const noexcept { return m_hasBase; }
    [[nodiscard]] std::uint64_t GetBaseRevision() const noexcept { return m_baseRevision; }

    // The scoped check `check` of an edit, which covered `scope`: the kept findings about the edit are
    // replaced by the check's, and what changed is returned. Findings the check gives that aren't about the
    // edit (pairs of nearby items) change nothing. With no base, nothing is kept or compared.
    [[nodiscard]] EditFindings Update(const FindingScope& scope, const kicad::ScopedDrcResult& check);

    // The kept findings now that aren't stale, unconnected_items left out, sorted by key (for checks: they
    // must equal a full DRC's on the types every check since the base looked at).
    [[nodiscard]] std::vector<Finding> ListFindings() const;
    // The kept findings marked stale, sorted the same way.
    [[nodiscard]] std::vector<Finding> ListStaleFindings() const;
    // The kept count of unconnected_items per net.
    [[nodiscard]] const std::map<std::string, std::int64_t>& GetUnconnectedPerNetConst() const noexcept
    {
        return m_unconnected;
    }
    // The types some check since the base did not look at: their kept findings may be out of date.
    [[nodiscard]] const std::set<std::string>& GetUncoveredTypesConst() const noexcept { return m_uncovered; }

    // A finding's key: type, every item ID in ID order, layer.
    using Key = std::tuple<std::string, std::vector<std::string>, int>;
    [[nodiscard]] static Key KeyOf(const Finding& finding);
    // Whether two findings with one key are the same finding: message, place (not for the two silk types),
    // severity, exclusion and its comment.
    [[nodiscard]] static bool IsSameFinding(const Finding& left, const Finding& right);
    // The net of an unconnected_items finding: its first item's (in ID order); may be empty.
    [[nodiscard]] static std::string NetOfUnconnected(const Finding& finding);

private:
    struct Kept
    {
        Finding finding;
        bool isStale = false;
    };

    [[nodiscard]] static bool IsAboutEdit(const Finding& finding, const FindingScope& scope);
    // Marks stale the kept findings of the types `check` didn't look at that the edit may have changed.
    [[nodiscard]] std::int64_t MarkStale(const FindingScope& scope, const kicad::ScopedDrcResult& check);
    void UpdateUnconnected(const FindingScope& scope, const kicad::ScopedDrcResult& check, EditFindings& out);
    // Update's two halves: the kept findings `isCompared` takes out (by key, in pairing order), then the
    // check's findings about the edit (`after`, by key) put in their place, paired with them into `out`.
    [[nodiscard]] std::map<Key, std::vector<Kept>>
    TakeOut(const std::function<bool(const Finding&)>& isCompared);
    void PutIn(const std::map<Key, std::vector<Kept>>& before, std::map<Key, std::vector<Finding>>& after,
               EditFindings& out);
    // PutIn's second half: the kept findings of `before` no finding of `after` pairs with, into out.resolved
    // (never a stale one: it may have gone at an earlier edit).
    static void AddResolved(const std::map<Key, std::vector<Kept>>& before,
                            const std::map<Key, std::vector<Finding>>& after, EditFindings& out);

    bool m_hasBase = false;
    std::uint64_t m_baseRevision = 0;
    std::map<Key, std::vector<Kept>> m_kept;           // unconnected_items not here
    std::map<std::string, std::int64_t> m_unconnected; // per net
    std::set<std::string> m_uncovered;
};

} // namespace perfboard::kernel
