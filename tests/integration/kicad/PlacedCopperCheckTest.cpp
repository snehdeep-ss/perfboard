// L1-P1: the copper check after the placement search (kicad::CheckPlacedCopper), on a private copy.
//
// - On tests/boards/placement-blind-copper, with R1 to R5 first moved where nothing is near, putting them
// back
//   where the file has them is one try with exactly the five findings of shapes A to E, each new; a try that
//   moves them to other free places is clean, and the check stops there.
// - The copy judges as the live board does (the lead's addition 1): the scoped check of every part gives the
//   same findings on the copy as on the live board, on a board with net classes and pours (One-Air-Max) and
//   one with a rules file (custom-rules).
// - Old tracks: a moved pad on a track that isn't locked is counted apart and leaves the try clean; on the
// same
//   board with every track and via locked, the same finding makes the try unclean.
// - The check draws no KiCad ID on the calling thread and leaves the board's fingerprint as it was.
// - A cancel before the base, or between tries, stops it with the tries checked so far.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/PlacedCopperCheck.hpp"

#include "Deadline.hpp"
#include "TestBoards.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ScopedDrc.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

using perfboard::core::Nm;
using perfboard::kicad::BoardEditor;
using perfboard::kicad::BoardInspector;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::CopperCheckResult;
using perfboard::kicad::CopperTry;
using perfboard::kicad::PlacementChange;
using perfboard::kicad::PointNm;
using perfboard::test_time::Deadline;

constexpr std::chrono::seconds k_limit{300};

std::filesystem::path BlindCopperBoard()
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) /
           "tests/boards/placement-blind-copper/placement-blind-copper.kicad_pcb";
}

PointNm Mm(const double x, const double y)
{
    return {Nm(static_cast<std::int64_t>(x * 1e6)), Nm(static_cast<std::int64_t>(y * 1e6))};
}

PlacementChange MoveTo(const std::string& id, const PointNm& anchor)
{
    PlacementChange change;
    change.footprintId = id;
    change.anchor = anchor;
    return change;
}

std::string IdOf(const BoardEditor& editor, const std::string& refdes)
{
    const std::vector<std::string> ids = editor.FindFootprintsByReference(refdes);
    EXPECT_EQ(ids.size(), 1U) << refdes;
    return ids.empty() ? std::string() : ids.front();
}

// The five parts of the blind-copper board, each with its place in the file and two free places.
struct Moved
{
    std::string refdes;
    PointNm inFile;
    PointNm apart;
    PointNm elsewhere;
};

std::vector<Moved> FiveParts()
{
    return {
        {"R1", Mm(10, 13.4), Mm(20, 20), Mm(20, 24)},  {"R2", Mm(32.6, 10), Mm(28, 20), Mm(28, 24)},
        {"R3", Mm(11.8, 31), Mm(36, 20), Mm(36, 24)},  {"R4", Mm(30, 30), Mm(44, 20), Mm(44, 24)},
        {"R5", Mm(53.35, 10), Mm(52, 20), Mm(52, 24)},
    };
}

// The five parts moved to `where`'s place as one try.
CopperTry TryOf(const BoardEditor& editor, PointNm Moved::*where)
{
    CopperTry one;
    for (const Moved& part : FiveParts()) {
        const std::string id = IdOf(editor, part.refdes);
        one.changes.push_back(MoveTo(id, part.*where));
        one.movedPartIds.push_back(id);
    }
    return one;
}

// The blind-copper board with R1 to R5 apart (a commit on the test's own board, on this thread).
void MoveApart(BoardEditor& editor)
{
    std::vector<PlacementChange> changes;
    for (const Moved& part : FiveParts()) {
        changes.push_back(MoveTo(IdOf(editor, part.refdes), part.apart));
    }
    static_cast<void>(editor.ApplyPlacements(changes));
}

// A finding as these tests name it: its type and its parts' refdes, sorted ("" for an item of no part).
using Named = std::pair<std::string, std::multiset<std::string>>;

std::set<Named> NamesOf(const std::vector<BoardInspector::DrcViolation>& findings)
{
    std::set<Named> names;
    for (const BoardInspector::DrcViolation& finding : findings) {
        std::multiset<std::string> parts;
        for (const BoardInspector::ViolationItem& item : finding.items) {
            parts.insert(item.refdes);
        }
        names.insert({finding.type, parts});
    }
    return names;
}

