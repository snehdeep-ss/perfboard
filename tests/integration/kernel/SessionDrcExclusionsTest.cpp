// M5-T5 (B2): the board's own DRC exclusions, read as KiCad reads them. cm5's project excludes five findings
// (two courtyard overlaps with J1, three vias left as test points); four of them match its board (M2-T13 saw
// kicad-cli exclude three via_dangling and one courtyards_overlap). They come back marked, with the
// designer's comment, and aren't counted. KiCad's key holds the place it reports a finding at, so moving a
// part loses its exclusions, and an undo brings them back.
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <map>
#include <numeric>
#include <string>
#include <vector>

namespace {

using perfboard::kicad::BoardInspector;
using namespace perfboard::kernel;

// The cm5 project's exclusions that still match (CM5_MINIMA_3.kicad_pro has five; B2 and the M5 plan's exit
// check 10 count four, the number kicad-cli --severity-exclusions lists).
constexpr std::int64_t k_cm5Excluded = 4;
// J1, the big connector whose courtyard the excluded overlaps share ("Intentional Overlap").
constexpr const char* k_j1Id = "11659109-eea0-488c-af3a-a134aa53be7b";

std::vector<const BoardInspector::DrcViolation*> Excluded(const BoardInspector::DrcResult& drc)
{
    std::vector<const BoardInspector::DrcViolation*> excluded;
    for (const BoardInspector::DrcViolation& violation : drc.violations) {
        if (violation.isExcluded) {
            excluded.push_back(&violation);
        }
    }
    return excluded;
}

// A courtyard overlap of J1 with the part `partId`.
auto OverlapsJ1(const std::string& partId)
{
    return [partId](const BoardInspector::DrcViolation& violation) {
        const auto names = [&violation](const std::string& id) {
            return std::ranges::any_of(violation.items, [&id](const auto& item) { return item.id == id; });
        };
        return violation.type == "courtyards_overlap" && names(k_j1Id) && names(partId);
    };
}

std::int64_t Total(const std::map<std::string, std::int64_t>& byType)
{
    return std::accumulate(byType.begin(), byType.end(), std::int64_t{0},
                           [](const std::int64_t sum, const auto& entry) { return sum + entry.second; });
}

std::filesystem::path Cm5()
{
    return perfboard::test_boards::FindTestBoard("CM5_MINIMA_3").path;
}

SessionOptions Options()
{
    return {.engineCommit = "test", .kicadCommit = "test", .shouldFingerprintEntries = false};
}

// One test, so cm5 loads once: 1.9 s with its three full DRCs (the cloud run, 2026-11-17), so it stays in the
// quick tests (B223).
TEST(SessionDrcExclusionsTest, ExcludedFindingsAreMarkedNotCountedAndFollowThePlace)
{
    Session session(Cm5(), Options());
    const BoardInspector::DrcResult drc = session.RunDrc();
    ASSERT_TRUE(drc.failure.empty()) << drc.failure;

    const std::vector<const BoardInspector::DrcViolation*> excluded = Excluded(drc);
    EXPECT_EQ(static_cast<std::int64_t>(excluded.size()), k_cm5Excluded);
    for (const BoardInspector::DrcViolation* violation : excluded) {
        EXPECT_FALSE(violation->exclusionComment.empty()) << violation->type << " " << violation->message;
    }
    EXPECT_EQ(Total(drc.excludedByType), k_cm5Excluded);
    const auto counted = static_cast<std::int64_t>(drc.violations.size() - excluded.size());
    EXPECT_EQ(drc.errors + drc.warnings, counted);
    EXPECT_EQ(Total(drc.countByType), counted);
    // The excluded overlap of J1 (with J601 or H102, whichever still matches) and its other part.
    const auto overlap = std::ranges::find_if(excluded, [](const BoardInspector::DrcViolation* violation) {
        return violation->type == "courtyards_overlap";
    });
    ASSERT_NE(overlap, excluded.end());
    const auto other =
        std::ranges::find_if((*overlap)->items, [](const auto& item) { return item.id != k_j1Id; });
    ASSERT_NE(other, (*overlap)->items.end());
    const auto isTheOverlap = OverlapsJ1(other->id);

    // That part 0.1 mm right and down: the courtyards still overlap, but KiCad reports the overlap at another
    // place. Both ways, since KiCad reports the point Collide gives, which can be on J1's outline (J1 is
    // "A").
    const std::uint64_t start = session.GetHeadRevision();
    const std::vector<perfboard::kicad::FootprintInfo> parts = session.ListFootprints();
    const auto part = std::ranges::find(parts, other->id, &perfboard::kicad::FootprintInfo::id);
    ASSERT_NE(part, parts.end());
    PlaceAt nudge;
    nudge.item = {.kind = ItemRef::Kind::k_Uuid, .value = part->id};
    const perfboard::core::Nm step(perfboard::core::k_nmPerMm / 10);
    nudge.position = {part->placement.anchor.x + step, part->placement.anchor.y + step};
    nudge.rotation = part->placement.angle;
    Transaction transaction;
    transaction.intent = "test: nudge " + part->refdes;
    transaction.ops.push_back({.opId = "nudge", .rationale = {}, .sources = {}, .kind = nudge});
    ASSERT_TRUE(session.Apply(transaction).isCommitted);

    const BoardInspector::DrcResult moved = session.RunDrc();
    const auto stillOverlapping = std::ranges::find_if(moved.violations, isTheOverlap);
    ASSERT_NE(stillOverlapping, moved.violations.end()) << "the nudge should keep the courtyards overlapping";
    EXPECT_FALSE(stillOverlapping->isExcluded) << "the exclusion's place no longer matches, as in KiCad";
    EXPECT_EQ(static_cast<std::int64_t>(Excluded(moved).size()), k_cm5Excluded - 1);

    ASSERT_TRUE(session.Undo(start, "test: back").isCommitted);
    const BoardInspector::DrcResult back = session.RunDrc();
    const auto again = std::ranges::find_if(back.violations, isTheOverlap);
    ASSERT_NE(again, back.violations.end());
    EXPECT_TRUE(again->isExcluded);
    EXPECT_EQ(static_cast<std::int64_t>(Excluded(back).size()), k_cm5Excluded);
}

} // namespace
