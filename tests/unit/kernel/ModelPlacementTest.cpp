// Tests for MakePlacementTransaction (perfboard/kernel/ModelPlacement.hpp, M4-T7): only parts that differ get
// an op, ops come in part (ID) order and name their part by its unique name (B212), a locked part is refused
// by the planner and nothing changes. A hand-made model, no KiCad.

#include "perfboard/kernel/ModelPlacement.hpp"

#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/model/BoardBuilder.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::k_nmPerMm;
using perfboard::core::Nm;
using perfboard::kicad::PointNm;
using namespace perfboard::kernel;
using namespace perfboard::model;

Point Mm(const std::int64_t x, const std::int64_t y)
{
    return {Nm(x * k_nmPerMm), Nm(y * k_nmPerMm)};
}

// Parts in ID order: a (top, 0°), b (bottom, 90°), c (top, locked), d (top, 12.345°: off the 0.1° grid).
Board Model()
{
    BoardBuilder builder({});
    const Box courtyard{Mm(-1, -1), Mm(1, 1)};
    static_cast<void>(builder.AddPart(
        {"id-a", "R1", {Mm(10, 10), 0.0, 1.0, 1.0}, false, false, courtyard, false, Nm(2 * k_nmPerMm)}));
    static_cast<void>(builder.AddPart(
        {"id-b", "R2", {Mm(20, 10), 90.0, 1.0, 1.0}, true, false, courtyard, false, Nm(2 * k_nmPerMm)}));
    static_cast<void>(builder.AddPart(
        {"id-c", "U1", {Mm(30, 10), 0.0, 1.0, 1.0}, false, true, courtyard, false, Nm(2 * k_nmPerMm)}));
    static_cast<void>(builder.AddPart(
        {"id-d", "R3", {Mm(40, 10), 12.345, 1.0, 1.0}, false, false, courtyard, false, Nm(2 * k_nmPerMm)}));
    return builder.Build();
}

// Every part where it is now.
std::vector<PartTarget> AsTheyAre(const Board& model)
{
    std::vector<PartTarget> targets;
    for (std::uint32_t p = 0; p < model.PartCount(); ++p) {
        targets.push_back({PartIndex{p}, model.GetPose({p}), model.IsBottom({p})});
    }
    return targets;
}

const PlaceAt& PlaceOf(const Op& op)
{
    return std::get<PlaceAt>(op.kind);
}

TEST(ModelPlacementTest, PartsWhereTheyAreGetNoOp)
{
    const Board model = Model();
    const Transaction transaction = MakePlacementTransaction(model, AsTheyAre(model));
    EXPECT_TRUE(transaction.ops.empty());
    EXPECT_EQ(transaction.intent, "model placement");
    EXPECT_TRUE(transaction.isAtomic);
    EXPECT_FALSE(transaction.isDryRun);
}

TEST(ModelPlacementTest, OnlyPartsThatDifferGetAnOpInPartOrder)
{
    const Board model = Model();
    std::vector<PartTarget> targets = AsTheyAre(model);
    targets[3].pose.anchor.x += Nm(1);  // d: moved by 1 nm
    targets[1].isBottom = false;        // b: flipped to the top
    targets[0].pose.angle = Ddeg(-900); // a: turned
    const std::vector<PartTarget> reversed(targets.rbegin(), targets.rend());
    const Transaction transaction = MakePlacementTransaction(model, reversed, "try 7");
    ASSERT_EQ(transaction.ops.size(), 3U);
    EXPECT_EQ(transaction.intent, "try 7");
    EXPECT_EQ(transaction.ops[0].opId, "model:id-a");
    EXPECT_EQ(transaction.ops[1].opId, "model:id-b");
    EXPECT_EQ(transaction.ops[2].opId, "model:id-d");
    const PlaceAt& a = PlaceOf(transaction.ops[0]);
    EXPECT_EQ(a.item, (ItemRef{ItemRef::Kind::k_Refdes, "R1"})); // by name, so a journal shows it (B212)
    EXPECT_EQ(a.position, (PointNm{Nm(10 * k_nmPerMm), Nm(10 * k_nmPerMm)}));
    EXPECT_EQ(a.rotation, Ddeg(-900));
    EXPECT_EQ(a.side, Side::k_Top);
    EXPECT_EQ(PlaceOf(transaction.ops[1]).side, Side::k_Top);
    EXPECT_EQ(PlaceOf(transaction.ops[1]).rotation, Ddeg(900));
    // d's angle is the nearest 0.1° step of 12.345°: the op sets it (the part moved, so it is placed anew).
    EXPECT_EQ(PlaceOf(transaction.ops[2]).rotation, Ddeg(123));
}

// Parts at 10 mm steps along y = 10 mm, each with the refdes and ID given.
Board PartsNamed(const std::vector<std::pair<std::string, std::string>>& refdesAndIds)
{
    BoardBuilder builder({});
    const Box courtyard{Mm(-1, -1), Mm(1, 1)};
    std::int64_t x = 10;
    for (const auto& [refdes, id] : refdesAndIds) {
        static_cast<void>(builder.AddPart(
            {id, refdes, {Mm(x, 10), 0.0, 1.0, 1.0}, false, false, courtyard, false, Nm(2 * k_nmPerMm)}));
        x += 10;
    }
    return builder.Build();
}