TEST(PlacedCopperCheckTest, FindsTheFiveShapesAsNewAndStopsAtTheFirstCleanTry)
{
    const Deadline deadline(k_limit, "PlacedCopperCheckTest five shapes");
    BoardLoader loaded(BlindCopperBoard());
    BoardEditor editor(loaded.GetBoard());
    MoveApart(editor);
    const CopperCheckResult result = perfboard::kicad::CheckPlacedCopper(
        loaded.GetBoard(), {TryOf(editor, &Moved::inFile), TryOf(editor, &Moved::elsewhere)});
    ASSERT_EQ(result.tries.size(), 2U);
    EXPECT_FALSE(result.isCancelled);
    EXPECT_FALSE(result.hasPours);
    const std::set<Named> expected{
        {"shorting_items", {"R1", "U1"}}, // A: pads out of U1's courtyard on R1's pad
        {"clearance", {"R2", "RV1"}},     // B: the net class Wide's clearance
        {"clearance", {"G1", "R3"}},      // C: R3 on the logo's copper
        {"clearance", {"", "R4"}},        // D: R4 on the board's own copper text
        {"hole_clearance", {"MH1", "R5"}} // E: R5 inside the mounting hole's own clearance
    };
    // Each shape once at least (a part's two pads may each give one); nothing between other parts.
    const std::set<Named> found = NamesOf(result.tries[0].findings);
    for (const Named& shape : expected) {
        EXPECT_TRUE(found.contains(shape))
            << shape.first << " between " << *shape.second.begin() << " and " << *shape.second.rbegin();
    }
    for (const Named& one : found) {
        EXPECT_TRUE(
            std::ranges::any_of(expected, [&one](const Named& shape) { return shape.second == one.second; }))
            << one.first << " between " << *one.second.begin() << " and " << *one.second.rbegin();
    }
    EXPECT_TRUE(result.tries[0].oldTrackFindings.empty());
    EXPECT_TRUE(result.tries[1].IsClean());
    EXPECT_EQ(result.FindCleanTry(), 1);
    // The live board is where it was: the parts apart.
    for (const Moved& part : FiveParts()) {
        EXPECT_EQ(editor.GetFootprintInfo(IdOf(editor, part.refdes)).placement.anchor, part.apart)
            << part.refdes;
    }
}

// One try that moves only `refdes` to `where`.
CopperTry OneMove(const BoardEditor& editor, const std::string& refdes, const PointNm& where)
{
    CopperTry one;
    const std::string id = IdOf(editor, refdes);
    one.changes.push_back(MoveTo(id, where));
    one.movedPartIds.push_back(id);
    return one;
}

// The lead's rule (L1-P1's review): a finding that names a moved part counts, even if the board as given had
// the same one. The board as given has R5 inside the mounting hole's own clearance (shape E); a try that
// moves R5 by 0.05 mm keeps it there, and that counts: the placement put R5 there.
TEST(PlacedCopperCheckTest, AMovedPartPutBackIntoAClearanceItBrokeIsCounted)
{
    const Deadline deadline(k_limit, "PlacedCopperCheckTest put back");
    BoardLoader loaded(BlindCopperBoard());
    const BoardEditor editor(loaded.GetBoard());
    const CopperCheckResult result =
        perfboard::kicad::CheckPlacedCopper(loaded.GetBoard(), {OneMove(editor, "R5", Mm(53.40, 10))});
    ASSERT_EQ(result.tries.size(), 1U);
    EXPECT_TRUE(NamesOf(result.tries[0].findings).contains(Named{"hole_clearance", {"MH1", "R5"}}));
}

// The blind-copper board with R1's own two pads put on each other, on two nets (A1, A2): a finding inside one
// part. Written to a temp folder.
class InsidePartBoard
{
public:
    InsidePartBoard()
        : m_folder(std::filesystem::temp_directory_path() /
                   ("perfboard-copper-inside-" + std::to_string(::getpid())))
    {
        std::filesystem::remove_all(m_folder);
        std::filesystem::create_directories(m_folder);
        const std::ifstream in(BlindCopperBoard());
        std::stringstream read;
        read << in.rdbuf();
        std::string text = read.str();
        const std::size_t r1 = text.find("(tstamp 1A000002)");
        const std::string pad1 = "(pad 1 smd rect (at -0.8 0) (size 0.9 0.95) (layers F.Cu F.Paste F.Mask) )";
        const std::string pad2 = "(pad 2 smd rect (at 0.8 0)";
        const std::size_t at1 = text.find(pad1, r1);
        EXPECT_NE(at1, std::string::npos);
        text.replace(at1, pad1.size(),
                     "(pad 1 smd rect (at -0.8 0) (size 0.9 0.95) (layers F.Cu F.Paste F.Mask) (net 1 A1))");
        const std::size_t at2 = text.find(pad2, r1);
        EXPECT_NE(at2, std::string::npos);
        text.replace(at2, pad2.size(), "(pad 2 smd rect (at -0.4 0)");
        std::ofstream(m_folder / "inside.kicad_pcb") << text;
    }
    ~InsidePartBoard() { std::filesystem::remove_all(m_folder); }
    InsidePartBoard(const InsidePartBoard&) = delete;
    InsidePartBoard& operator=(const InsidePartBoard&) = delete;
    InsidePartBoard(InsidePartBoard&&) = delete;
    InsidePartBoard& operator=(InsidePartBoard&&) = delete;

