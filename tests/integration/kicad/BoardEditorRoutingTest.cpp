// D1-T12 on real boards: one routing session in, undone exactly, redone from the undo's own record, with
// engine IDs (B10), the saved zone fills, the tracks' order (B108), zone-layer overrides that really change
// (B8, on a One-Air-Max variant with "remove unused layers") and flat memory over 20 cycles (D1 exit
// check 12).
//
// The test boards stay in KiCad's demos and the session files in tests/boards/routing/ (copied from
// D1-T2's runs, never regenerated): the tests do "import, undo, redo" on a board KiCad ships with, so
// no Freerouting and no network are involved. An import on a board that still has its own tracks
// removes them and the undo puts every one of them back from its KiCad text.

// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardLoader.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <malloc.h>
#include <ostream>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace {

using perfboard::core::EngineException;
using perfboard::core::ErrorCode;
using perfboard::kicad::BoardEditor;
using perfboard::kicad::BoardFingerprint;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::ComputeBoardFingerprint;
using perfboard::kicad::EngineItemId;
using perfboard::kicad::ExistingTracks;
using perfboard::kicad::RoutingItem;
using perfboard::kicad::RoutingRecord;
using perfboard::kicad::RoutingResult;

// The repo root (tests/integration/CMakeLists.txt defines the macro).
const std::filesystem::path& RepoRootConst()
{
    static const std::filesystem::path root(PERFBOARD_REPO_ROOT);
    return root;
}

// One demo board and the saved session file for it.
struct RouteFixture
{
    std::string testName; // the cases' last part ("Route/...RoundTrip/OneAirMax"): the CMake LONG filter
                          // names One-Air-Max's cases by it (tests/integration/kicad/CMakeLists.txt)
    std::filesystem::path board; // the demo board, used in place
    std::filesystem::path ses;   // the session file the import takes as text

    [[nodiscard]] std::string Name() const { return board.stem().string() + "_" + ses.stem().string(); }
};

void PrintTo(const RouteFixture& fixture, std::ostream* out)
{
    *out << fixture.Name();
}

std::vector<RouteFixture> Fixtures()
{
    return {{"Multichannel",
             RepoRootConst() / "third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb",
             RepoRootConst() / "tests/boards/routing/multichannel-noopt1.ses"},
            {"OneAirMax", RepoRootConst() / "third_party/kicad/demos/openair-max/One-Air-Max.kicad_pcb",
             RepoRootConst() / "tests/boards/routing/one-air-max-noopt1.ses"}};
}

