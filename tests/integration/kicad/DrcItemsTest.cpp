// M5-T5 (B4, B249): a DRC finding keeps every item KiCad names, in ID order, each with its part and net. On
// One-Air-Max every solder mask bridge joins two copper items (KiCad adds a third, the mask opening, only
// when a mask-only shape joins two nets; no corpus board has one: M5-T5 notes). Before M5-T5 a finding named
// no net.
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ExistingTracks.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <algorithm>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

using perfboard::kicad::BoardInspector;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::ExistingTracks;
using perfboard::kicad::TrackData;
using perfboard::kicad::TrackKind;

// B848: what B723 added to an item (its kind, KiCad's words, its lock, whether it is a pour) never makes it
// another item: two items that differ only there are equal and sort the same, so a finding's key, order and
// count never move with them. No board needed.
TEST(DrcItemsTest, AnItemIsTheSameWhateverKicadSaysOfItNow)
{
    using Item = BoardInspector::ViolationItem;
    const Item plain{.id = "b", .refdes = "U1", .net = "GND", .partId = "p1"};
    Item described = plain;
    described.kind = BoardInspector::ItemKind::k_Pad;
    described.description = "Pad 1 [GND] of U1 on F.Cu";
    described.isLocked = true;
    described.isPour = true;
    EXPECT_EQ(plain, described);
    EXPECT_EQ(plain <=> described, std::strong_ordering::equal);

    const Item before{.id = "a", .refdes = "U9", .net = "VCC", .partId = "p9"};
    std::vector<Item> items = {described, before};
    std::vector<Item> plainItems = {plain, before};
    std::ranges::sort(items);
    std::ranges::sort(plainItems);
    EXPECT_EQ(items, plainItems);
    EXPECT_EQ(items.front().id, "a");
    EXPECT_TRUE(items.back().isLocked); // the item as it was given, only sorted
}

TEST(DrcItemsTest, OneAirMaxsMaskBridgesNameTheirCopperItemsAndNets)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("One-Air-Max").path);
    const BoardInspector::DrcResult drc = BoardInspector(loaded.GetBoard()).RunFullDrc();
    ASSERT_TRUE(drc.failure.empty()) << drc.failure;

    std::int64_t bridges = 0;
    std::int64_t namingTwoNets = 0;
    for (const BoardInspector::DrcViolation& violation : drc.violations) {
        EXPECT_TRUE(std::ranges::is_sorted(violation.items)) << violation.type << ": items in ID order";
        EXPECT_TRUE(std::ranges::none_of(violation.items, [](const auto& item) { return item.id.empty(); }));
        if (violation.type != "solder_mask_bridge") {
            continue;
        }
        ++bridges;
        // Both copper items, each named by its part or its net (a mask opening, if any, is named by neither).
        EXPECT_GE(
            std::ranges::count_if(violation.items,
                                  [](const auto& item) { return !item.refdes.empty() || !item.net.empty(); }),
            2)
            << violation.message;
        const auto hasNet = [](const auto& item) { return !item.net.empty(); };
        const auto first = std::ranges::find_if(violation.items, hasNet);
        const bool hasTwoNets = first != violation.items.end() &&
                                std::ranges::any_of(violation.items, [&first](const auto& item) {
                                    return !item.net.empty() && item.net != first->net;
                                });
        namingTwoNets += hasTwoNets ? 1 : 0;
    }
    std::cout << "[ items    ] One-Air-Max: " << bridges << " solder mask bridges, " << namingTwoNets
              << " naming two different nets\n";
    EXPECT_GT(bridges, 0);
    EXPECT_GT(namingTwoNets, 0); // e.g. /GND against unconnected-(I2C3-Pad6) by L2
}

// M5-T11: LookAtItem gives an item's place and description as kicad-cli's report does; for a text that isn't
// an ID as KiCad writes it, it gives nothing without asking KiCad, which would draw a new random ID on this
// thread (B447): the next drawn ID is the same with and without those looks. Fails if the strict check goes.
TEST(DrcItemsTest, LookAtItemDrawsNoIdForATextThatIsNoId)
{
    const auto nextIdAfter = [](const bool shouldLook) {
        BoardLoader loaded(perfboard::test_boards::FindTestBoard("ecc83-pp").path);
        const BoardInspector inspector(loaded.GetBoard());
        if (shouldLook) {
            EXPECT_FALSE(inspector.LookAtItem(std::string(36, '-')).has_value());
            EXPECT_FALSE(inspector.LookAtItem(std::string(36, 'a')).has_value());
            EXPECT_FALSE(inspector.LookAtItem("not an id").has_value());
            EXPECT_FALSE(inspector.LookAtItem("00000000-0000-0000-0000-000000000001").has_value());
        }
        return perfboard::kicad::DrawKicadItemId();
    };
    const std::string withLooks = nextIdAfter(true);
    EXPECT_EQ(withLooks, nextIdAfter(false));
}