    [[nodiscard]] std::filesystem::path GetBoardConst() const { return m_folder / "inside.kicad_pcb"; }

private:
    std::filesystem::path m_folder;
};

// A finding whose items all belong to one moved part moved with it: the placement did not make it, so it is
// not counted. R1 (its own pads on each other) moved to a free place is a clean try.
TEST(PlacedCopperCheckTest, AFindingInsideOneMovedPartIsNotCounted)
{
    const Deadline deadline(k_limit, "PlacedCopperCheckTest inside one part");
    const InsidePartBoard inside;
    BoardLoader loaded(inside.GetBoardConst());
    const BoardEditor editor(loaded.GetBoard());
    const std::string r1 = IdOf(editor, "R1");
    // The finding is there, inside R1 alone (not a vacuous check).
    const std::set<Named> onR1 =
        NamesOf(perfboard::kicad::RunScopedDrcOnCopy(loaded.GetBoard(), {r1}).findings);
    EXPECT_TRUE(std::ranges::any_of(
        onR1, [](const Named& one) { return one.second == std::multiset<std::string>{"R1", "R1"}; }));
    const CopperCheckResult result =
        perfboard::kicad::CheckPlacedCopper(loaded.GetBoard(), {OneMove(editor, "R1", Mm(20, 20))});
    ASSERT_EQ(result.tries.size(), 1U);
    EXPECT_TRUE(result.tries[0].IsClean()) << result.tries[0].findings.size() << " counted";
}

// The copy is put back between tries (the review's item 6): try 1 moves R1 to (20, 20) and R5 a little (R5
// stays in MH1's clearance, so try 1 is not clean and the check goes on); try 2 moves only R3 to (20, 20). If
// try 1 were left on the copy, R3 would lie on R1 there.
TEST(PlacedCopperCheckTest, TheCopyIsPutBackBetweenTries)
{
    const Deadline deadline(k_limit, "PlacedCopperCheckTest put back between tries");
    BoardLoader loaded(BlindCopperBoard());
    const BoardEditor editor(loaded.GetBoard());
    CopperTry first = OneMove(editor, "R1", Mm(20, 20));
    const CopperTry r5 = OneMove(editor, "R5", Mm(53.40, 10));
    first.changes.push_back(r5.changes.front());
    first.movedPartIds.push_back(r5.movedPartIds.front());
    const CopperCheckResult result =
        perfboard::kicad::CheckPlacedCopper(loaded.GetBoard(), {first, OneMove(editor, "R3", Mm(20, 20))});
    ASSERT_EQ(result.tries.size(), 2U);
    EXPECT_FALSE(result.tries[0].IsClean());
    EXPECT_TRUE(result.tries[1].IsClean()) << result.tries[1].findings.size() << " counted";
}

// A finding as the copy and the live board must both give it (and the live board before and after a check).
using Judged = std::tuple<std::string, std::string, bool, bool, std::vector<std::string>, std::int64_t,
                          std::int64_t, int>;

std::vector<Judged> JudgedOf(const std::vector<BoardInspector::DrcViolation>& findings)
{
    std::vector<Judged> judged;
    for (const BoardInspector::DrcViolation& finding : findings) {
        std::vector<std::string> ids;
        ids.reserve(finding.items.size());
        for (const BoardInspector::ViolationItem& item : finding.items) {
            ids.push_back(item.id);
        }
        judged.emplace_back(finding.type, finding.message, finding.isError, finding.isExcluded, ids,
                            finding.xNm, finding.yNm, finding.layer);
    }
    std::ranges::sort(judged);
    return judged;
}

class CopyJudgesAsLive : public testing::TestWithParam<std::string>
{
};

