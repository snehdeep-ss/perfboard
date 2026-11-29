// M7-T3 on real boards: a board's own copper read as plain data (BoardEditor::ListTracks), the board cleared
// and the same copper taken in again (BoardEditor::ImportTracks): the same copper and the same DRC counts;
// undone exactly and redone (RestoreRouting); the same engine IDs from two loads; every bad item refused with
// nothing changed; flat memory over 20 import/undo cycles.
//
// KiCad's finished demo boards are used in place: multichannel (tracks and vias) in every run, One-Air-Max
// (also arcs, 4 layers) in the long tier.

// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <gtest/gtest.h>
#include <iostream>
#include <iterator>
#include <malloc.h>
#include <map>
#include <ostream>
#include <regex>
#include <string>
#include <tuple>
#include <vector>

namespace {

using perfboard::core::EngineException;
using perfboard::core::ErrorCode;
using perfboard::core::Nm;
using perfboard::kicad::BoardEditor;
using perfboard::kicad::BoardFingerprint;
using perfboard::kicad::BoardInspector;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::ComputeBoardFingerprint;
using perfboard::kicad::EngineItemId;
using perfboard::kicad::ExistingTracks;
using perfboard::kicad::PointNm;
using perfboard::kicad::RoutingItem;
using perfboard::kicad::RoutingResult;
using perfboard::kicad::TrackData;
using perfboard::kicad::TrackKind;

constexpr std::uint64_t k_revision = 7; // what a journal would pass; any number works

// The repo root (tests/integration/CMakeLists.txt defines the macro).
const std::filesystem::path& RepoRootConst()
{
    static const std::filesystem::path root(PERFBOARD_REPO_ROOT);
    return root;
}

struct BoardCase
{
    std::string testName; // the cases' last part: the CMake LONG filter names One-Air-Max's by it
    std::filesystem::path board;
};

void PrintTo(const BoardCase& boardCase, std::ostream* out)
{
    *out << boardCase.testName;
}

std::vector<BoardCase> Boards()
{
    return {{"Multichannel",
             RepoRootConst() / "third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb"},
            {"OneAirMax", RepoRootConst() / "third_party/kicad/demos/openair-max/One-Air-Max.kicad_pcb"}};
}

// The copper as a multiset: an import adds its items in another order than the file had them.
std::vector<TrackData> Sorted(std::vector<TrackData> tracks)
{
    const auto key = [](const TrackData& t) {
        return std::make_tuple(t.kind, t.net, t.layer, t.endLayer, t.start.x.GetValue(), t.start.y.GetValue(),
                               t.mid.x.GetValue(), t.mid.y.GetValue(), t.end.x.GetValue(), t.end.y.GetValue(),
                               t.width.GetValue(), t.drill.GetValue());
    };
    std::ranges::sort(tracks, [&](const TrackData& a, const TrackData& b) { return key(a) < key(b); });
    return tracks;
}

std::map<std::string, std::int64_t> DrcCounts(BoardLoader& loaded)
{
    BoardInspector inspector(loaded.GetBoard());
    const BoardInspector::DrcResult drc = inspector.RunFullDrc();
    EXPECT_TRUE(drc.failure.empty()) << drc.failure;
    return drc.countByType;
}

// Each item's KiCad text with its ID taken out, as a sorted list (a multiset: the order differs). A via's own
// covering, plugging, capping and filling words are taken out too: ListTracks reads a via only when they come
// out the same as the board's, which is what a new via takes.
std::vector<std::string> TextsWithoutIds(const std::vector<RoutingItem>& items)
{
    static const std::regex uuid(R"(\(uuid "[^"]*"\))");
    static const std::regex protection(
        R"(\s*\((capping|filling) [a-z]+\)|\s*\((covering|plugging) \(front [a-z]+\)\(back [a-z]+\)\))");
    std::vector<std::string> texts;
    texts.reserve(items.size());
    for (const RoutingItem& item : items) {
        texts.push_back(std::regex_replace(std::regex_replace(item.text, uuid, ""), protection, ""));
    }
    std::ranges::sort(texts);
    return texts;
}

// The two sorted lists are equal; if not, the first few lines only one of them has.
void ExpectSameTexts(const std::vector<std::string>& before, const std::vector<std::string>& after)
{
    std::vector<std::string> onlyBefore;
    std::vector<std::string> onlyAfter;
    std::ranges::set_difference(before, after, std::back_inserter(onlyBefore));
    std::ranges::set_difference(after, before, std::back_inserter(onlyAfter));
    EXPECT_TRUE(onlyBefore.empty() && onlyAfter.empty())
        << onlyBefore.size() << " texts only before, " << onlyAfter.size()
        << " only after; first before: " << (onlyBefore.empty() ? "-" : onlyBefore.front())
        << "; first after: " << (onlyAfter.empty() ? "-" : onlyAfter.front());
}

std::vector<std::string> FillLines(const std::vector<perfboard::kicad::ZoneLayerDigest>& digests)
{
    std::vector<std::string> lines;
    lines.reserve(digests.size());
    for (const perfboard::kicad::ZoneLayerDigest& digest : digests) {
        lines.push_back(digest.zoneId + " layer " + std::to_string(digest.layer) + " " +
                        std::to_string(digest.hashA) + ":" + std::to_string(digest.hashB));
    }
    std::ranges::sort(lines);
    return lines;
}

void ExpectSameFills(const std::vector<perfboard::kicad::ZoneLayerDigest>& before,
                     const std::vector<perfboard::kicad::ZoneLayerDigest>& after)
{
    ExpectSameTexts(FillLines(before), FillLines(after));
}

ErrorCode CodeOf(const std::function<void()>& call)
{
    try {
        call();
    } catch (const EngineException& error) {
        return error.GetCode();
    }
    return ErrorCode::k_Ok;
}

class ImportTracksTest : public ::testing::TestWithParam<BoardCase>
{
};

// The board's own copper, cleared and taken in again: the same copper and DRC counts; then undo and redo
// exact.
TEST_P(ImportTracksTest, OwnCopperRoundTripUndoAndRedo)
{
    BoardLoader loaded(GetParam().board);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    // A first import with nothing in it is only a refill: the counts compare refilled zones on both sides
    // (the file's own fills were made by another KiCad).
    const RoutingResult refilled = editor.ImportTracks({}, atLoad.hash, k_revision, ExistingTracks::k_Keep);
    EXPECT_EQ(refilled.createdItems, 0);
    EXPECT_EQ(refilled.removedItems, 0);
    const std::map<std::string, std::int64_t> countsBefore = DrcCounts(loaded);
    const BoardFingerprint before = ComputeBoardFingerprint(loaded.GetBoard());

    const std::vector<TrackData> own = editor.ListTracks();
    ASSERT_FALSE(own.empty());
    // A locked item stays on the board through the import, so only the unlocked ones are taken in again.
    std::vector<TrackData> unlocked;
    std::ranges::copy_if(own, std::back_inserter(unlocked), [](const TrackData& t) { return !t.isLocked; });
    const RoutingResult imported =
        editor.ImportTracks(unlocked, atLoad.hash, k_revision + 1, ExistingTracks::k_Clear);
    EXPECT_EQ(imported.createdItems, static_cast<std::int64_t>(unlocked.size()));
    EXPECT_EQ(imported.removedItems, static_cast<std::int64_t>(unlocked.size()));
    EXPECT_EQ(Sorted(editor.ListTracks()), Sorted(own)) << "the copper changed";
    // Stronger than TrackData's own fields: KiCad's whole text of every item, its ID left out, is the same
    // before and after, so nothing TrackData doesn't hold was lost.
    ExpectSameTexts(TextsWithoutIds(imported.record.removed), TextsWithoutIds(imported.record.created));
    EXPECT_EQ(DrcCounts(loaded), countsBefore) << "the DRC counts changed";
    // The zone fills' polygon points follow the board's item order, and an import adds its items at the front
    // (in reverse), so the fills' hashes differ from a refill in the file's order while the DRC counts don't
    // (M7-T3 note). Two imports of the same list give the same fills.
    {
        const RoutingResult again =
            editor.ImportTracks(unlocked, atLoad.hash, k_revision + 2, ExistingTracks::k_Clear);
        ExpectSameFills(imported.record.fillDigestsAfter, again.record.fillDigestsAfter);
        static_cast<void>(editor.RestoreRouting(again.record));
    }
    const BoardFingerprint routed = ComputeBoardFingerprint(loaded.GetBoard());
    std::cout << "[ import ] " << GetParam().testName << ": " << own.size() << " items in "
              << imported.durationMs << " ms (commit " << imported.commitMs << ", refill "
              << imported.zoneFillMs << ")\n";

    const RoutingResult undone = editor.RestoreRouting(imported.record);
    EXPECT_EQ(undone.netsNotRestored, 0);
    EXPECT_EQ(undone.overrideMismatches, 0);
    EXPECT_EQ(undone.fillDigestMismatches, 0);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), before);

    const RoutingResult redone = editor.RestoreRouting(undone.record);
    EXPECT_EQ(redone.netsNotRestored, 0);
    EXPECT_EQ(redone.fillDigestMismatches, 0);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), routed);

    // And the refill-only import undoes too: the board as loaded.
    static_cast<void>(editor.RestoreRouting(redone.record));
    static_cast<void>(editor.RestoreRouting(refilled.record));
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
}