TEST(DrcItemsTest, LookAtItemDescribesAFindingsItem)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("ecc83-pp").path);
    BoardInspector inspector(loaded.GetBoard()); // RunFullDrc changes KiCad's caches
    const BoardInspector::DrcResult drc = inspector.RunFullDrc();
    ASSERT_FALSE(drc.violations.empty());
    ASSERT_FALSE(drc.violations.front().items.empty());
    const auto look = inspector.LookAtItem(drc.violations.front().items.front().id);
    ASSERT_TRUE(look.has_value());
    EXPECT_FALSE(look.value_or(BoardInspector::ItemLook{}).description.empty());
}

// The board's unlocked copper less its longest straight track whose two ends both meet other copper of its
// net on its layer (a track in the middle of a routed chain): taking that list in leaves a gap the DRC
// reports.
std::vector<TrackData> WithAChainCut(std::vector<TrackData> tracks)
{
    std::erase_if(tracks, [](const TrackData& track) { return track.isLocked; });
    const auto meets = [&tracks](const TrackData& cut, const perfboard::kicad::PointNm& end) {
        return std::ranges::any_of(tracks, [&cut, &end](const TrackData& other) {
            const bool isOnLayer = other.kind == TrackKind::k_Via || other.layer == cut.layer;
            return &other != &cut && other.net == cut.net && isOnLayer &&
                   (other.start == end || other.end == end);
        });
    };
    const auto length = [](const TrackData& track) {
        return std::hypot(static_cast<double>((track.end.x - track.start.x).GetValue()),
                          static_cast<double>((track.end.y - track.start.y).GetValue()));
    };
    auto cut = tracks.end();
    for (auto it = tracks.begin(); it != tracks.end(); ++it) {
        if (it->kind == TrackKind::k_Segment && !it->net.empty() && meets(*it, it->start) &&
            meets(*it, it->end) && (cut == tracks.end() || length(*it) > length(*cut))) {
            cut = it;
        }
    }
    if (cut != tracks.end()) {
        tracks.erase(cut);
    }
    return tracks;
}

// M5-T13 (B630): the longest track in the middle of a routed chain (both its ends on other copper of its net,
// on its layer) is cut out of One-Air-Max, so the DRC reports the gap. Every track, arc and via gets its
// copper island, the same in two calls; joined copper shares one; the gap's two ends, both tracks or vias,
// are on two islands, never one. Fails if each item got an island of its own, or every item of a net the same
// one.
TEST(DrcItemsTest, CopperIslandsJoinTracksAndNeverBothEndsOfAMissingConnection)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("One-Air-Max").path);
    perfboard::kicad::BoardEditor editor(loaded.GetBoard());
    const std::vector<TrackData> before = editor.ListTracks();
    const std::vector<TrackData> tracks = WithAChainCut(before);
    ASSERT_EQ(tracks.size() + 1,
              static_cast<std::size_t>(std::ranges::count(before, false, &TrackData::isLocked)));
    static_cast<void>(editor.ImportTracks(tracks, 1, 1, ExistingTracks::k_Clear));

    BoardInspector inspector(loaded.GetBoard());
    const BoardInspector::DrcResult drc = inspector.RunFullDrc();
    ASSERT_TRUE(drc.failure.empty()) << drc.failure;
    const std::map<std::string, std::int64_t> islands = inspector.CopperIslands();
    const BoardInspector::ItemCounts counts = inspector.CountItems();
    EXPECT_EQ(static_cast<std::int64_t>(islands.size()), counts.tracks + counts.vias);
    EXPECT_EQ(islands, inspector.CopperIslands());

    std::set<std::int64_t> numbers;
    for (const auto& [id, island] : islands) {
        numbers.insert(island);
    }
    EXPECT_LT(numbers.size() * 2, islands.size()) << "joined copper shares an island";

    std::int64_t gaps = 0;
    for (const BoardInspector::DrcViolation& violation : drc.violations) {
        if (violation.type != "unconnected_items" || violation.items.size() != 2 ||
            !islands.contains(violation.items[0].id) || !islands.contains(violation.items[1].id)) {
            continue;
        }
        ++gaps;
        EXPECT_NE(islands.at(violation.items[0].id), islands.at(violation.items[1].id)) << violation.message;
    }
    std::cout << "[ islands  ] One-Air-Max, one track cut: " << islands.size() << " tracks and vias in "
              << numbers.size() << " islands; " << gaps << " missing connections between two of them\n";
    EXPECT_GT(gaps, 0);
}

} // namespace
