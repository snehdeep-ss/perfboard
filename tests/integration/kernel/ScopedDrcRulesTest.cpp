// M5-T8a: the scoped DRC's cases that need rules or special parts, on tests/boards/custom-rules (its README
// names each planted place). Each case moves one part to its planted place, then judges the scoped answer by
// the full DRC before and after the edit (ScopedDrcJudge): every finding about the edit equal, every change
// of the full DRC about the edit, of a type listed as not checked, or naming a pour, never a miss. And the
// case itself must happen: the full DRC has the finding the rule makes.
// - a physical clearance rule (B458): KiCad's `physical_clearance` check reports it as `clearance`;
// - a net class's clearance rule; an area found by name (a pour, not a rule area); a courtyard found by name,
//   whose finding is of a via that never moves (the place view);
// - a part that carries a keepout: the items under its old and new place (the place view);
// - a part that carries a copper zone: its zone is a pour ("pending refill");
// - fromTo(): a rule that sets only what a full DRC checks changes nothing; one that sets a clearance leaves
//   every type to the full DRC (a copy of the board with such a rules file); so does a rules file that
//   doesn't read, and the board still opens;
// - KiCad's own 1 mm round a barcode, with no physical rule of the user's (a copy with no rules file);
// - B248: a part with neither net, moved off a via that touches a pour, gives the via the pour's net in the
//   edit, and the ratsnest is fresh at once.
//
// License: GPL-3.0-or-later (links KiCad).

#include "ScopedDrcJudge.hpp"
#include "ScopedDrcOracle.hpp"
#include "TestBoards.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardViews.hpp"
#include "perfboard/kicad/ScopedDrc.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace perfboard::oracle {
namespace {

using kernel::Session;

constexpr std::string_view k_board = "custom-rules";

kernel::SessionOptions Options()
{
    return {.engineCommit = "test", .kicadCommit = "test", .shouldFingerprintEntries = false};
}

kicad::FootprintInfo Part(const Session& session, const std::string& refdes)
{
    const std::vector<kicad::FootprintInfo> parts = session.ListFootprints();
    const auto found = std::ranges::find(parts, refdes, &kicad::FootprintInfo::refdes);
    if (found == parts.end()) {
        throw std::runtime_error("custom-rules has no " + refdes);
    }
    return *found;
}

// Places the part's anchor at its planted place (the board's README), given in tenths of a millimetre.
void MoveTo(Session& session, const std::string& refdes, const std::int64_t xTenthsMm,
            const std::int64_t yTenthsMm)
{
    const kicad::FootprintInfo part = Part(session, refdes);
    constexpr std::int64_t k_nmPerTenthMm = core::k_nmPerMm / 10;
    kernel::PlaceAt place;
    place.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = part.id};
    place.position = {.x = core::Nm(xTenthsMm * k_nmPerTenthMm), .y = core::Nm(yTenthsMm * k_nmPerTenthMm)};
    place.rotation = part.placement.angle;
    kernel::Transaction transaction;
    transaction.intent = "test: plant " + refdes;
    transaction.ops.push_back({.opId = "plant", .rationale = {}, .sources = {}, .kind = place});
    ASSERT_TRUE(session.Apply(transaction).isCommitted) << refdes;
}

// One edit judged: the scoped answer, the full DRC after it, and how the full DRC's changes were sorted.
struct Judged
{
    kicad::ScopedDrcResult scoped;
    DrcResult after;
    ChangeSorting sorting;
};

// The scoped check of the head's edit (which moved `refdes`), judged by `before` and a full DRC now. Fails
// the test on any difference, finding outside the edit not in the full DRC, unconnected mismatch or miss.
Judged JudgeHead(Session& session, const std::string& refdes, const DrcResult& before)
{
    const kernel::ScopedDrcAnswer answer = session.RunScopedDrc();
    EXPECT_FALSE(answer.error.has_value());
    EXPECT_TRUE(answer.check.drc.failure.empty()) << answer.check.drc.failure;
    Judged judged{.scoped = answer.check, .after = session.RunDrc(), .sorting = {}};
    EXPECT_TRUE(judged.after.failure.empty()) << judged.after.failure;
    const EditScope scope = ScopeOf(session, {refdes}, judged.scoped);
    const Judgement judgement = JudgeScoped(session, scope, judged.scoped, judged.after);
    for (const LineDifference& difference : judgement.differences) {
        ADD_FAILURE() << (difference.isInFullOnly ? "full DRC only: " : "scoped only: ") << difference.line;
    }
    for (const std::string& line : judgement.outsideNotInFull) {
        ADD_FAILURE() << "scoped only, outside the edit: " << line;
    }
    EXPECT_TRUE(judgement.isUnconnectedEqual);
    judged.sorting = SortChanges(before, judged.after, scope, judged.scoped, session.GetPourIdsConst());
    for (const FindingChange& miss : judged.sorting.misses) {
        ADD_FAILURE() << "missed: " << FindingLine(miss.finding);
    }
    EXPECT_TRUE(judged.sorting.netsMissed.empty());
    return judged;
}