std::string ReadFile(const std::filesystem::path& path)
{
    const std::ifstream in(path, std::ios::binary);
    if (!in) {
        ADD_FAILURE() << "can't read " << path.string();
        return {};
    }
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// The load fingerprint is the board's own (ADR-0012 point 2); a revision is what the journal would pass.
RoutingResult RouteOnce(BoardEditor& editor, const RouteFixture& fixture, const BoardFingerprint& atLoad)
{
    return editor.ImportRouting(ReadFile(fixture.ses), atLoad.hash, 7, ExistingTracks::k_RipUp);
}

ErrorCode CodeOf(BoardEditor& editor, const RoutingRecord& record)
{
    try {
        static_cast<void>(editor.RestoreRouting(record));
    } catch (const EngineException& error) {
        return error.GetCode();
    }
    return ErrorCode::k_Ok;
}

class BoardEditorRoutingTest : public ::testing::TestWithParam<RouteFixture>
{
};

TEST_P(BoardEditorRoutingTest, ImportUndoAndRedoRoundTrip)
{
    BoardLoader loaded(GetParam().board);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());

    const RoutingResult imported = RouteOnce(editor, GetParam(), atLoad);
    EXPECT_GT(imported.createdItems, 0);
    EXPECT_GT(imported.removedItems, 0);
    const BoardFingerprint routed = ComputeBoardFingerprint(loaded.GetBoard());
    EXPECT_NE(routed, atLoad) << "the import changed nothing";
    std::size_t textBytes = 0;
    for (const auto* items : {&imported.record.created, &imported.record.removed}) {
        for (const RoutingItem& item : *items) {
            textBytes += item.text.size();
        }
    }
    std::cout << "[ record ] " << GetParam().Name() << ": " << imported.record.created.size()
              << " created and " << imported.record.removed.size() << " removed item texts, " << textBytes
              << " bytes\n";

    // Undo: the board is the loaded one again, exact down to the tracks' order (BACKLOG B108).
    const RoutingResult undone = editor.RestoreRouting(imported.record);
    EXPECT_EQ(undone.netsNotRestored, 0);
    EXPECT_EQ(undone.overrideMismatches, 0);   // the zone-layer overrides are back (BACKLOG B8)
    EXPECT_EQ(undone.fillDigestMismatches, 0); // the saved fills came back
    EXPECT_EQ(undone.trackOrderAfter, imported.record.trackOrderBefore);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);

    // Redo: applying the undo's own record puts the routed state back.
    const RoutingResult redone = editor.RestoreRouting(undone.record);
    EXPECT_EQ(redone.netsNotRestored, 0);
    EXPECT_EQ(redone.overrideMismatches, 0);
    EXPECT_EQ(redone.fillDigestMismatches, 0);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), routed);

    // And its record undoes again: the restore stays self-symmetric over repeated edits.
    const RoutingResult undoneAgain = editor.RestoreRouting(redone.record);
    EXPECT_EQ(undoneAgain.netsNotRestored, 0);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
}

// The engine IDs come from a name hash over the load fingerprint and the journal revision (ADR-0016
// point 8, B10), never from a pointer or a generator: created item k gets EngineItemId(fingerprint,
// revision, k), a pure function (so the same in every process), and two fresh loads give the same IDs.
TEST_P(BoardEditorRoutingTest, CreatedIdsArePureNameHashes)
{
    std::vector<std::string> firstIds;
    {
        BoardLoader loaded(GetParam().board);
        BoardEditor editor(loaded.GetBoard());
        const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
        const RoutingResult imported = RouteOnce(editor, GetParam(), atLoad);
        ASSERT_GT(imported.createdItems, 0);
        for (const RoutingItem& item : imported.record.created) {
            firstIds.push_back(item.id);
        }
    } // the board is unloaded and everything with it; only `firstIds` survives
    std::vector<std::string> secondIds;
    {
        BoardLoader loaded(GetParam().board);
        BoardEditor editor(loaded.GetBoard());
        const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
        const RoutingResult imported = RouteOnce(editor, GetParam(), atLoad);
        ASSERT_GT(imported.createdItems, 0);
        for (const RoutingItem& item : imported.record.created) {
            secondIds.push_back(item.id);
        }
    } // NOLINT(readability-use-anyofallof): the whole test is the two loads
    EXPECT_EQ(firstIds, secondIds);
    BoardLoader loaded(GetParam().board);
    const std::uint64_t fingerprint = ComputeBoardFingerprint(loaded.GetBoard()).hash;
    for (std::size_t k = 0; k < firstIds.size(); ++k) { // no clash on these boards: k is the item's number
        ASSERT_EQ(firstIds[k], EngineItemId(fingerprint, 7, k)) << "created item " << k;
    }
    std::cout << "[ ids ] " << GetParam().Name() << ": " << firstIds.size() << " created, first "
              << firstIds.front() << ", last " << firstIds.back() << "\n";
}