// The item of the op that moves `part` 1 mm right.
ItemRef ItemOfMoved(const Board& model, const std::uint32_t part)
{
    std::vector<PartTarget> targets = AsTheyAre(model);
    targets[part].pose.anchor.x += Nm(k_nmPerMm);
    const Transaction transaction = MakePlacementTransaction(model, targets);
    EXPECT_EQ(transaction.ops.size(), 1U);
    return transaction.ops.empty() ? ItemRef{} : PlaceOf(transaction.ops[0]).item;
}

TEST(ModelPlacementTest, ARepeatedRefdesIsNamedByItsUniqueName)
{
    const Board model = PartsNamed(
        {{"R1", "1a2b3c4d-0000-0000-0000-000000000001"}, {"R1", "5e6f7a8b-0000-0000-0000-000000000002"}});
    const ItemRef item = ItemOfMoved(model, 1);
    EXPECT_EQ(item, (ItemRef{ItemRef::Kind::k_Refdes, "R1@5e6f7a8b"}));
    const std::variant<PartIndex, ErrorInfo> resolved = ResolvePart(item, model);
    ASSERT_TRUE(std::holds_alternative<PartIndex>(resolved));
    EXPECT_EQ(std::get<PartIndex>(resolved), PartIndex{1}); // the planner (and replay) finds the same part
}

TEST(ModelPlacementTest, ANameThatDoesntLeadBackGivesTheID)
{
    // Two parts "R2" and two parts "R2@1a2b3c4d": the first R2's name "R2@1a2b3c4d" is also the others'
    // refdes.
    const std::string first = "1a2b3c4d-0000-0000-0000-000000000001";
    const Board model = PartsNamed({{"R2", first},
                                    {"R2", "5e6f7a8b-0000-0000-0000-000000000002"},
                                    {"R2@1a2b3c4d", "9a9a9a9a-0000-0000-0000-000000000003"},
                                    {"R2@1a2b3c4d", "8b8b8b8b-0000-0000-0000-000000000004"}});
    ASSERT_EQ(model.GetDesignConst().partNames[0], "R2@1a2b3c4d");
    EXPECT_EQ(ItemOfMoved(model, 0), (ItemRef{ItemRef::Kind::k_Uuid, first}));
    // A refdes too long to look up by name.
    const std::string longRefdes(k_maxNameBytes + 1, 'J');
    const std::string id = "7c7c7c7c-0000-0000-0000-000000000005";
    EXPECT_EQ(ItemOfMoved(PartsNamed({{longRefdes, id}}), 0), (ItemRef{ItemRef::Kind::k_Uuid, id}));
}

TEST(ModelPlacementTest, AnglesAreComparedFolded)
{
    const Board model = Model();
    std::vector<PartTarget> targets = AsTheyAre(model);
    targets[0].pose.angle = Ddeg(3600);  // a at 0°: a full turn is no change
    targets[1].pose.angle = Ddeg(-2700); // b at 90°: the same angle
    EXPECT_TRUE(MakePlacementTransaction(model, targets).ops.empty());
}

TEST(ModelPlacementTest, AnOffGridPartThatKeepsItsSearchPoseKeepsKicadsExactAngle)
{
    const Board model = Model();
    ASSERT_TRUE(model.IsAngleOffGrid({3}));
    const std::vector<PartTarget> targets{{PartIndex{3}, model.GetPose({3}), false}};
    EXPECT_TRUE(MakePlacementTransaction(model, targets).ops.empty());
}

TEST(ModelPlacementTest, ALockedPartIsRefusedByThePlannerAndNothingChanges)
{
    const Board model = Model();
    std::vector<PartTarget> targets = AsTheyAre(model);
    targets[0].pose.anchor.x += Nm(k_nmPerMm); // a: free
    targets[2].pose.anchor.x += Nm(k_nmPerMm); // c: locked
    const Transaction transaction = MakePlacementTransaction(model, targets);
    ASSERT_EQ(transaction.ops.size(), 2U);
    const Plan plan = PlanTransaction(transaction, model, 0);
    EXPECT_FALSE(plan.HasChanges());
    ASSERT_EQ(plan.results.size(), 2U);
    EXPECT_EQ(plan.results[0].status, OpResult::Status::k_Skipped);
    EXPECT_EQ(plan.results[1].status, OpResult::Status::k_Rejected);
    EXPECT_EQ(plan.results[1].error.value_or(ErrorInfo{}).code, error_code::k_locked);
}

using ModelPlacementDeathTest = ::testing::Test;

TEST_F(ModelPlacementDeathTest, ABadTargetListStopsTheProgram)
{
    const Board model = Model();
    const std::vector<PartTarget> unknown{{PartIndex{4}, {}, false}};
    EXPECT_DEATH(static_cast<void>(MakePlacementTransaction(model, unknown)), "no such part");
    const std::vector<PartTarget> twice{{PartIndex{1}, {}, false}, {PartIndex{1}, {}, true}};
    EXPECT_DEATH(static_cast<void>(MakePlacementTransaction(model, twice)), "a part has two targets");
}

} // namespace
