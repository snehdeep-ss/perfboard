// Session::Analyze (M5-T18) through KiCad: at load its full answer is the analysis library's own on a model
// and copper read straight from the board, as `perfboard-engine hello` reads them (the core boards and the
// planted return-path and too-thin boards); after an edit it sees the part where it stands now and says the
// fills are stale, and an undo gives the first answer back; the pads' copper is read again after a commit; it
// reads only (the fingerprint, the journal and the next KiCad ID drawn are the same with it or without, also
// when the too-thin check reads the pads' copper).
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/analysis/Decoupling.hpp"
#include "perfboard/analysis/NetRoles.hpp"
#include "perfboard/kernel/Analysis.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/CopperReader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/RoutingReader.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

// The value of an optional the test has asserted is there (a throw fails the test if it isn't).
template <typename T> const T& Have(const std::optional<T>& value)
{
    if (!value) {
        throw std::logic_error("the test expected a value here");
    }
    return *value;
}

namespace analysis = perfboard::analysis;
namespace kernel = perfboard::kernel;
namespace kicad = perfboard::kicad;
namespace model = perfboard::model;
namespace test_boards = perfboard::test_boards;
using kernel::AnalysisAnswer;
using kernel::AnalysisAsk;
using kernel::AnalysisKind;
using kernel::Session;

kernel::SessionOptions Options()
{
    return {.engineCommit = "test", .kicadCommit = "test", .shouldFingerprintEntries = false};
}

analysis::NetCurrent Current(const std::string& net, const double milliamps)
{
    const perfboard::calc::Source source{"user", "SessionAnalyzeTest", "a test's current", ""};
    return {net, {milliamps, source}, {20.0, source}};
}

AnalysisAsk Everything(std::vector<analysis::NetCurrent> currents)
{
    AnalysisAsk ask;
    ask.kinds = {AnalysisKind::k_ReturnPath, AnalysisKind::k_PowerLoops, AnalysisKind::k_TooThin};
    ask.currents = std::move(currents);
    ask.shouldListSlow = true;
    return ask;
}

// The currents each board is checked with: One-Air-Max's switch nodes, the planted board's power net.
std::vector<analysis::NetCurrent> CurrentsFor(const std::string& stem)
{
    if (stem == "One-Air-Max") {
        return {Current("/Solar_module/SW1", 3300.0), Current("/Solar_module/SW2", 3300.0)};
    }
    if (stem == "too-thin") {
        return {Current("PWR", 2000.0), Current("NOCUR_NOT_ON_BOARD", 1.0)};
    }
    return {};
}

void ExpectSameLoops(const analysis::PowerLoopsResult& got, const analysis::PowerLoopsResult& want)
{
    EXPECT_EQ(got.hotSpecs, want.hotSpecs);
    EXPECT_EQ(got.hot, want.hot);
    EXPECT_EQ(got.switchNodeNm, want.switchNodeNm);
    EXPECT_EQ(got.decoupling, want.decoupling);
    EXPECT_EQ(got.hotTotalNm, want.hotTotalNm);
    EXPECT_EQ(got.decouplingTotalNm, want.decouplingTotalNm);
}

void ExpectSameTooThin(const analysis::TooThinResult& got, const analysis::TooThinResult& want)
{
    ASSERT_EQ(got.checks.size(), want.checks.size());
    for (std::size_t k = 0; k < got.checks.size(); ++k) {
        EXPECT_EQ(got.checks[k].net, want.checks[k].net);
        EXPECT_EQ(got.checks[k].layer, want.checks[k].layer);
        EXPECT_EQ(got.checks[k].verdict, want.checks[k].verdict);
        EXPECT_EQ(got.checks[k].neededWidth, want.checks[k].neededWidth);
        EXPECT_EQ(got.checks[k].narrowest, want.checks[k].narrowest);
        EXPECT_EQ(got.checks[k].thinPieces, want.checks[k].thinPieces);
        EXPECT_EQ(got.checks[k].why, want.checks[k].why);
    }
    EXPECT_EQ(got.netsWithNoCurrent, want.netsWithNoCurrent);
    EXPECT_EQ(got.givenNotOnBoard, want.givenNotOnBoard);
    EXPECT_EQ(got.tooThinCount, want.tooThinCount);
    EXPECT_EQ(got.coveredCount, want.coveredCount);
    EXPECT_EQ(got.arePadsUsedForCover, want.arePadsUsedForCover);
}