// A bad record is refused cleanly: nothing changes, and the editor stays usable for the right one.
TEST_P(BoardEditorRoutingTest, BadRecordsChangeNothing)
{
    BoardLoader loaded(GetParam().board);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const RoutingResult imported = RouteOnce(editor, GetParam(), atLoad);
    const BoardFingerprint routed = ComputeBoardFingerprint(loaded.GetBoard());

    // A created item that is not on the board.
    RoutingRecord unknown = imported.record;
    unknown.created.front().id = "11111111-2222-3333-4444-555555555555";
    EXPECT_EQ(CodeOf(editor, unknown), ErrorCode::k_Conflict);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), routed);

    // A removed item's text that doesn't parse.
    RoutingRecord unreadable = imported.record;
    unreadable.removed.front().text = "(stub";
    EXPECT_EQ(CodeOf(editor, unreadable), ErrorCode::k_InvalidArgument);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), routed);

    // A net change for an item the board doesn't have.
    RoutingRecord unknownNet = imported.record;
    unknownNet.netChanges.push_back({unknown.created.front().id, 1});
    EXPECT_EQ(CodeOf(editor, unknownNet), ErrorCode::k_NotFound);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), routed);

    // An item to put back that is on the board already, and one taken off twice.
    RoutingRecord onBoard = imported.record;
    onBoard.removed.front().id = imported.record.created.front().id;
    EXPECT_EQ(CodeOf(editor, onBoard), ErrorCode::k_Conflict);
    RoutingRecord twice = imported.record;
    twice.created.push_back(twice.created.front());
    EXPECT_EQ(CodeOf(editor, twice), ErrorCode::k_InvalidArgument);

    // Zone-layer overrides on something that is no pad or via, or on no copper layer (BACKLOG B8): refused
    // before anything is staged, never half-way through the restore.
    const std::string footprintId = editor.ListFootprints().front().id;
    RoutingRecord onFootprint = imported.record;
    onFootprint.zoneOverridesBefore.push_back({footprintId, 0, 1});
    EXPECT_EQ(CodeOf(editor, onFootprint), ErrorCode::k_Conflict);
    RoutingRecord offCopper = imported.record;
    offCopper.zoneOverridesBefore.push_back({footprintId, 9999, 1});
    EXPECT_EQ(CodeOf(editor, offCopper), ErrorCode::k_InvalidArgument);

    // Fills that aren't the board's, and a group the board doesn't have.
    if (!imported.record.fillDigestsAfter.empty()) {
        RoutingRecord otherFills = imported.record;
        otherFills.fillDigestsAfter.front().hashA ^= 1U;
        EXPECT_EQ(CodeOf(editor, otherFills), ErrorCode::k_Conflict);
    }
    RoutingRecord noGroup = imported.record;
    noGroup.generatorMembersBefore.push_back({"11111111-2222-3333-4444-555555555555", {}});
    EXPECT_EQ(CodeOf(editor, noGroup), ErrorCode::k_NotFound);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), routed);

    // The right record still works (the editor was not broken by the refusals).
    static_cast<void>(editor.RestoreRouting(imported.record));
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
}

// A corrupt session is refused before anything is staged, and the editor stays usable.
TEST_P(BoardEditorRoutingTest, CorruptSessionChangesNothing)
{
    BoardLoader loaded(GetParam().board);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());

    const std::string session = ReadFile(GetParam().ses);
    const std::string cut = session.substr(0, session.size() / 2); // half a file: no part closes
    EXPECT_THROW(static_cast<void>(editor.ImportRouting(cut, atLoad.hash, 7, ExistingTracks::k_RipUp)),
                 EngineException);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
    // A session KiCad can read but whose import would stop inside its commit (no routes): refused first.
    EXPECT_THROW(static_cast<void>(editor.ImportRouting("(session \"s\" (base_design \"b\"))", atLoad.hash, 7,
                                                        ExistingTracks::k_RipUp)),
                 EngineException);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);

    // The editor still works with a good session.
    const RoutingResult imported = editor.ImportRouting(session, atLoad.hash, 7, ExistingTracks::k_RipUp);
    EXPECT_GT(imported.createdItems, 0);
    static_cast<void>(editor.RestoreRouting(imported.record));
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
}

