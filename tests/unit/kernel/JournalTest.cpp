// Tests for Journal (perfboard/kernel/Journal.hpp), including a seeded property test: 10,000 random
// applies and undos on a fake board; the state at any revision is rebuilt exactly from the journal.

#include "perfboard/kernel/Journal.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <random>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace {

using perfboard::core::ErrorCode;
using perfboard::core::Nm;
using perfboard::kernel::Decision;
using perfboard::kernel::ItemRef;
using perfboard::kernel::Journal;
using perfboard::kernel::JournalEntry;
using perfboard::kernel::JournalOp;
using perfboard::kernel::RoutingStep;
using perfboard::kernel::UndoStep;
using perfboard::kicad::FootprintSnapshot;
using perfboard::kicad::NetChange;
using perfboard::kicad::PointNm;
using perfboard::kicad::TextSnapshot;
using perfboard::kicad::UndoRecord;

FootprintSnapshot At(const std::string& id, const std::int64_t xNm)
{
    return {id, PointNm{Nm(xNm), Nm(0)}, 0.0, false, false, {}};
}

// The undo path to `revision`, which must exist, over placement entries only: one merged record (none to the
// head).
UndoRecord PathTo(const Journal& journal, const std::uint64_t revision)
{
    const auto path = journal.UndoPath(revision);
    EXPECT_TRUE(path.IsOk());
    if (!path.IsOk() || path.GetValueConst().empty()) {
        return {};
    }
    EXPECT_EQ(path.GetValueConst().size(), 1U);
    return std::get<UndoRecord>(path.GetValueConst().front());
}

JournalEntry Apply(UndoRecord undo)
{
    JournalEntry entry;
    entry.undo.emplace_back(std::move(undo));
    return entry;
}

// A route entry whose routing step creates `created` (D1-T13).
JournalEntry Route(const std::string& created)
{
    JournalEntry entry;
    entry.kind = JournalEntry::Kind::k_Route;
    entry.undo.emplace_back(RoutingStep{{{created}, {}, std::string(64, 'a'), {}}, std::nullopt});
    entry.router.router = "freerouting";
    entry.router.version = "2.5.0";
    entry.router.outputSha256 = std::string(64, 'b');
    return entry;
}

TEST(JournalTest, RevisionsGrowFromOne)
{
    Journal journal;
    EXPECT_EQ(journal.GetHeadRevision(), 0U);
    EXPECT_EQ(journal.Append(Apply({})), 1U);
    EXPECT_EQ(journal.Append(Apply({})), 2U);
    EXPECT_EQ(journal.GetEntriesConst().back().revision, 2U);
}

TEST(JournalTest, UndoPathToTheHeadIsEmptyAndPastTheHeadIsAnError)
{
    Journal journal;
    journal.Append(Apply({{At("a", 1)}, {}}));
    const auto toHead = journal.UndoPath(1);
    ASSERT_TRUE(toHead.IsOk());
    EXPECT_TRUE(toHead.GetValueConst().empty());
    EXPECT_EQ(journal.UndoPath(2).GetError(), ErrorCode::k_OutOfRange);
}

TEST(JournalTest, UndoPathKeepsTheOldestBeforeStateOfEachFootprintAndNetItem)
{
    Journal journal;
    journal.Append(Apply({{At("a", 1)}, {}}));                          // rev 1
    journal.Append(Apply({{At("a", 2), At("b", 7)}, {{"via1", 10}}}));  // rev 2
    journal.Append(Apply({{At("b", 8)}, {{"via1", 11}, {"via2", 5}}})); // rev 3

    const UndoRecord toOne = PathTo(journal, 1);
    const std::vector<FootprintSnapshot> footprints{At("a", 2), At("b", 7)}; // "before rev 2" for both
    EXPECT_EQ(toOne.footprints, footprints);
    const std::vector<NetChange> nets{{"via1", 10}, {"via2", 5}}; // via1's net at revision 1 is 10
    EXPECT_EQ(toOne.netChanges, nets);

    const UndoRecord toZero = PathTo(journal, 0);
    EXPECT_EQ(toZero.footprints, (std::vector<FootprintSnapshot>{At("a", 1), At("b", 7)}));
    EXPECT_EQ(toZero.netChanges, nets);
}