TEST(SessionAnalyzeTest, TheFullAnswerAtLoadIsTheLibrarysOwnOnTheBoardAsRead)
{
    std::vector<test_boards::TestBoard> boards = test_boards::LoadTestBoards({"core"});
    boards.push_back(test_boards::FindTestBoard("return-path"));
    boards.push_back(test_boards::FindTestBoard("too-thin"));
    for (const test_boards::TestBoard& board : boards) {
        SCOPED_TRACE(board.path.string());
        Session session(board.path, Options());
        const std::vector<analysis::NetCurrent> currents = CurrentsFor(board.path.stem().string());
        const AnalysisAnswer answer = session.Analyze(Everything(currents));
        ASSERT_FALSE(answer.error.has_value());
        ASSERT_TRUE(answer.powerLoops && answer.returnPath && answer.tooThin);

        // `hello`'s way: the board as read, its copper, its pads when currents are given.
        BOARD& kicadBoard = session.GetBoardForTests();
        const model::Board built = kicad::BuildModel(kicadBoard).model;
        const model::Copper copper = kicad::ReadCopper(kicadBoard, built);
        const std::vector<analysis::NetRoleInfo> roles = analysis::FindNetRoles(built);
        const analysis::PowerLoopsResult loops = analysis::MeasurePowerLoops(
            built, analysis::FindHotLoops(built), analysis::FindDecoupling(built, roles, &built).pairs);
        ExpectSameLoops(Have(answer.powerLoops).loops, loops);

        analysis::ReturnPathResult path = analysis::FindReturnPathProblems(built, copper, roles);
        std::ranges::stable_partition(path.gaps, [](const auto& gap) { return gap.likelyFast.has_value(); });
        std::ranges::stable_partition(path.layerChanges,
                                      [](const auto& change) { return change.likelyFast.has_value(); });
        EXPECT_EQ(Have(answer.returnPath).result, path);

        const std::optional<model::RoutingFacts> pads =
            currents.empty() ? std::nullopt : std::optional(kicad::ReadRouting(kicadBoard, built));
        ExpectSameTooThin(
            Have(answer.tooThin).result,
            analysis::FindTooThinTracks(built, copper, currents, pads ? &pads.value() : nullptr));
        EXPECT_EQ(Have(answer.tooThin).switchNodes.size(), loops.hotSpecs.size());
        EXPECT_FALSE(answer.areFillsStale);
        EXPECT_EQ(answer.revision, 0U);
    }
}

kicad::FootprintInfo Part(const Session& session, const std::string& refdes)
{
    const std::vector<kicad::FootprintInfo> parts = session.ListFootprints();
    const auto found = std::ranges::find(parts, refdes, &kicad::FootprintInfo::refdes);
    if (found == parts.end()) {
        throw std::runtime_error("the board has no " + refdes);
    }
    return *found;
}

void MoveBy(Session& session, const std::string& refdes, const std::int64_t dxNm)
{
    const kicad::FootprintInfo part = Part(session, refdes);
    kernel::PlaceAt place;
    place.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = part.id};
    place.position = part.placement.anchor;
    place.position.x = place.position.x + perfboard::core::Nm(dxNm);
    place.rotation = part.placement.angle;
    kernel::Transaction transaction;
    transaction.intent = "test: move " + refdes;
    transaction.ops.push_back({.opId = "move", .rationale = {}, .sources = {}, .kind = place});
    ASSERT_TRUE(session.Apply(transaction).isCommitted) << refdes;
}

// An edit moves a hot loop's capacitor: the loop is measured where it stands now, the fills are said stale
// since the edit; the undo gives the loaded answer back.
TEST(SessionAnalyzeTest, AnEditIsSeenAndTheFillsAreSaidStale)
{
    Session session(test_boards::FindTestBoard("One-Air-Max").path, Options());
    AnalysisAsk ask;
    ask.kinds = {AnalysisKind::k_PowerLoops, AnalysisKind::k_ReturnPath};
    ask.scope = AnalysisAsk::Scope::k_Items;
    ask.items = {{.kind = kernel::ItemRef::Kind::k_Refdes, .value = "U5"}};
    const AnalysisAnswer before = session.Analyze(ask);
    ASSERT_TRUE(before.powerLoops.has_value());
    ASSERT_EQ(Have(before.powerLoops).loops.hot.size(), 2U); // U5's two sides
    MoveBy(session, "C37", 5'000'000);                       // the PMID side's capacitor
    const AnalysisAnswer after = session.Analyze(ask);
    ASSERT_TRUE(after.powerLoops.has_value());
    EXPECT_NE(Have(after.powerLoops).loops.hot,
              Have(before.powerLoops).loops.hot); // measured where C37 stands now
    EXPECT_TRUE(after.areFillsStale);
    EXPECT_TRUE(Have(after.returnPath).result.areFillsStale);
    EXPECT_EQ(after.pours.staleSince, std::optional<std::uint64_t>(1));
    EXPECT_EQ(after.revision, 1U);
    ASSERT_TRUE(session.Undo(0, "test: undo").isCommitted);
    const AnalysisAnswer undone = session.Analyze(ask);
    ExpectSameLoops(Have(undone.powerLoops).loops, Have(before.powerLoops).loops);
    EXPECT_FALSE(undone.areFillsStale);
    EXPECT_EQ(Have(undone.returnPath).result, Have(before.returnPath).result);
}