TEST_P(CopyJudgesAsLive, TheScopedCheckOfEveryPartIsTheSameOnTheCopy)
{
    const Deadline deadline(k_limit, "PlacedCopperCheckTest copy as live");
    BoardLoader loaded(perfboard::test_boards::FindTestBoard(GetParam()).path);
    const BoardEditor editor(loaded.GetBoard());
    std::vector<std::string> every;
    for (const perfboard::kicad::FootprintInfo& part : editor.ListFootprints()) {
        every.push_back(part.id);
    }
    const perfboard::kicad::ScopedDrc live(loaded.GetBoard());
    const std::vector<Judged> onLive = JudgedOf(live.RunOnParts(every).drc.violations);
    const perfboard::kicad::CopyCheck onCopy = perfboard::kicad::RunScopedDrcOnCopy(loaded.GetBoard(), every);
    EXPECT_FALSE(onLive.empty()); // not a vacuous check: both boards have findings as shipped
    EXPECT_EQ(JudgedOf(onCopy.findings), onLive);
    std::cout << GetParam() << ": save " << onCopy.saveMs << " ms, private load " << onCopy.loadMs
              << " ms, the check of every part " << onCopy.checkMs << " ms\n";
}

INSTANTIATE_TEST_SUITE_P(Boards, CopyJudgesAsLive, testing::Values("One-Air-Max", "custom-rules"),
                         [](const testing::TestParamInfo<std::string>& board) {
                             std::string name = board.param;
                             std::erase(name, '-');
                             return name;
                         });

// ecc83 copied to a temp folder, with every track and via locked if `isLocked` (the file format's legacy
// "locked" word, which KiCad's parser reads).
class Ecc83Copy
{
public:
    explicit Ecc83Copy(const bool isLocked)
        : m_folder(std::filesystem::temp_directory_path() /
                   ("perfboard-copper-check-test-" + std::to_string(::getpid())))
    {
        std::filesystem::remove_all(m_folder);
        std::filesystem::create_directories(m_folder);
        const std::filesystem::path source = perfboard::test_boards::FindTestBoard("ecc83-pp").path;
        std::filesystem::copy_file(std::filesystem::path(source).replace_extension(".kicad_pro"),
                                   m_folder / "ecc83-pp.kicad_pro");
        const std::ifstream in(source);
        std::stringstream read;
        read << in.rdbuf();
        std::string text = read.str();
        if (isLocked) {
            for (const std::string word : {"(segment\n", "(via\n"}) {
                const std::string locked = word.substr(0, word.size() - 1) + " locked\n";
                for (std::size_t at = text.find(word); at != std::string::npos;
                     at = text.find(word, at + 1)) {
                    text.replace(at, word.size(), locked);
                }
            }
        }
        std::ofstream(m_folder / "ecc83-pp.kicad_pcb") << text;
    }
    ~Ecc83Copy() { std::filesystem::remove_all(m_folder); }
    Ecc83Copy(const Ecc83Copy&) = delete;
    Ecc83Copy& operator=(const Ecc83Copy&) = delete;
    Ecc83Copy(Ecc83Copy&&) = delete;
    Ecc83Copy& operator=(Ecc83Copy&&) = delete;

    [[nodiscard]] std::filesystem::path GetBoardConst() const { return m_folder / "ecc83-pp.kicad_pcb"; }

private:
    std::filesystem::path m_folder;
};

// R1's first pad put on the track from C1's first pad (net 2, B.Cu, 0.8 mm wide).
CopperCheckResult R1OnATrack(const bool isLocked)
{
    const Ecc83Copy copy(isLocked);
    BoardLoader loaded(copy.GetBoardConst());
    const BoardEditor editor(loaded.GetBoard());
    const std::string r1 = IdOf(editor, "R1");
    CopperTry one;
    one.changes.push_back(MoveTo(r1, Mm(140.5, 99.695)));
    one.movedPartIds.push_back(r1);
    return perfboard::kicad::CheckPlacedCopper(loaded.GetBoard(), {one});
}

TEST(PlacedCopperCheckTest, AnUnlockedOldTrackIsCountedApartALockedOneRefuses)
{
    const Deadline deadline(k_limit, "PlacedCopperCheckTest old tracks");
    const CopperCheckResult unlocked = R1OnATrack(false);
    const CopperCheckResult locked = R1OnATrack(true);
    ASSERT_EQ(unlocked.tries.size(), 1U);
    ASSERT_EQ(locked.tries.size(), 1U);
    EXPECT_FALSE(unlocked.tries[0].oldTrackFindings.empty()); // R1's pad on the net-2 track
    EXPECT_TRUE(locked.tries[0].oldTrackFindings.empty());
    EXPECT_EQ(locked.tries[0].findings.size(),
              unlocked.tries[0].findings.size() + unlocked.tries[0].oldTrackFindings.size());
}