// D1-T13: a routing step splits the path. Placement steps on each side of it merge on their own; the routing
// step stands between them, in the order the steps are applied (newest entry first).
TEST(JournalTest, UndoPathKeepsRoutingStepsInOrderAndMergesThePlacementRunsAroundThem)
{
    Journal journal;
    journal.Append(Apply({{At("a", 1)}, {}}));               // rev 1
    journal.Append(Route("track-2"));                        // rev 2
    journal.Append(Apply({{At("b", 7)}, {{"track-2", 4}}})); // rev 3: moves b, re-nets the routed track
    journal.Append(Apply({{At("a", 2), At("b", 8)}, {}}));   // rev 4

    const auto path = journal.UndoPath(0);
    ASSERT_TRUE(path.IsOk());
    const std::vector<UndoStep>& steps = path.GetValueConst();
    ASSERT_EQ(steps.size(), 3U);
    // Revisions 4 and 3 merged, first appearance from the oldest (3): b as before 3, then a as before 4.
    EXPECT_EQ(std::get<UndoRecord>(steps[0]), (UndoRecord{{At("b", 7), At("a", 2)}, {{"track-2", 4}}}));
    ASSERT_TRUE(std::holds_alternative<RoutingStep>(steps[1]));
    EXPECT_EQ(std::get<RoutingStep>(steps[1]).summary.createdIds, std::vector<std::string>{"track-2"});
    EXPECT_EQ(std::get<UndoRecord>(steps[2]), (UndoRecord{{At("a", 1)}, {}}));

    // To revision 2 the routing step is not crossed: one merged record.
    EXPECT_EQ(PathTo(journal, 2), (UndoRecord{{At("b", 7), At("a", 2)}, {{"track-2", 4}}}));
}

// M5-T10: a refill entry's routing step (no items) splits the path as a route's does; the merged placement
// records keep every saved part fill (B477), oldest first, and their bytes. The fills themselves are KiCad
// polygons (an opaque handle here), so only their count and bytes can be seen.
TEST(JournalTest, ARefillSplitsThePathAndMergedRecordsKeepEveryPartFill)
{
    UndoRecord first{{At("a", 1)}, {}};
    first.partFills.emplace_back(); // a handle, as a placement commit saves it for a part with a copper zone
    first.partFillsBytes = 100;
    UndoRecord second{{At("a", 2)}, {}};
    second.partFills.emplace_back();
    second.partFillsBytes = 30;
    Journal journal;
    journal.Append(Apply(first));  // rev 1
    journal.Append(Apply(second)); // rev 2
    JournalEntry refill;
    refill.kind = JournalEntry::Kind::k_Refill;
    refill.undo.emplace_back(RoutingStep{{{}, {}, std::string(64, 'a'), {}}, std::nullopt});
    journal.Append(refill); // rev 3

    const auto path = journal.UndoPath(0);
    ASSERT_TRUE(path.IsOk());
    const std::vector<UndoStep>& steps = path.GetValueConst();
    ASSERT_EQ(steps.size(), 2U);
    EXPECT_TRUE(std::holds_alternative<RoutingStep>(steps[0]));
    const auto& placements = std::get<UndoRecord>(steps[1]);
    EXPECT_EQ(placements, (UndoRecord{{At("a", 1)}, {}})); // the oldest footprint state
    EXPECT_EQ(placements.partFills.size(), 2U);
    EXPECT_EQ(placements.partFillsBytes, 130U);
    // The saved fills are in memory only: a record compares equal without them.
    EXPECT_EQ(first, (UndoRecord{{At("a", 1)}, {}}));
    EXPECT_EQ(perfboard::kernel::MeasureEntry(Apply(first)).before,
              perfboard::kernel::MeasureEntry(Apply(UndoRecord{{At("a", 1)}, {}})).before + 100U);
}