INSTANTIATE_TEST_SUITE_P(Route, BoardEditorRoutingTest, ::testing::ValuesIn(Fixtures()),
                         [](const ::testing::TestParamInfo<RouteFixture>& fixture) {
                             return fixture.param.testName;
                         });

// Twenty route/undo cycles on multichannel (D1 exit check 12): each imports the session and undoes it, and
// nothing is kept between cycles, so the heap must stay flat (a leak in the import or the restore, or in
// what the records hold, shows as growth; ADR-0011). Multichannel only, as the exit check says.
TEST(BoardEditorRoutingHeap, TwentyRouteUndoCyclesOnMultichannelStayFlat)
{
    const RouteFixture fixture = Fixtures().front();
    BoardLoader loaded(fixture.board);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    std::vector<std::int64_t> heapBytes;
    for (int cycle = 0; cycle < 20; ++cycle) {
        {
            const RoutingResult imported = RouteOnce(editor, fixture, atLoad);
            const RoutingResult undone = editor.RestoreRouting(imported.record);
            EXPECT_EQ(undone.netsNotRestored, 0) << "cycle " << cycle;
            EXPECT_EQ(undone.overrideMismatches, 0) << "cycle " << cycle;
            EXPECT_EQ(undone.fillDigestMismatches, 0) << "cycle " << cycle;
        } // both records dropped
        EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad) << "cycle " << cycle;
        heapBytes.push_back(static_cast<std::int64_t>(mallinfo2().uordblks));
    }
    std::cout << "[ heap ] MB after each cycle:";
    for (const std::int64_t bytes : heapBytes) {
        std::cout << " " << static_cast<double>(bytes) / 1e6;
    }
    std::cout << "\n";
    const std::int64_t first = heapBytes.front();
    const std::int64_t heapMax = *std::max_element(heapBytes.begin(), heapBytes.end());
    const std::int64_t tailMin = *std::min_element(heapBytes.begin() + 10, heapBytes.end());
    const std::int64_t tailMax = *std::max_element(heapBytes.begin() + 10, heapBytes.end());
    EXPECT_LT(tailMax - tailMin, 2'000'000) << "heap moved between the last cycles (first " << first << ")";
    EXPECT_LT(heapMax - first, 4'000'000)
        << "heap grew over the cycles: first " << first << ", max " << heapMax;
}

// A created ID never clashes with one the board has (D1 exit check 12): a second import at the same revision
// stages its items while the first import's are still on the board, so numbers 0 to n - 1 are taken and its
// first item gets number n.
TEST(BoardEditorRoutingIds, AnIdTheBoardHasIsSkipped)
{
    const RouteFixture fixture = Fixtures().front();
    BoardLoader loaded(fixture.board);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const RoutingResult first = RouteOnce(editor, fixture, atLoad);
    const RoutingResult second = RouteOnce(editor, fixture, atLoad);
    ASSERT_GT(first.createdItems, 0);
    ASSERT_GT(second.createdItems, 0);
    EXPECT_EQ(second.record.created.front().id,
              EngineItemId(atLoad.hash, 7, static_cast<std::uint64_t>(first.createdItems)));
    std::set<std::string> firstIds;
    for (const RoutingItem& item : first.record.created) {
        firstIds.insert(item.id);
    }
    for (const RoutingItem& item : second.record.created) {
        EXPECT_FALSE(firstIds.contains(item.id)) << item.id;
    }
}

// One-Air-Max with "remove unused layers" on every via and plated-through pad, written into `folder`: KiCad's
// zone filler then sets those items' zone-layer overrides (zone_filler.cpp) and its writer keeps them in the
// board text (zone_layer_connections), so a restore that gets one wrong changes the fingerprint. Every fifth
// via is locked as well, so it stays through the import (which takes the unlocked ones off) and the routed
// state's fill sets its overrides. No test board ships like that (BACKLOG B8), hence the variant.
struct UnusedLayersBoard
{
    std::filesystem::path board;
    std::set<std::string> lockedVias; // their IDs
};