// The findings of `type` whose message names `rule` and whose items include one of `refdes` (empty: any).
std::int64_t CountByRule(const std::vector<Finding>& findings, const std::string_view type,
                         const std::string_view rule, const std::string_view refdes = {})
{
    return std::ranges::count_if(findings, [&](const Finding& finding) {
        return finding.type == type && finding.message.find(rule) != std::string::npos &&
               (refdes.empty() || InvolvesPart(finding, refdes));
    });
}

// Whether a finding of `type` names the item `itemId`.
bool Names(const std::vector<Finding>& findings, const std::string_view type, const std::string& itemId)
{
    return std::ranges::any_of(findings, [&](const Finding& finding) {
        return finding.type == type &&
               std::ranges::any_of(finding.items, [&itemId](const auto& item) { return item.id == itemId; });
    });
}

// The board's items by kind, from the board file (custom-rules.kicad_pcb; its README).
constexpr std::string_view k_trackAtY22 = "c5d70000-0000-4000-8000-0000000a0001";   // (40, 22) to (50, 22)
constexpr std::string_view k_viaOnThePour = "c5d70000-0000-4000-8000-0000000a0002"; // at (8, 36), FLOAT
constexpr std::string_view k_viaUnderK1 = "c5d70000-0000-4000-8000-0000000a0003";   // at (47, 31), SIG
constexpr std::string_view k_viaUnderR2 = "c5d70000-0000-4000-8000-0000000a0004";   // at (20, 16), SIG
constexpr std::string_view k_barcode = "c5d70000-0000-4000-8000-0000000a0006"; // at (18, 21), F.Silkscreen

// B458: KiCad's physical_clearance check reports `clearance`; the scoped answer lists `clearance` as checked,
// so it must run that check. P1 (on PHYS) planted 0.85 mm from the copper line: over the 0.2 mm copper
// clearance, under the rule's 1 mm.
TEST(ScopedDrcRulesTest, PhysicalClearanceIsFoundAsTheFullDrcFindsIt)
{
    Session session(test_boards::FindTestBoard(k_board).path, Options());
    const DrcResult before = session.RunDrc();
    MoveTo(session, "P1", 250, 326);
    const Judged judged = JudgeHead(session, "P1", before);
    EXPECT_GT(CountByRule(judged.after.violations, "clearance", "physical_gap", "P1"), 0)
        << "the planted move made no physical clearance finding: the case shows nothing";
    EXPECT_EQ(CountByRule(judged.scoped.drc.violations, "clearance", "physical_gap", "P1"),
              CountByRule(judged.after.violations, "clearance", "physical_gap", "P1"));
    EXPECT_EQ(std::ranges::count(judged.scoped.checkedTypes, std::string("clearance")), 1);
}

// A net class's own clearance rule: H1's HV1 pad planted 1.42 mm from R1's pad.
TEST(ScopedDrcRulesTest, NetClassRuleIsFoundAsTheFullDrcFindsIt)
{
    Session session(test_boards::FindTestBoard(k_board).path, Options());
    const DrcResult before = session.RunDrc();
    MoveTo(session, "H1", 100, 120);
    const Judged judged = JudgeHead(session, "H1", before);
    EXPECT_GT(CountByRule(judged.after.violations, "clearance", "hv_clearance", "H1"), 0);
    EXPECT_EQ(CountByRule(judged.scoped.drc.violations, "clearance", "hv_clearance", "H1"),
              CountByRule(judged.after.violations, "clearance", "hv_clearance", "H1"));
}