INSTANTIATE_TEST_SUITE_P(Boards, ImportTracksTest, ::testing::ValuesIn(Boards()),
                         [](const ::testing::TestParamInfo<BoardCase>& boardCase) {
                             return boardCase.param.testName;
                         });

// The created items' IDs are engine IDs (ADR-0016 point 8): item k gets EngineItemId(load fingerprint,
// revision, k), a pure function, so two loads (and two processes) give the same ones.
TEST(ImportTracksIds, TwoLoadsGiveTheSameEngineIds)
{
    const BoardCase multichannel = Boards().front();
    std::vector<std::vector<std::string>> ids;
    std::uint64_t fingerprint = 0;
    for (int load = 0; load < 2; ++load) {
        BoardLoader loaded(multichannel.board);
        BoardEditor editor(loaded.GetBoard());
        fingerprint = ComputeBoardFingerprint(loaded.GetBoard()).hash;
        const RoutingResult imported =
            editor.ImportTracks(editor.ListTracks(), fingerprint, k_revision, ExistingTracks::k_Clear);
        ids.emplace_back();
        for (const RoutingItem& item : imported.record.created) {
            ids.back().push_back(item.id);
        }
    }
    ASSERT_FALSE(ids[0].empty());
    EXPECT_EQ(ids[0], ids[1]);
    // The import removes the board's tracks first, but they are still on the board while the new items are
    // staged, and none of theirs is an engine ID: so item k is number k.
    for (std::size_t k = 0; k < ids[0].size(); ++k) {
        ASSERT_EQ(ids[0][k], EngineItemId(fingerprint, k_revision, k)) << "created item " << k;
    }
}

