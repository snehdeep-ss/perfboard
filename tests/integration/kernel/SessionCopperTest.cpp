// Session::GetCopper (M5-T15): the session's copper follows the board. On tests/boards/unused-layers (its
// README: two inner pours saved unfilled, a part whose own copper zone is saved filled): as loaded only the
// part's zone has a fill; after a refill both pours have theirs, and the copper is what a fresh read of the
// board gives; after an undo to revision 0 it is the loaded copper again. The placement model's digest is not
// touched by any of it.
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/CopperReader.hpp"
#include "perfboard/model/Copper.hpp"
#include "perfboard/model/Digest.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using perfboard::kernel::ApplyResult;
using perfboard::kernel::Session;
namespace model = perfboard::model;

perfboard::kernel::SessionOptions Options()
{
    return {.engineCommit = "test", .kicadCommit = "test"};
}

// The layer numbers with a fill, each once.
std::set<std::int32_t> FilledLayers(const model::Copper& copper)
{
    std::set<std::int32_t> layers;
    for (const model::CopperFill& fill : copper.GetFills()) {
        layers.insert(fill.layer);
    }
    return layers;
}

TEST(SessionCopperTest, TheCopperIsReadAgainAfterARefillAndAnUndo)
{
    Session session(perfboard::test_boards::FindTestBoard("unused-layers").path, Options());
    const std::uint64_t modelDigest = model::Digest(session.GetModelConst());
    const model::Copper& loaded = session.GetCopperConst();
    const std::uint64_t atLoad = model::CopperDigest(loaded);
    constexpr std::int32_t k_front = 0; // KiCad's numbers: F.Cu, In1.Cu, In2.Cu
    constexpr std::int32_t k_in1 = 4;
    constexpr std::int32_t k_in2 = 6;
    EXPECT_EQ(FilledLayers(loaded), std::set<std::int32_t>{k_front}); // Z1's own zone only
    EXPECT_EQ(loaded.GetVias().size(), 3U);
    EXPECT_EQ(loaded.GetStackupConst().layers.size(), 4U);

    perfboard::kernel::Transaction refill;
    refill.intent = "test: refill";
    refill.checks.refillZones = true;
    const ApplyResult refilled = session.Apply(refill);
    ASSERT_TRUE(refilled.isCommitted);
    const model::Copper& after = session.GetCopperConst();
    EXPECT_EQ(FilledLayers(after), (std::set<std::int32_t>{k_front, k_in1, k_in2})); // both pours filled
    EXPECT_GT(after.FillPointCount(), 0U);
    const std::uint64_t afterRefill = model::CopperDigest(after);
    EXPECT_NE(afterRefill, atLoad);
    EXPECT_EQ(afterRefill, model::CopperDigest(perfboard::kicad::ReadCopper(session.GetBoardForTests(),
                                                                            session.GetModelConst())));

    const ApplyResult undone = session.Undo(0, "test: undo the refill");
    ASSERT_TRUE(undone.isCommitted);
    EXPECT_EQ(model::CopperDigest(session.GetCopperConst()), atLoad);
    EXPECT_EQ(model::Digest(session.GetModelConst()),
              modelDigest); // the placement model never saw the copper
}

// R1 moved 1 mm to the right, as one transaction.
perfboard::kernel::Transaction MoveR1(const Session& session)
{
    const std::vector<perfboard::kicad::FootprintInfo> parts = session.ListFootprints();
    const auto part = std::ranges::find(parts, std::string("R1"), &perfboard::kicad::FootprintInfo::refdes);
    if (part == parts.end()) {
        throw std::runtime_error("unused-layers has no R1");
    }
    perfboard::kernel::PlaceAt place;
    place.item = {.kind = perfboard::kernel::ItemRef::Kind::k_Uuid, .value = part->id};
    place.position = {.x = part->placement.anchor.x + perfboard::core::Nm(1'000'000),
                      .y = part->placement.anchor.y};
    place.rotation = part->placement.angle;
    perfboard::kernel::Transaction transaction;
    transaction.intent = "test: move R1";
    transaction.ops.push_back({.opId = "move", .rationale = {}, .sources = {}, .kind = place});
    return transaction;
}

TEST(SessionCopperTest, TheCopperSaysWhenItsFillsAreStale)
{
    Session session(perfboard::test_boards::FindTestBoard("unused-layers").path, Options());
    EXPECT_FALSE(session.GetCopperConst().AreFillsStale()); // the fills as saved
    ASSERT_TRUE(session.Apply(MoveR1(session)).isCommitted);
    EXPECT_TRUE(session.GetPourAgeConst().IsStale());
    EXPECT_TRUE(session.GetCopperConst().AreFillsStale());
    perfboard::kernel::Transaction refill;
    refill.intent = "test: refill";
    refill.checks.refillZones = true;
    ASSERT_TRUE(session.Apply(refill).isCommitted);
    EXPECT_FALSE(session.GetCopperConst().AreFillsStale());
}

} // namespace