// An undo entry's own steps (its redo steps) go into later paths as they are, a routing one too.
TEST(JournalTest, UndoPathWalksThroughAnUndoEntrysMixedSteps)
{
    Journal journal;
    journal.Append(Route("track-1")); // rev 1
    JournalEntry undo;
    undo.kind = JournalEntry::Kind::k_Undo;
    undo.undoneToRevision = 0;
    undo.undo.emplace_back(RoutingStep{{{}, {"track-1"}, std::string(64, 'c'), {}}, std::nullopt});
    journal.Append(std::move(undo));           // rev 2: the redo step brings track-1 back
    journal.Append(Apply({{At("a", 1)}, {}})); // rev 3

    const auto path = journal.UndoPath(1);
    ASSERT_TRUE(path.IsOk());
    const std::vector<UndoStep>& steps = path.GetValueConst();
    ASSERT_EQ(steps.size(), 2U);
    EXPECT_EQ(std::get<UndoRecord>(steps[0]), (UndoRecord{{At("a", 1)}, {}}));
    EXPECT_EQ(std::get<RoutingStep>(steps[1]).summary.removedIds, std::vector<std::string>{"track-1"});
}

TEST(JournalTest, DecisionsCarryRationaleSourcesAndTheFootprint)
{
    Journal journal;
    JournalEntry apply = Apply({});
    apply.intent = "decouple U1";
    apply.ops.push_back({{"op1", "cap at the pin", {{"datasheet", "U1", "p.12", ""}}, {}}, "id-c1"});
    journal.Append(std::move(apply));
    JournalEntry undo;
    undo.kind = JournalEntry::Kind::k_Undo;
    undo.intent = "try again";
    undo.undoneToRevision = 0;
    undo.undo.emplace_back(UndoRecord{{At("id-c1", 5)}, {}});
    journal.Append(std::move(undo));

    const std::vector<Decision> decisions = journal.ToDecisions();
    ASSERT_EQ(decisions.size(), 2U);
    EXPECT_EQ(decisions[0].revision, 1U);
    EXPECT_EQ(decisions[0].intent, "decouple U1");
    EXPECT_EQ(decisions[0].rationale, "cap at the pin");
    ASSERT_EQ(decisions[0].sources.size(), 1U);
    EXPECT_EQ(decisions[0].sources[0].locator, "p.12");
    EXPECT_EQ(decisions[0].items, (std::vector<ItemRef>{{ItemRef::Kind::k_Uuid, "id-c1"}}));
    EXPECT_EQ(decisions[1].revision, 2U);
    EXPECT_EQ(decisions[1].rationale, "undo to revision 0");
    EXPECT_EQ(decisions[1].items, (std::vector<ItemRef>{{ItemRef::Kind::k_Uuid, "id-c1"}}));
}

TEST(JournalTest, ARouteDecisionNamesTheRouterAndItsSession)
{
    Journal journal;
    JournalEntry route = Route("track-1");
    route.intent = "route everything";
    journal.Append(std::move(route));
    const std::vector<Decision> decisions = journal.ToDecisions();
    ASSERT_EQ(decisions.size(), 1U);
    EXPECT_EQ(decisions[0].intent, "route everything");
    EXPECT_EQ(decisions[0].rationale,
              "routed by freerouting 2.5.0 (session sha256 " + std::string(64, 'b') + ")");
    EXPECT_TRUE(decisions[0].items.empty());
}

// ── The property test ──