// An area found by name that is a copper pour, not a rule area: the narrowed lists keep every zone on a board
// whose rules find things by place. T1's 0.8 mm holes planted on GNDPOUR. M5-T11's gate: `drill_out_of_range`
// is not shown by the proof yet, so the scoped answer leaves it to the full DRC (and gives none); this case
// still shows the full DRC finds both, so it can bring the type back once a proof run shows it (B628).
TEST(ScopedDrcRulesTest, AreaFoundByNameIsAPour)
{
    Session session(test_boards::FindTestBoard(k_board).path, Options());
    const DrcResult before = session.RunDrc();
    MoveTo(session, "T1", 120, 330);
    const Judged judged = JudgeHead(session, "T1", before);
    EXPECT_EQ(CountByRule(judged.after.violations, "drill_out_of_range", "pour_holes", "T1"), 2);
    EXPECT_EQ(CountByRule(judged.scoped.drc.violations, "drill_out_of_range", "pour_holes", "T1"), 0);
    EXPECT_TRUE(std::ranges::any_of(judged.scoped.typesNotChecked, [](const kicad::TypeNotChecked& type) {
        return type.type == "drill_out_of_range" && type.reason == kicad::NotCheckedReason::k_NotShownYet;
    }));
}

// A courtyard found by name moves with its part: R2 planted over the via at (20, 16). The via never moves,
// yet its finding comes with R2's move and goes with its undo; both are in the scoped answer's place view.
TEST(ScopedDrcRulesTest, CourtyardFoundByNameJudgesWhatIsUnderIt)
{
    Session session(test_boards::FindTestBoard(k_board).path, Options());
    const DrcResult before = session.RunDrc();
    const std::uint64_t start = session.GetHeadRevision();
    MoveTo(session, "R2", 200, 170);
    const Judged moved = JudgeHead(session, "R2", before);
    const std::string via(k_viaUnderR2);
    EXPECT_TRUE(Names(moved.after.violations, "items_not_allowed", via)) << "the case shows nothing";
    EXPECT_TRUE(Names(moved.scoped.drc.violations, "items_not_allowed", via));
    EXPECT_TRUE(std::ranges::binary_search(moved.scoped.placeScope, via));

    ASSERT_TRUE(session.Undo(start, "test: R2 back").isCommitted);
    const Judged back = JudgeHead(session, "R2", moved.after);
    EXPECT_FALSE(Names(back.after.violations, "items_not_allowed", via));
    EXPECT_TRUE(std::ranges::binary_search(back.scoped.placeScope, via)) << "its resolved finding was judged";
}

// A part that carries a keepout (no tracks, no vias): K1 leaves the via at (47, 31) and lands on the track at
// y = 22. Neither item moves; both findings change, and both are judged (the place view).
TEST(ScopedDrcRulesTest, KeepoutCarriedByAPartJudgesItsOldAndNewPlace)
{
    Session session(test_boards::FindTestBoard(k_board).path, Options());
    const kicad::FootprintInfo k1 = Part(session, "K1");
    ASSERT_TRUE(session.GetKeepoutPartIdsConst().contains(k1.id));
    const DrcResult before = session.RunDrc();
    const std::string via(k_viaUnderK1);
    const std::string track(k_trackAtY22);
    ASSERT_TRUE(Names(before.violations, "items_not_allowed", via)) << "K1 should cover the via at load";
    MoveTo(session, "K1", 450, 220);
    const Judged judged = JudgeHead(session, "K1", before);
    EXPECT_FALSE(Names(judged.after.violations, "items_not_allowed", via));
    EXPECT_TRUE(Names(judged.after.violations, "items_not_allowed", track));
    EXPECT_TRUE(Names(judged.scoped.drc.violations, "items_not_allowed", track));
    EXPECT_TRUE(std::ranges::binary_search(judged.scoped.placeScope, via));
    EXPECT_TRUE(std::ranges::binary_search(judged.scoped.placeScope, track));
}

// A part that carries a copper zone: its zone is a pour, so whatever names it is "pending refill", on both
// sides. KiCad unfills a part's zones whenever the part moves (ZONE::OnFootprintTransformed), so after a move
// the zone has no copper to find anything with until a refill (Z1's is unfilled in the file: an undo can't
// give a part's fill back, BACKLOG B477). Z1 planted on R1's pad: no miss, and nothing that names the zone.
TEST(ScopedDrcRulesTest, ZoneCarriedByAPartIsAPour)
{
    Session session(test_boards::FindTestBoard(k_board).path, Options());
    const std::set<std::string>& pours = session.GetPourIdsConst();
    const auto namesZ1Pour = [&pours](const Finding& finding) {
        return std::ranges::any_of(finding.items, [&pours](const auto& item) {
            return item.refdes == "Z1" && pours.contains(item.id);
        });
    };
    const DrcResult before = session.RunDrc();
    MoveTo(session, "Z1", 115, 100);
    const Judged judged = JudgeHead(session, "Z1", before);
    EXPECT_GT(std::ranges::count_if(judged.after.violations,
                                    [](const Finding& finding) { return InvolvesPart(finding, "Z1"); }),
              0)
        << "the planted move made no finding about Z1: the case shows nothing";
    EXPECT_EQ(std::ranges::count_if(judged.after.violations, namesZ1Pour), 0);
    EXPECT_EQ(std::ranges::count_if(judged.scoped.drc.violations, namesZ1Pour), 0);
}

