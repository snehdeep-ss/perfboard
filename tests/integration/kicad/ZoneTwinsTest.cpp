// B601: zones that share an ID in the file (KiCad 5's "(tstamp 0)", the all-zero ID) get their own IDs at
// load, and their refill ends. On tests/boards/zone-twins (two touching zones of different nets on F.Cu, the
// same priority, both saved with "(tstamp 0)") KiCad's zone fill waited forever before BoardLoader gave the
// zones their own IDs: each zone waited for the other's fill.
//
// A refill that never ends can't fail a test by itself, so the refill runs under a deadline: if it hasn't
// returned in k_refillLimit, the deadline ends the whole test program with a failure.
//
// License: GPL-3.0-or-later (links KiCad).

#include "Deadline.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/kicad/ZoneTies.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <set>
#include <string>
#include <vector>

namespace {

using perfboard::core::EngineException;
using perfboard::core::ErrorCode;
using perfboard::kicad::BoardEditor;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::ComputeBoardFingerprint;
using perfboard::kicad::CopyZoneIdForTest;
using perfboard::kicad::ExistingTracks;
using perfboard::kicad::FindZoneTies;
using perfboard::kicad::ListZoneIds;
using perfboard::kicad::RoutingResult;
using perfboard::kicad::ZoneIdFact;
using perfboard::kicad::ZoneLayerDigest;
using perfboard::test_time::Deadline;

// The two zones' refill takes milliseconds; a minute leaves room for a busy machine.
constexpr std::chrono::seconds k_refillLimit{60};

constexpr std::uint64_t k_revision = 1; // what a journal would pass; any number works

std::filesystem::path ZoneTwinsBoard()
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) / "tests/boards/zone-twins/zone-twins.kicad_pcb";
}

// The board's refill (an import with nothing in it), under k_refillLimit; the zones' IDs from its fill
// digests.
std::set<std::string> RefilledZoneIds(BoardLoader& loaded)
{
    BoardEditor editor(loaded.GetBoard());
    const std::uint64_t loadHash = ComputeBoardFingerprint(loaded.GetBoard()).hash;
    RoutingResult refilled;
    {
        const Deadline deadline(k_refillLimit, "ZoneTwinsTest: the refill (B601)");
        refilled = editor.ImportTracks({}, loadHash, k_revision, ExistingTracks::k_Keep);
    }
    std::set<std::string> ids;
    for (const ZoneLayerDigest& digest : refilled.record.fillDigestsAfter) {
        ids.insert(digest.zoneId);
    }
    return ids;
}

TEST(ZoneTwinsTest, TheirRefillEndsAndEachZoneHasItsOwnId)
{
    BoardLoader loaded(ZoneTwinsBoard());
    const std::set<std::string> ids = RefilledZoneIds(loaded);
    EXPECT_EQ(ids.size(), 2U);
    EXPECT_FALSE(ids.contains("00000000-0000-0000-0000-000000000000")); // KiCad's "no item"
}

TEST(ZoneTwinsTest, KicadsIndexFindsEveryZoneByItsId)
{
    BoardLoader loaded(ZoneTwinsBoard());
    const std::vector<ZoneIdFact> zones = ListZoneIds(loaded.GetBoard());
    ASSERT_EQ(zones.size(), 2U);
    EXPECT_NE(zones[0].id, zones[1].id);
    for (const ZoneIdFact& zone : zones) {
        EXPECT_TRUE(zone.isIndexed) << zone.id;
    }
}

// The guard (ZoneTies.hpp): zones that share an ID after the load are refused before KiCad's fill is called.
TEST(ZoneTwinsTest, ARefillOfTiedZonesIsRefused)
{
    BoardLoader loaded(ZoneTwinsBoard());
    CopyZoneIdForTest(loaded.GetBoard(), 0, 1);
    ASSERT_EQ(FindZoneTies(loaded.GetBoard()).size(), 1U); // one pair, on F.Cu
    BoardEditor editor(loaded.GetBoard());
    const std::uint64_t loadHash = ComputeBoardFingerprint(loaded.GetBoard()).hash;
    const Deadline deadline(k_refillLimit, "ZoneTwinsTest: the refill (B601)");
    try {
        static_cast<void>(editor.ImportTracks({}, loadHash, k_revision, ExistingTracks::k_Keep));
        ADD_FAILURE() << "the refill of tied zones was not refused";
    } catch (const EngineException& error) {
        EXPECT_EQ(error.GetCode(), ErrorCode::k_Internal);
        EXPECT_NE(std::string(error.what()).find("zone fill refused"), std::string::npos) << error.what();
    }
}

TEST(ZoneTwinsTest, TheNewIdsAreTheSameAtEveryLoad)
{
    const std::set<std::string> first = [] {
        BoardLoader loaded(ZoneTwinsBoard());
        return RefilledZoneIds(loaded);
    }(); // one board at a time: the first one is unloaded here
    BoardLoader again(ZoneTwinsBoard());
    EXPECT_EQ(first, RefilledZoneIds(again));
}

} // namespace