// The pads' copper is read again after a commit (B813): on the too-thin board NECK's thin track on F.Cu lies
// wholly in J1's one SMD pad, so it reads "covered". J1 flipped where it stands puts that pad on B.Cu at the
// same place (the own-copper test takes places from the model, layers from the pad read), so the same ask
// must judge the track. A pad read kept from before the flip would still say covered.
TEST(SessionAnalyzeTest, ThePadsAreReadAgainAfterACommit)
{
    Session session(test_boards::FindTestBoard("too-thin").path, Options());
    const model::Board built = kicad::BuildModel(session.GetBoardForTests()).model;
    const std::vector<std::string>& nets = built.GetDesignConst().netNames;
    const auto neck = static_cast<std::uint32_t>(std::ranges::find(nets, "NECK") - nets.begin());
    ASSERT_LT(neck, nets.size());
    AnalysisAsk ask;
    ask.kinds = {AnalysisKind::k_TooThin};
    ask.currents = {Current("NECK", 2000.0)};
    const auto neckVerdict = [&] {
        const AnalysisAnswer answer = session.Analyze(ask);
        const std::vector<analysis::LayerWidthCheck>& checks = Have(answer.tooThin).result.checks;
        const auto found = std::ranges::find(checks, neck, [](const auto& check) { return check.net.value; });
        if (found == checks.end()) {
            throw std::runtime_error("no check of NECK");
        }
        return found->verdict;
    };
    EXPECT_EQ(neckVerdict(), analysis::WidthVerdict::k_CoveredNotJudged);
    const kicad::FootprintInfo part = Part(session, "J1");
    kernel::PlaceAt flip;
    flip.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = part.id};
    flip.position = part.placement.anchor;
    flip.rotation = part.placement.angle;
    flip.side = kernel::Side::k_Bottom;
    kernel::Transaction transaction;
    transaction.intent = "test: flip J1";
    transaction.ops.push_back({.opId = "flip", .rationale = {}, .sources = {}, .kind = flip});
    ASSERT_TRUE(session.Apply(transaction).isCommitted);
    EXPECT_EQ(neckVerdict(), analysis::WidthVerdict::k_TooThin);
}

// What a session does before the same edit, for the next-ID check below.
enum class Before : std::uint8_t { k_Nothing, k_Copper, k_AnalyzeNoCurrents, k_AnalyzeWithCurrents };

std::string NextIdAfter(const Before before)
{
    Session session(test_boards::FindTestBoard("ecc83-pp").path, Options());
    switch (before) {
    case Before::k_Nothing:
        break;
    case Before::k_Copper:
        static_cast<void>(session.GetCopperConst());
        break;
    case Before::k_AnalyzeNoCurrents:
        EXPECT_FALSE(session.Analyze(Everything({})).error.has_value());
        break;
    case Before::k_AnalyzeWithCurrents:
        EXPECT_TRUE(
            Have(session.Analyze(Everything({Current("NOSUCH", 1.0)})).tooThin).result.arePadsUsedForCover);
        break;
    }
    MoveBy(session, "C1", 2'000'000);
    return kicad::DrawKicadItemId();
}

// Analyze reads only: the same fingerprint and journal after it, and the same next KiCad ID drawn after the
// same edit with it or without (B447), also with the too-thin check reading the pads' copper.
TEST(SessionAnalyzeTest, ItReadsOnly)
{
    {
        Session session(test_boards::FindTestBoard("ecc83-pp").path, Options());
        const kicad::BoardFingerprint fingerprint = session.ComputeFingerprint();
        const std::size_t entries = session.GetJournalConst().GetEntriesConst().size();
        EXPECT_FALSE(session.Analyze(Everything({Current("NOSUCH", 1.0)})).error.has_value());
        EXPECT_EQ(session.ComputeFingerprint(), fingerprint);
        EXPECT_EQ(session.GetJournalConst().GetEntriesConst().size(), entries);
    }
    const std::string plain = NextIdAfter(Before::k_Nothing);
    EXPECT_EQ(NextIdAfter(Before::k_Copper), plain) << "the copper's read";
    EXPECT_EQ(NextIdAfter(Before::k_AnalyzeNoCurrents), plain) << "Analyze without currents";
    EXPECT_EQ(NextIdAfter(Before::k_AnalyzeWithCurrents), plain) << "Analyze with currents (the pads read)";
}

} // namespace