// A fromTo() rule that sets only a length (which only a full DRC checks) changes nothing: the board's own
// file has one, and the answer lists no type for it. It only guards against the check catching too many
// rules: with no fromTo() code at all it would pass too (the next case shows the code at work).
TEST(ScopedDrcRulesTest, FromToRuleOfALengthChangesNothing)
{
    Session session(test_boards::FindTestBoard(k_board).path, Options());
    MoveTo(session, "R1", 110, 100);
    const kernel::ScopedDrcAnswer answer = session.RunScopedDrc();
    ASSERT_FALSE(answer.error.has_value());
    EXPECT_FALSE(answer.check.checkedTypes.empty());
    EXPECT_TRUE(std::ranges::none_of(answer.check.typesNotChecked, [](const kicad::TypeNotChecked& type) {
        return type.reason == kicad::NotCheckedReason::k_FromToRule;
    }));
}

// A copy of the board with a rules file whose fromTo() rule sets a clearance: the scoped run can't promise
// anything there (the rule's answer comes from a cache only a full DRC builds, and changes along a touched
// net), so every type is "not checked" and no finding is given.
// A copy of custom-rules in a fresh folder, with `rules` as its rules file (none if empty). Removed with the
// object.
class BoardCopy
{
public:
    BoardCopy(const std::string_view folderName, const std::string& rules)
        : m_folder(std::filesystem::path(testing::TempDir()) / folderName)
    {
        const std::filesystem::path board = test_boards::FindTestBoard(k_board).path;
        std::filesystem::remove_all(m_folder);
        std::filesystem::create_directories(m_folder);
        for (const std::string_view extension : {".kicad_pcb", ".kicad_pro"}) {
            std::filesystem::copy_file(std::filesystem::path(board).replace_extension(extension),
                                       m_folder / (std::string(k_board) + std::string(extension)));
        }
        if (!rules.empty()) {
            std::ofstream(m_folder / (std::string(k_board) + ".kicad_dru")) << rules;
        }
    }
    ~BoardCopy()
    {
        std::error_code ignored; // a destructor never throws; a left-over folder in TempDir is harmless
        std::filesystem::remove_all(m_folder, ignored);
    }
    BoardCopy(const BoardCopy&) = delete;
    BoardCopy& operator=(const BoardCopy&) = delete;
    BoardCopy(BoardCopy&&) = delete;
    BoardCopy& operator=(BoardCopy&&) = delete;

    [[nodiscard]] std::filesystem::path Board() const
    {
        return m_folder / (std::string(k_board) + ".kicad_pcb");
    }

private:
    std::filesystem::path m_folder;
};

// The scoped answer after H1 is planted, on the board at `path` (one session at a time: one board per process
// at a time, as everywhere in these tests).
kernel::ScopedDrcAnswer AnswerAfterH1(const std::filesystem::path& path)
{
    Session session(path, Options());
    MoveTo(session, "H1", 100, 120);
    return session.RunScopedDrc();
}

// Every type `plain` checks is listed not checked in `answer`, with `reason`, and `answer` checks nothing.
void ExpectNothingChecked(const kernel::ScopedDrcAnswer& plain, const kernel::ScopedDrcAnswer& answer,
                          const kicad::NotCheckedReason reason)
{
    ASSERT_FALSE(answer.error.has_value());
    EXPECT_TRUE(answer.check.checkedTypes.empty());
    EXPECT_TRUE(answer.check.drc.violations.empty());
    ASSERT_FALSE(plain.check.checkedTypes.empty());
    for (const std::string& type : plain.check.checkedTypes) {
        const auto listed =
            std::ranges::find(answer.check.typesNotChecked, type, &kicad::TypeNotChecked::type);
        ASSERT_NE(listed, answer.check.typesNotChecked.end()) << type;
        EXPECT_EQ(listed->reason, reason) << type;
    }
}

// A copy of the board with a rules file whose fromTo() rule sets a clearance: the scoped run can't promise
// anything there (the rule's answer comes from a cache only a full DRC builds, and changes along a touched
// net), so every type is "not checked" and no finding is given.
TEST(ScopedDrcRulesTest, FromToRuleOfAClearanceLeavesEveryTypeToTheFullDrc)
{
    const BoardCopy copy("perfboard-fromto-rule", "(version 1)\n(rule \"fromto_gap\" (condition "
                                                  "\"A.fromTo('R1-1', 'R3-1')\")\n"
                                                  "    (constraint clearance (min 0.5mm)))\n");
    ExpectNothingChecked(AnswerAfterH1(test_boards::FindTestBoard(k_board).path), AnswerAfterH1(copy.Board()),
                         kicad::NotCheckedReason::k_FromToRule);
}