UnusedLayersBoard WriteUnusedLayersBoard(const std::filesystem::path& folder)
{
    UnusedLayersBoard written;
    std::string text = ReadFile(Fixtures().back().board);
    const std::string padFrom = "(remove_unused_layers no)";
    const std::string padTo = "(remove_unused_layers yes) (keep_end_layers no)";
    for (std::size_t at = text.find(padFrom); at != std::string::npos;
         at = text.find(padFrom, at + padTo.size())) {
        text.replace(at, padFrom.size(), padTo);
    }
    const std::string via = "\n\t(via\n";
    int vias = 0;
    for (std::size_t at = text.find(via); at != std::string::npos; at = text.find(via, at + via.size())) {
        const std::size_t lineEnd = text.find('\n', text.find("\t\t(layers ", at));
        const bool isLocked = vias++ % 5 == 0;
        text.insert(lineEnd + 1, std::string("\t\t(remove_unused_layers yes)\n\t\t(keep_end_layers no)\n") +
                                     (isLocked ? "\t\t(locked yes)\n" : ""));
        if (isLocked) {
            const std::size_t uuid = text.find("\t\t(uuid \"", at) + 9;
            written.lockedVias.insert(text.substr(uuid, text.find('"', uuid) - uuid));
        }
    }
    std::filesystem::create_directories(folder);
    written.board = folder / "one-air-max-unused-layers.kicad_pcb";
    std::ofstream(written.board, std::ios::binary) << text;
    return written;
}

// The overrides that are not ZLO_NONE, among the items `among` names (all items if empty).
std::int64_t NotDefault(const std::vector<perfboard::kicad::ZoneOverrideRecord>& overrides,
                        const std::set<std::string>& among = {})
{
    return std::count_if(overrides.begin(), overrides.end(),
                         [&among](const perfboard::kicad::ZoneOverrideRecord& entry) {
                             return entry.value != 0 && (among.empty() || among.contains(entry.itemId));
                         });
}

// B8: the routed state's zone fill sets overrides on pads and vias that the board as loaded had none on; the
// undo must clear them and the redo must set them again, exactly (the fingerprint holds them).
TEST(BoardEditorRoutingOverrides, ZoneLayerOverridesComeBackExactly)
{
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / ("perfboard-unused-layers-" + std::to_string(getpid()));
    {
        const UnusedLayersBoard variant = WriteUnusedLayersBoard(folder);
        ASSERT_FALSE(variant.lockedVias.empty());
        BoardLoader loaded(variant.board);
        BoardEditor editor(loaded.GetBoard());
        const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
        const RoutingResult imported = RouteOnce(editor, Fixtures().back(), atLoad);
        const BoardFingerprint routed = ComputeBoardFingerprint(loaded.GetBoard());
        EXPECT_EQ(NotDefault(imported.record.zoneOverridesBefore), 0); // as loaded: no fill has set any yet

        const RoutingResult undone = editor.RestoreRouting(imported.record);
        const std::int64_t all = NotDefault(undone.record.zoneOverridesBefore);
        const std::int64_t onVias = NotDefault(undone.record.zoneOverridesBefore, variant.lockedVias);
        EXPECT_GT(onVias, 0) << "the routed state set no via override: the test proves nothing for vias";
        EXPECT_GT(all - onVias, 0)
            << "the routed state set no pad override: the test proves nothing for pads";
        EXPECT_EQ(undone.overrideMismatches, 0);
        EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);

        const RoutingResult redone = editor.RestoreRouting(undone.record);
        EXPECT_EQ(redone.overrideMismatches, 0);
        EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), routed);
        std::cout << "[ B8 ] layer overrides set by the routed state, cleared and set again exactly: "
                  << all - onVias << " on pads, " << onVias << " on " << variant.lockedVias.size()
                  << " locked vias\n";
    }
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}

} // namespace