// After a check, the live board's own full DRC and scoped DRC run on its own engine, and find what they found
// before it (KiCad's DRC providers are one set for the process: the copy's engine took them over, B753).
TEST(PlacedCopperCheckTest, TheLiveBoardsDrcRunsAsBeforeAfterACheck)
{
    const Deadline deadline(k_limit, "PlacedCopperCheckTest live DRC after");
    BoardLoader loaded(BlindCopperBoard());
    BoardEditor editor(loaded.GetBoard());
    MoveApart(editor);
    std::vector<std::string> movable;
    for (const Moved& part : FiveParts()) {
        movable.push_back(IdOf(editor, part.refdes));
    }
    const std::vector<Judged> fullBefore =
        JudgedOf(BoardInspector(loaded.GetBoard()).RunFullDrc().violations);
    const perfboard::kicad::ScopedDrc live(loaded.GetBoard());
    const std::vector<Judged> scopedBefore = JudgedOf(live.RunOnParts(movable).drc.violations);
    static_cast<void>(
        perfboard::kicad::CheckPlacedCopper(loaded.GetBoard(), {TryOf(editor, &Moved::inFile)}));
    EXPECT_EQ(JudgedOf(BoardInspector(loaded.GetBoard()).RunFullDrc().violations), fullBefore);
    EXPECT_EQ(JudgedOf(live.RunOnParts(movable).drc.violations), scopedBefore);
}

// The next KiCad ID this thread draws and the board's fingerprint, after the blind-copper board's parts are
// moved apart, with or without a check.
std::pair<std::string, perfboard::kicad::BoardFingerprint> AfterMoving(const bool isChecked)
{
    BoardLoader loaded(BlindCopperBoard());
    BoardEditor editor(loaded.GetBoard());
    MoveApart(editor);
    const perfboard::kicad::BoardFingerprint before =
        perfboard::kicad::ComputeBoardFingerprint(loaded.GetBoard());
    if (isChecked) {
        static_cast<void>(
            perfboard::kicad::CheckPlacedCopper(loaded.GetBoard(), {TryOf(editor, &Moved::inFile)}));
    }
    std::string nextId = perfboard::kicad::DrawKicadItemId(); // first: nothing below may draw before it
    EXPECT_EQ(perfboard::kicad::ComputeBoardFingerprint(loaded.GetBoard()), before);
    return {std::move(nextId), before};
}

TEST(PlacedCopperCheckTest, DrawsNoIdOnTheCallingThreadAndChangesNothing)
{
    const Deadline deadline(k_limit, "PlacedCopperCheckTest IDs");
    const auto plain = AfterMoving(false);
    const auto checked = AfterMoving(true);
    EXPECT_EQ(checked.first, plain.first);
    EXPECT_EQ(checked.second, plain.second);
}

TEST(PlacedCopperCheckTest, ACancelStopsWithTheTriesCheckedSoFar)
{
    const Deadline deadline(k_limit, "PlacedCopperCheckTest cancel");
    BoardLoader loaded(BlindCopperBoard());
    BoardEditor editor(loaded.GetBoard());
    MoveApart(editor);
    const std::vector<CopperTry> tries{TryOf(editor, &Moved::inFile), TryOf(editor, &Moved::elsewhere)};
    const CopperCheckResult atOnce =
        perfboard::kicad::CheckPlacedCopper(loaded.GetBoard(), tries, [] { return true; });
    EXPECT_TRUE(atOnce.isCancelled);
    EXPECT_TRUE(atOnce.tries.empty());
    // Asked before the first try and before the second: the second answer is "cancel".
    std::int32_t asked = 0;
    const CopperCheckResult afterOne =
        perfboard::kicad::CheckPlacedCopper(loaded.GetBoard(), tries, [&asked] { return ++asked == 2; });
    EXPECT_TRUE(afterOne.isCancelled);
    ASSERT_EQ(afterOne.tries.size(), 1U);
    EXPECT_FALSE(afterOne.tries[0].IsClean());
    EXPECT_EQ(afterOne.FindCleanTry(), -1);
}

} // namespace