// A board that follows kicad::BoardEditor's rules for undo records, without KiCad:
// - Apply: snapshots each touched footprint before its first change; "KiCad" may change some nets, each
//   recorded as (item, net before).
// - Restore(record): returns its own record (each footprint of the record as it was, in record order;
//   then the nets it sets back, in the order it sets them, each with the net it had; then the nets
//   "KiCad" changed during the commit); sets the footprints in order, then the nets newest first.
//   With `sideEffects`, "KiCad" may re-net items the record doesn't stage (the tail of the real redo
//   record); that undo is then not exact, but the journal must still rebuild every revision.
// Not modelled: KiCad re-netting an item we staged ourselves (BoardEditor reports it as netsNotRestored).
// On real boards, the integration tests check netsNotRestored == 0 and undo / redo through a move that
// re-nets vias; no test makes KiCad change a net during a restore.
class FakeBoard
{
public:
    static constexpr int k_farVias = 10;

    FakeBoard()
    {
        for (std::int64_t i = 0; i < 12; ++i) {
            const std::string id = "fp" + std::to_string(i);
            m_footprints[id] = {id,    PointNm{Nm(i * 1'000), Nm(0)},    0.0, false,
                                false, {{id + "-ref", 0.0, 0, 0, false}}};
        }
        for (int i = 0; i < 6; ++i) {
            m_nets["via" + std::to_string(i)] = i;
        }
        for (int i = 0; i < k_farVias; ++i) { // only "KiCad" changes these, during restores
            m_nets["far" + std::to_string(i)] = i;
        }
    }

    UndoRecord ApplyRandom(std::mt19937_64& rng, std::vector<FootprintSnapshot>& after)
    {
        UndoRecord undo;
        std::set<std::string> touched;
        const auto changes = 1 + rng() % 3;
        for (std::uint64_t k = 0; k < changes; ++k) {
            FootprintSnapshot& footprint = m_footprints["fp" + std::to_string(rng() % m_footprints.size())];
            if (touched.insert(footprint.id).second) {
                undo.footprints.push_back(footprint);
            }
            Change(footprint, rng);
        }
        SideEffects(undo.netChanges, rng);
        for (const std::string& id : touched) {
            after.push_back(m_footprints[id]);
        }
        return undo;
    }

    UndoRecord Restore(const UndoRecord& record, std::mt19937_64* sideEffects = nullptr)
    {
        UndoRecord redo;
        for (const FootprintSnapshot& snapshot : record.footprints) {
            redo.footprints.push_back(m_footprints.at(snapshot.id));
            m_footprints.at(snapshot.id) = snapshot;
        }
        std::set<std::string> staged;
        for (const NetChange& change : std::views::reverse(record.netChanges)) { // newest first
            redo.netChanges.push_back({change.itemId, m_nets.at(change.itemId)});
            m_nets.at(change.itemId) = change.oldNetCode;
            staged.insert(change.itemId);
        }
        if (sideEffects != nullptr && (*sideEffects)() % 4 == 0) {
            const std::string item = "far" + std::to_string((*sideEffects)() % k_farVias);
            if (!staged.contains(item)) {
                redo.netChanges.push_back({item, m_nets[item]});
                m_nets[item] = static_cast<std::int32_t>((*sideEffects)() % 50);
                m_wasInexact = true;
            }
        }
        return redo;
    }

    // True once if the last Restore made a side effect (its undo was then not exact); resets.
    bool TakeWasInexact() { return std::exchange(m_wasInexact, false); }

private:
    static void Change(FootprintSnapshot& footprint, std::mt19937_64& rng)
    {
        switch (rng() % 5) {
        case 0:
            footprint.anchor.x += Nm(static_cast<std::int64_t>(rng() % 10'001) - 5'000);
            break;
        case 1:
            footprint.angleDegrees += 33.3; // KiCad keeps a double; odd values on purpose
            break;
        case 2:
            footprint.isOnBottom = !footprint.isOnBottom;
            footprint.texts.front().isMirrored = !footprint.texts.front().isMirrored;
            break;
        case 3:
            footprint.isLocked = !footprint.isLocked;
            break;
        default:
            footprint.texts.front().angleDegrees += 180.0; // turned upright
            footprint.texts.front().horizontalAlign =
                static_cast<std::int8_t>(static_cast<int>(rng() % 3) - 1);
            break;
        }
    }

    void SideEffects(std::vector<NetChange>& recorded, std::mt19937_64& rng)
    {
        const auto count = rng() % 3;
        for (std::uint64_t k = 0; k < count; ++k) {
            const std::string item = "via" + std::to_string(rng() % 6);
            recorded.push_back({item, m_nets[item]});
            m_nets[item] = static_cast<std::int32_t>(rng() % 50);
        }
    }

    std::map<std::string, FootprintSnapshot> m_footprints;
    std::map<std::string, std::int32_t> m_nets;
    bool m_wasInexact = false;

    // Not part of the board's state.
    friend bool SameState(const FakeBoard& a, const FakeBoard& b)
    {
        return a.m_footprints == b.m_footprints && a.m_nets == b.m_nets;
    }
};

TEST(JournalPropertyTest, AnyRevisionIsRebuiltExactlyOverTenThousandSteps)
{
    // A fixed seed is the point: the same steps on every machine (with plain modulo, below).
    std::mt19937_64 rng(20261013); // NOLINT(cert-msc32-c,cert-msc51-cpp)
    FakeBoard board;
    Journal journal;
    std::vector<FakeBoard> states{board}; // states[r] = the board at revision r
    std::int64_t undos = 0;
    std::int64_t inexactUndos = 0; // "KiCad" re-netted an item the undo didn't stage
    std::int64_t mismatches = 0;

    for (int step = 0; step < 10'000; ++step) {
        JournalEntry entry;
        if (journal.GetHeadRevision() == 0 || rng() % 10 < 7) {
            entry.undo.emplace_back(board.ApplyRandom(rng, entry.after));
        } else { // undo (or redo) to any revision: one record, as the Session will do it
            const std::uint64_t target = rng() % (journal.GetHeadRevision() + 1);
            entry.kind = JournalEntry::Kind::k_Undo;
            entry.undoneToRevision = target;
            entry.undo.emplace_back(board.Restore(PathTo(journal, target), &rng));
            if (board.TakeWasInexact()) {
                ++inexactUndos;
            } else {
                mismatches += SameState(board, states[target]) ? 0 : 1;
            }
            ++undos;
        }
        journal.Append(std::move(entry));
        states.push_back(board);

        // The property: from the head, the journal rebuilds the state of a random revision exactly.
        const std::uint64_t probe = rng() % (journal.GetHeadRevision() + 1);
        FakeBoard copy = board;
        static_cast<void>(copy.Restore(PathTo(journal, probe)));
        if (!SameState(copy, states[probe])) {
            ADD_FAILURE() << "step " << step << ": revision " << probe << " not rebuilt";
            ++mismatches;
        }
    }
    EXPECT_EQ(mismatches, 0);
    EXPECT_GT(undos, 2'000); // the walk really goes through many undo entries
    // Each "far" via is changed by "KiCad" once, in an undo; after that every later path stages it. So
    // about k_farVias redo records end with a "KiCad" change, and later paths walk through them often.
    EXPECT_GE(inexactUndos, FakeBoard::k_farVias / 2);
    RecordProperty("undos", std::to_string(undos));
    RecordProperty("inexact_undos", std::to_string(inexactUndos));
}

// MeasureEntry (M3-T10): struct sizes plus string lengths, split into before / after / ops / other, with the
// IDs and text snapshots counted again on their own; the journal keeps the running total.
TEST(JournalTest, EntryBytesAddUpAndTheJournalKeepsTheirSum)
{
    using perfboard::kernel::EntryBytes;
    using perfboard::kernel::MeasureEntry;
    JournalEntry entry;
    entry.intent = "move";                                                  // 4 bytes
    FootprintSnapshot before = At("fp-1", 0);                               // ID: 4 bytes
    before.texts.push_back({"text-1", 90.0, 0, 0, false});                  // ID: 6 bytes
    entry.undo.emplace_back(UndoRecord{{before}, {NetChange{"via-1", 3}}}); // net change ID: 5 bytes
    entry.after.push_back(At("fp-1", 1'000));
    JournalOp applied;
    applied.op.opId = "a";        // 1
    applied.op.rationale = "ok";  // 2
    applied.footprintId = "fp-1"; // 4
    entry.ops.push_back(applied);

    const EntryBytes bytes = MeasureEntry(entry);
    EXPECT_EQ(bytes.before, sizeof(FootprintSnapshot) + 4 + sizeof(TextSnapshot) + 6 + sizeof(NetChange) + 5);
    EXPECT_EQ(bytes.after, sizeof(FootprintSnapshot) + 4);
    EXPECT_EQ(bytes.ops, sizeof(JournalOp) + 1 + 2 + 4 + 0); // the Op's ItemRef is empty here
    EXPECT_EQ(bytes.other, sizeof(JournalEntry) + 4);
    EXPECT_EQ(bytes.ids, 4U + 6U + 5U + 4U + 4U);
    EXPECT_EQ(bytes.texts, sizeof(TextSnapshot) + 6);
    EXPECT_EQ(bytes.routing, 0U);
    EXPECT_EQ(bytes.Total(), bytes.before + bytes.after + bytes.ops + bytes.other);

    Journal journal;
    EXPECT_EQ(journal.GetBytes(), 0U);
    journal.Append(entry);
    journal.Append(entry);
    EXPECT_EQ(journal.GetBytes(), 2 * bytes.Total());
}

// L1-F2: a routing record's plain lists are counted (the tracks' order alone is one ID a track on a routed
// board), each list item with its struct and its text; and MeasureSteps is what MeasureEntry counts for the
// steps alone (an undo's size before it is made).
TEST(JournalTest, ARoutingRecordsListsAreCountedAndMeasureStepsIsTheStepsPart)
{
    using perfboard::kernel::MeasureEntry;
    using perfboard::kernel::MeasureSteps;
    namespace kicad = perfboard::kicad;
    JournalEntry bare;
    bare.kind = JournalEntry::Kind::k_Refill;
    bare.undo.emplace_back(RoutingStep{{}, kicad::RoutingRecord{}});
    kicad::RoutingRecord record;
    record.trackOrderBefore = {"track-1", "track-22"};              // 7 + 8 bytes
    record.fillDigestsBefore = {{"zone-1", 0, 1, 2}};               // 6
    record.fillDigestsAfter = {{"zone-1", 0, 3, 4}};                // 6
    record.zoneOverridesBefore = {{"pad-1", 0, 1}};                 // 5
    record.netChanges = {{"via-1", 3}};                             // 5
    record.generatorMembersBefore = {{"group-1", {"m-1", "m-22"}}}; // 7 + 3 + 4
    record.fillsBeforeBytes = 1'000;
    JournalEntry full = bare;
    full.undo.front() = RoutingStep{{}, record};

    const std::size_t lists = 2 * sizeof(std::string) + 15 + 2 * sizeof(kicad::ZoneLayerDigest) + 12 +
                              sizeof(kicad::ZoneOverrideRecord) + 5 + sizeof(NetChange) + 5 +
                              sizeof(kicad::GeneratorMembership) + 7 + 2 * sizeof(std::string) + 7;
    EXPECT_EQ(MeasureEntry(full).routing, MeasureEntry(bare).routing + lists + 1'000);
    EXPECT_EQ(MeasureSteps(full.undo), MeasureEntry(full).routing); // a refill: no router run, no session

    JournalEntry placement = Apply(UndoRecord{{At("fp-1", 0)}, {NetChange{"via-1", 3}}});
    placement.undo.push_back(full.undo.front());
    const auto bytes = MeasureEntry(placement);
    EXPECT_EQ(MeasureSteps(placement.undo), bytes.before + bytes.routing);
    EXPECT_GT(bytes.before, 0U);
}

} // namespace