// M5-T8a's review: a rules file that doesn't read must not stop the board from opening. KiCad's engine then
// keeps its own rules only, and its full DRC runs with them; the scoped answer checks nothing, with the
// reason.
TEST(ScopedDrcRulesTest, RulesFileThatDoesNotReadLeavesEveryTypeToTheFullDrc)
{
    const BoardCopy copy(
        "perfboard-broken-rules",
        "(version 1)\n(rule \"broken\" (condition \"A.NetName ==\") (constraint clearance\n");
    ExpectNothingChecked(AnswerAfterH1(test_boards::FindTestBoard(k_board).path), AnswerAfterH1(copy.Board()),
                         kicad::NotCheckedReason::k_RulesUnreadable);
    Session session(copy.Board(), Options());
    const DrcResult full = session.RunDrc();
    EXPECT_TRUE(full.failure.empty()) << full.failure;
    EXPECT_GT(full.violations.size(), 0U);
}

// M5-T8a's review: KiCad keeps 1 mm round a barcode by a rule of its own ("barcode visual separation
// default", drc_engine.cpp), and a full DRC's physical_clearance check runs for it even with no physical rule
// of the user's. On a copy with no rules file, R3 planted with its silk reference 0.2 mm from the barcode:
// the full DRC's clearance finding is in the scoped answer.
TEST(ScopedDrcRulesTest, BarcodeKeepsItsClearanceWithNoRuleOfTheUsers)
{
    const BoardCopy copy("perfboard-barcode", "");
    Session session(copy.Board(), Options());
    const DrcResult before = session.RunDrc();
    MoveTo(session, "R3", 180, 252);
    const Judged judged = JudgeHead(session, "R3", before);
    const std::string barcode(k_barcode);
    const auto aroundBarcode = [&barcode](const Finding& finding) {
        return finding.type == "clearance" && finding.message.find("barcode") != std::string::npos &&
               InvolvesPart(finding, "R3") &&
               std::ranges::any_of(finding.items,
                                   [&barcode](const auto& item) { return item.id == barcode; });
    };
    EXPECT_GT(std::ranges::count_if(judged.after.violations, aroundBarcode), 0) << "the case shows nothing";
    EXPECT_EQ(std::ranges::count_if(judged.scoped.drc.violations, aroundBarcode),
              std::ranges::count_if(judged.after.violations, aroundBarcode));
}

// B248: X1's pad (no net) sits on a via of FLOAT that also touches GNDPOUR. Moving X1 away leaves the via
// touching only the pour, so KiCad gives it the pour's net in the edit (patch 0006), and marks both nets for
// the ratsnest: neither is X1's, so only patch 0006's own lines do. FLOAT's line from the via to Y1 must go
// at once: the ratsnest after the edit equals the one a full rebuild gives (a full DRC rebuilds
// connectivity).
TEST(ScopedDrcRulesTest, ViaLeftOnAPourTakesItsNetAndTheRatsnestIsFresh)
{
    Session session(test_boards::FindTestBoard(k_board).path, Options());
    const auto floatLines = [&session] {
        const std::vector<kicad::UnroutedConnection> unrouted = session.ViewUnrouted();
        return std::ranges::count(unrouted, std::string("FLOAT"), &kicad::UnroutedConnection::net);
    };
    ASSERT_EQ(floatLines(), 1) << "the via at (8, 36) should be on FLOAT at load, its line to Y1 unrouted";
    const DrcResult before = session.RunDrc();
    MoveTo(session, "X1", 80, 260);
    const std::vector<kicad::NetChange> changes = ReNettedByLastEdit(session);
    EXPECT_TRUE(std::ranges::any_of(changes, [](const kicad::NetChange& change) {
        return change.itemId == k_viaOnThePour;
    })) << "KiCad didn't give the via another net in the edit";
    const std::vector<kicad::UnroutedConnection> afterEdit = session.ViewUnrouted();
    EXPECT_EQ(floatLines(), 0);
    static_cast<void>(JudgeHead(session, "X1", before)); // its full DRC rebuilds connectivity
    EXPECT_EQ(session.ViewUnrouted(), afterEdit) << "the ratsnest after the edit was stale";
}

} // namespace
} // namespace perfboard::oracle
