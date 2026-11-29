// ScopedDrcJudge: a scoped DRC's answer judged by the full DRC after the same edit (M5-T7a's test, made
// shared in M5-T7b so the test and perfboard-scoped-drc-check judge with one code).
//
// Two questions, both from the plan's "How we prove the fast check misses nothing":
// - JudgeScoped (T3's measure): are the full DRC's findings about the edit exactly the scoped answer's? Every
//   field is compared (type, items with refdes and net, layer, message, place, severity, excluded and its
//   comment), but the place of the two silk types (T3's Q2 a); `unconnected_items` per touched net (B284).
// - SortChanges (P1's first half): is every finding a full DRC says the edit changed, anywhere on the board,
//   about the edit, or of a type the scoped answer lists as not checked, or one that names a pour? A change
//   that is none of these is a miss. `unconnected_items` is judged per net here too: a net the edit didn't
//   touch must keep its count.
//
// No KiCad types here.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "ScopedDrcOracle.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/ScopedDrc.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace perfboard::oracle {

using DrcResult = kicad::BoardInspector::DrcResult;
using CountByName = std::map<std::string, std::int64_t>;

// Where two text shapes overlap, KiCad reports one point of many (the user's Q2 a in M5-T3): only these two
// types may differ in place.
[[nodiscard]] bool IsPlaceFree(const Finding& finding);

// One finding as a line, every field, the place left out where IsPlaceFree.
[[nodiscard]] std::string FindingLine(const Finding& finding);

// The findings that name none of `pourIds` (Session::GetPourIdsConst: "pending refill").
[[nodiscard]] std::vector<Finding> WithoutPours(const std::vector<Finding>& findings,
                                                const std::set<std::string>& pourIds);

// How many `unconnected_items` findings each net has, by the net of the finding's first item (in ID order),
// as CountPerNet counts; a finding whose first item has no net is left out. With `nets`, only those nets.
[[nodiscard]] CountByName UnconnectedPerNet(const std::vector<Finding>& findings,
                                            const std::set<std::string>* nets = nullptr);

// The scope of the head's edit, which moved `parts`: the items KiCad re-netted in it (the journal's) and the
// dangling ends the scoped answer looked at.
[[nodiscard]] EditScope ScopeOf(const kernel::Session& session, std::set<std::string> parts,
                                const kicad::ScopedDrcResult& scoped);

struct LineDifference
{
    std::string type;
    bool isInFullOnly = false; // in the full DRC, not in the scoped answer (a miss); else the other way round
    std::string line;          // FindingLine's
};

struct Judgement
{
    CountByName comparedByType;               // the full DRC's findings about the edit, by type
    std::vector<LineDifference> differences;  // sorted
    bool isUnconnectedEqual = true;           // per touched net
    std::int64_t unconnectedNetsCompared = 0; // touched nets whose unconnected counts were compared
    // P2 for the scoped findings that are NOT about the edit (the near view finds pairs of unmoved items
    // too): each must be in the full DRC after the edit, as a line (FindingLine's).
    std::int64_t outsideCompared = 0;
    std::vector<std::string> outsideNotInFull; // sorted
};

// T3's measure for one edit. Left out on both sides: the types the scoped answer lists as not checked, any
// type at KiCad's cut-off in `full` (none with patch 0008), and the findings that name a pour. Also P2 for
// the scoped findings outside the edit (Judgement::outsideNotInFull).
[[nodiscard]] Judgement JudgeScoped(const kernel::Session& session, const EditScope& scope,
                                    const kicad::ScopedDrcResult& scoped, const DrcResult& full);

// How a full DRC's change was sorted by SortChanges, one of these per change.
struct ChangeSorting
{
    std::map<std::string, CountByName> byType; // type -> "about_edit", "not_checked", "pending_refill",
                                               // "place_only", "missed"
    std::vector<FindingChange> misses;
    std::vector<std::string> netsMissed; // untouched nets whose unconnected count changed: "NET a -> b"
    // M5-T11 (exit check 4, "not empty"): by type, the findings about the edit that appeared or went away
    // (not those that only changed); for `unconnected_items`, how much each net's count moved, summed.
    CountByName appearedOrGone;
};

// P1's first half for one edit: every change between the full DRC before it and after it, sorted.
[[nodiscard]] ChangeSorting SortChanges(const DrcResult& before, const DrcResult& after,
                                        const EditScope& scope, const kicad::ScopedDrcResult& scoped,
                                        const std::set<std::string>& pourIds);

// The six types an edit that moves a board edge leaves not checked (M5-T7b), written here apart from the
// engine's own list (kicad/ScopedDrc.cpp, k_outlineCodes), so the judge doesn't take the answer's word.
[[nodiscard]] const std::set<std::string>& OutlineTypes();

// M5-T11's gate: the 29 types the proof did not show (exit check 4), written here apart from the engine's own
// list (kicad::NotShownYetTypes), so the judge doesn't take the answer's word: an answer may not check one,
// nor leave out any other type for that reason.
[[nodiscard]] const std::set<std::string>& NotShownTypes();

// Whether an edit moved a part that carries a board edge: one of its parts is in `edgePartIds`
// (Session::GetEdgePartIdsConst).
[[nodiscard]] bool IsEdgeEdit(const Edit& edit, const std::set<std::string>& edgePartIds);

// What a scoped answer says about itself, checked, so a wrong "not checked" list can't pass as 0 differences
// and 0 misses (the judge leaves out what the answer lists as not checked). Per board: make one, give it
// every answer in turn.
class AnswerClaims
{
public:
    // The problems with this answer, each as a line; none if it is right:
    // - isBoardEdgeMoved must equal `isEdgeEdit` (IsEdgeEdit);
    // - the list of types not checked must be the board's baseline (the first answer's list, less the outline
    //   types), plus exactly OutlineTypes() with the reason k_BoardEdgeMoved on an edge edit; on any other
    //   edit, the outline types it lists must be the first such answer's, each for a reason that holds on
    //   every edit (k_FromToRule, k_RulesUnreadable: M5-T8a; k_NotShownYet: M5-T11), none otherwise;
    // - M5-T11: no type of NotShownTypes() among the checked, and no other type left out as not shown;
    // - no finding may be of a type the answer lists as not checked.
    [[nodiscard]] std::vector<std::string> Check(const kicad::ScopedDrcResult& scoped, bool isEdgeEdit);

private:
    std::optional<std::vector<kicad::TypeNotChecked>> m_baseline;        // the types other than the outline's
    std::optional<std::vector<kicad::TypeNotChecked>> m_outlineBaseline; // the outline types, no edge moved
};

} // namespace perfboard::oracle