// One good segment on a net multichannel has, to break one way at a time.
TrackData GoodSegment()
{
    TrackData track;
    track.net = "GND";
    track.layer = 0; // F.Cu
    track.endLayer = 0;
    track.start = {Nm{100'000'000}, Nm{100'000'000}};
    track.end = {Nm{101'000'000}, Nm{100'000'000}};
    track.width = Nm{250'000};
    return track;
}

TrackData GoodVia()
{
    TrackData via;
    via.kind = TrackKind::k_Via;
    via.net = "GND";
    via.layer = 0;    // F.Cu
    via.endLayer = 2; // B.Cu
    via.start = {Nm{100'000'000}, Nm{100'000'000}};
    via.end = via.start;
    via.width = Nm{800'000};
    via.drill = Nm{400'000};
    return via;
}

// Every bad item is refused before anything changes, with its code, and the editor stays usable.
TEST(ImportTracksChecks, BadItemsChangeNothing)
{
    BoardLoader loaded(Boards().front().board);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    struct BadCase
    {
        std::string what;
        TrackData track;
        ErrorCode code;
    };
    std::vector<BadCase> cases;
    const auto add = [&](const std::string& what, const TrackData& track, const ErrorCode code) {
        cases.push_back({what, track, code});
    };
    TrackData t = GoodSegment();
    t.net = "no such net";
    add("unknown net", t, ErrorCode::k_NotFound);
    t = GoodSegment();
    t.layer = t.endLayer = 4; // In1.Cu: multichannel has 2 copper layers
    add("layer the board hasn't", t, ErrorCode::k_OutOfRange);
    t = GoodSegment();
    t.layer = t.endLayer = 1; // not a copper layer
    add("non-copper layer", t, ErrorCode::k_OutOfRange);
    t = GoodSegment();
    t.end.x = Nm{3'000'000'000};
    add("point out of reach", t, ErrorCode::k_OutOfRange);
    t = GoodSegment();
    t.width = Nm{0};
    add("zero width", t, ErrorCode::k_InvalidArgument);
    t = GoodSegment();
    t.end = t.start;
    add("zero-length segment", t, ErrorCode::k_InvalidArgument);
    t = GoodSegment();
    t.endLayer = 2;
    add("segment with two layers", t, ErrorCode::k_InvalidArgument);
    t = GoodSegment();
    t.kind = TrackKind::k_Arc;
    t.mid = {Nm{100'500'000}, Nm{100'000'000}}; // on the line from start to end
    add("arc on a straight line", t, ErrorCode::k_InvalidArgument);
    t = GoodSegment();
    t.width = Nm{3'000'000'000};
    add("width over the reach", t, ErrorCode::k_OutOfRange);
    t = GoodSegment();
    t.drill = Nm{100'000};
    add("segment with a drill", t, ErrorCode::k_InvalidArgument);
    t = GoodSegment();
    t.isFree = true;
    add("free segment", t, ErrorCode::k_InvalidArgument);
    t = GoodSegment();
    t.mid = {Nm{100'500'000}, Nm{100'500'000}};
    add("segment with a middle point", t, ErrorCode::k_InvalidArgument);
    t = GoodSegment();
    t.isLocked = true;
    add("locked item", t, ErrorCode::k_InvalidArgument);
    t = GoodSegment();
    t.kind = TrackKind::k_Arc;
    t.mid = {Nm{100'500'000}, Nm{-1'100'000'000}};
    add("arc points 1200 mm apart", t, ErrorCode::k_OutOfRange);
    t = GoodSegment();
    t.kind = TrackKind::k_Arc;
    t.mid = {Nm{100'500'000}, Nm{100'000'001}}; // 1 nm off the line: the centre is about 10^14 nm away
    add("arc so straight its centre is out of range", t, ErrorCode::k_OutOfRange);
    TrackData v = GoodVia();
    v.drill = Nm{3'000'000'000};
    v.width = Nm{3'100'000'000};
    add("via sizes over the reach", v, ErrorCode::k_OutOfRange);
    v = GoodVia();
    v.drill = v.width;
    add("via drill as wide as the via", v, ErrorCode::k_InvalidArgument);
    v = GoodVia();
    v.drill = Nm{0};
    add("via without a drill", v, ErrorCode::k_InvalidArgument);
    v = GoodVia();
    v.endLayer = 0;
    add("via on one layer", v, ErrorCode::k_InvalidArgument);
    v = GoodVia();
    v.end.x = v.end.x + Nm{1};
    add("via whose end isn't its start", v, ErrorCode::k_InvalidArgument);

    for (const BadCase& bad : cases) {
        // The bad item comes after a good one: nothing of the list may land.
        const std::vector<TrackData> tracks = {GoodSegment(), bad.track};
        EXPECT_EQ(CodeOf([&] {
                      static_cast<void>(
                          editor.ImportTracks(tracks, atLoad.hash, k_revision, ExistingTracks::k_Clear));
                  }),
                  bad.code)
            << bad.what;
        EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad) << bad.what;
    }
    // Still usable: the good items go in.
    const RoutingResult good =
        editor.ImportTracks({GoodSegment(), GoodVia()}, atLoad.hash, k_revision, ExistingTracks::k_Keep);
    EXPECT_EQ(good.createdItems, 2);
    EXPECT_EQ(good.removedItems, 0);
    static_cast<void>(editor.RestoreRouting(good.record));
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
}

// M7b-T4 (BACKLOG B363): the vias whose hole overlaps an earlier via hole of their own net. Multichannel as
// shipped has none. A copy of one via adds 1; two copies of another add 2; a via moved half its drill off a
// third adds 1; a via moved a whole drill off a fourth (the holes only touch) adds none. The undo takes them
// away again. (A via of another net on a via's spot is no case: KiCad's connectivity gives it the net of the
// copper it stands on when the commit is pushed, so on the board it is a via of the same net.)
TEST(ImportTracksStackedVias, ViasOfOneNetOnOneSpotAreCounted)
{
    BoardLoader loaded(Boards().front().board);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    EXPECT_EQ(editor.CountStackedVias(), 0);

    const std::vector<TrackData> own = editor.ListTracks();
    std::vector<TrackData> vias;
    std::ranges::copy_if(own, std::back_inserter(vias),
                         [](const TrackData& t) { return t.kind == TrackKind::k_Via && !t.isLocked; });
    ASSERT_GE(vias.size(), 4U);
    const auto moved = [](TrackData via, const Nm by) {
        via.start.x = via.start.x + by;
        via.end = via.start;
        return via;
    };
    const std::vector<TrackData> tracks = {vias[0], vias[1], vias[1],
                                           moved(vias[2], Nm(vias[2].drill.GetValue() / 2)),
                                           moved(vias[3], vias[3].drill)}; // the board's own copper is kept

    const RoutingResult imported =
        editor.ImportTracks(tracks, atLoad.hash, k_revision, ExistingTracks::k_Keep);
    EXPECT_EQ(imported.createdItems, static_cast<std::int64_t>(tracks.size()));
    EXPECT_EQ(editor.CountStackedVias(), 4);
    static_cast<void>(editor.RestoreRouting(imported.record));
    EXPECT_EQ(editor.CountStackedVias(), 0);
}

// Twenty import/undo cycles on multichannel (the plan's T3 check): nothing is kept between cycles, so the
// heap must stay flat.
TEST(ImportTracksHeap, TwentyImportUndoCyclesOnMultichannelStayFlat)
{
    BoardLoader loaded(Boards().front().board);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const std::vector<TrackData> own = editor.ListTracks();
    std::vector<std::int64_t> heapBytes;
    for (int cycle = 0; cycle < 20; ++cycle) {
        {
            const RoutingResult imported =
                editor.ImportTracks(own, atLoad.hash, k_revision, ExistingTracks::k_Clear);
            const RoutingResult undone = editor.RestoreRouting(imported.record);
            EXPECT_EQ(undone.netsNotRestored, 0) << "cycle " << cycle;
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
    const std::int64_t heapMax = *std::ranges::max_element(heapBytes);
    const std::int64_t tailMin = *std::min_element(heapBytes.begin() + 10, heapBytes.end());
    const std::int64_t tailMax = *std::max_element(heapBytes.begin() + 10, heapBytes.end());
    EXPECT_LT(tailMax - tailMin, 2'000'000) << "heap moved between the last cycles (first " << first << ")";
    EXPECT_LT(heapMax - first, 4'000'000)
        << "heap grew over the cycles: first " << first << ", max " << heapMax;
}

// M7-T5: the journal keeps layers by name; our names for the copper layers must be KiCad's own (LSET::Name).
// A KiCad that renumbers or renames its copper layers fails here first.
TEST(TrackDataLayers, CopperLayerNamesAreKiCads)
{
    for (std::int32_t layer = 0; layer <= 62; layer += 2) {
        EXPECT_EQ(perfboard::kicad::CopperLayerName(layer), perfboard::kicad::KicadLayerName(layer)) << layer;
    }
}

} // namespace
