// model::Board, BoardBuilder and Digest (M4-T4): what goes in comes out, the compressed net lists, the
// estimated courtyard, the digest, and the builder's checks. M4-T6: finding a part by ID, and refreshing one.

#include "perfboard/model/Board.hpp"

#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/Digest.hpp"
#include "perfboard/model/Pose.hpp"

#include <cmath>
#include <functional>
#include <gtest/gtest.h>
#include <set>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::Nm;
using namespace perfboard::model;

Point P(const std::int64_t x, const std::int64_t y)
{
    return {Nm(x), Nm(y)};
}

// Everything a small test board is made of, so a test can change one field and build again.
struct Recipe
{
    std::vector<std::string> nets{"GND", "VCC", "SIG"};
    std::vector<PartInput> parts{{"id-r1",
                                  "R1",
                                  {P(10'000'000, 5'000'000), 90.0, 1.0, 1.0},
                                  false,
                                  false,
                                  Box{P(-1'500'000, -800'000), P(1'500'000, 800'000)},
                                  false,
                                  Nm(2'000'000)},
                                 {"id-u1",
                                  "U1",
                                  {P(30'000'000, 5'000'000), 33.3, 1.0, 1.0},
                                  true,
                                  true,
                                  Box{P(-3'000'000, -3'000'000), P(3'000'000, 3'000'000)},
                                  true,
                                  Nm(4'500'000)},
                                 {"id-tp1",
                                  "TP1",
                                  {P(40'000'000, 9'000'000), 0.0, 1.0, 1.0},
                                  false,
                                  false,
                                  std::nullopt,
                                  false,
                                  Nm(0)}};
    // Pads per part: (lib x, lib y, net or -1). Every pad's copper is 0.9 x 0.6 mm around its centre.
    std::vector<std::vector<std::array<std::int64_t, 3>>> pads{{{-1'000'000, 0, 0}, {1'000'000, 0, 1}},
                                                               {{-1'270'000, -1'270'000, 0},
                                                                {1'270'000, -1'270'000, 1},
                                                                {1'270'000, 1'270'000, 2},
                                                                {-1'270'000, 1'270'000, 0}},
                                                               {{0, 0, 2}}};

    std::optional<Box> outline = Box{P(0, 0), P(50'000'000, 30'000'000)};
    std::vector<std::vector<Point>> rings; // if not empty: the outline instead of `outline`
    std::vector<Group> groups;             // none in the pinned digest's board
    std::vector<RuleArea> areas;           // none in the pinned digest's board
    std::vector<NetClass> netClasses;      // none in the pinned digest's board
    std::vector<NetIndex> zoneNets;        // none in the pinned digest's board
    // Pads with a drilled hole (D1-T13b), as (part, pad within it), each 1 x 1 mm around the pad: none in the
    // pinned digest's board.
    std::vector<std::array<std::uint32_t, 2>> holes;
    // The schematic pin of every pad (D1-T5): name and type; and its number (D1-T9).
    std::string pinName = "VDD";
    std::string pinType = "power_in";
    std::string padNumber = "1";

    [[nodiscard]] std::vector<PadInput> PadInputs(const std::uint32_t part) const
    {
        std::vector<PadInput> inputs;
        for (const auto& pad : pads[part]) {
            inputs.push_back(
                {PartIndex{part}, P(pad[0], pad[1]),
                 pad[2] < 0 ? std::nullopt : std::optional(NetIndex{static_cast<std::uint32_t>(pad[2])}),
                 Box{P(pad[0] - 450'000, pad[1] - 300'000), P(pad[0] + 450'000, pad[1] + 300'000)}, pinName,
                 pinType, padNumber});
        }
        for (const auto& [holePart, pad] : holes) {
            if (holePart == part) {
                const Point at = inputs[pad].lib;
                inputs[pad].libHole =
                    Box{{at.x - Nm(500'000), at.y - Nm(500'000)}, {at.x + Nm(500'000), at.y + Nm(500'000)}};
            }
        }
        return inputs;
    }

    [[nodiscard]] Board Build() const
    {
        BoardBuilder builder(nets);
        if (rings.empty()) {
            builder.SetOutlineBox(outline);
        } else {
            builder.SetOutline(rings);
        }
        for (const Group& group : groups) {
            builder.AddGroup(group);
        }
        for (const RuleArea& area : areas) {
            builder.AddRuleArea(area);
        }
        if (!netClasses.empty()) {
            builder.SetNetClasses(netClasses, std::vector<std::uint32_t>(nets.size(), 0));
        }
        builder.MarkNetsWithZones(zoneNets);
        for (std::uint32_t p = 0; p < parts.size(); ++p) {
            static_cast<void>(builder.AddPart(parts[p]));
            for (const PadInput& pad : PadInputs(p)) {
                builder.AddPad(pad);
            }
        }
        return builder.Build();
    }
};

TEST(BoardTest, WhatGoesInComesOut)
{
    const Board board = Recipe{}.Build();
    ASSERT_EQ(board.PartCount(), 3U);
    ASSERT_EQ(board.PadCount(), 7U);
    ASSERT_EQ(board.NetCount(), 3U);
    EXPECT_EQ(board.GetPose({0}), (SearchPose{P(10'000'000, 5'000'000), Ddeg(900)}));
    EXPECT_EQ(board.GetPose({1}).angle, Ddeg(333));
    EXPECT_TRUE(board.IsBottom({1}));
    EXPECT_TRUE(board.IsLocked({1}));
    EXPECT_TRUE(board.IsLockedByGroup({1}));
    EXPECT_FALSE(board.IsLockedByGroup({0}));
    EXPECT_EQ(board.GetReach({1}), Nm(4'500'000));
    EXPECT_EQ(board.GetReach({2}), Nm(0));
    EXPECT_FALSE(board.IsBottom({0}));
    EXPECT_EQ(board.GetFirstPad({1}), PadIndex{2});
    EXPECT_EQ(board.GetPadCount({1}), 4U);
    EXPECT_EQ(board.GetPart({6}), PartIndex{2});
    EXPECT_EQ(board.GetNet({6}), NetIndex{2});
    EXPECT_EQ(board.GetDesignConst().partRefdes[2], "TP1");
    // R1 at 90°: pad (-1 mm, 0) lands at (anchor x + 0, anchor y + 1 mm).
    EXPECT_EQ(board.GetBoardPosition({0}), P(10'000'000, 6'000'000));
    for (std::uint32_t pad = 0; pad < board.PadCount(); ++pad) {
        EXPECT_EQ(board.GetBoardPosition({pad}),
                  ApplyExact(board.GetLibPosition({pad}), board.GetExactPoseConst(board.GetPart({pad}))));
    }
}

TEST(BoardTest, NetListsHoldEachPadOnceAndEachPartsNetsOnce)
{
    const Board board = Recipe{}.Build();
    const auto gnd = board.GetNetPads({0});
    EXPECT_EQ(std::vector<std::uint32_t>(gnd.begin(), gnd.end()), (std::vector<std::uint32_t>{0, 2, 5}));
    const auto u1 = board.GetPartNets({1}); // GND twice on U1: listed once
    EXPECT_EQ(std::vector<std::uint32_t>(u1.begin(), u1.end()), (std::vector<std::uint32_t>{0, 1, 2}));
    const auto tp1 = board.GetPartNets({2});
    EXPECT_EQ(std::vector<std::uint32_t>(tp1.begin(), tp1.end()), (std::vector<std::uint32_t>{2}));
}

TEST(BoardTest, APartWithNoCourtyardGetsItsPadsCopperBoxPlusAMarginMarkedEstimated)
{
    Recipe recipe;
    recipe.parts[0].courtyard.reset();
    const Board board = recipe.Build();
    EXPECT_TRUE(board.IsCourtyardEstimated({0}));
    EXPECT_FALSE(board.IsCourtyardEstimated({1}));
    EXPECT_EQ(board.GetCourtyardSource({0}), CourtyardSource::k_Pads);
    EXPECT_EQ(board.GetCourtyardSource({1}), CourtyardSource::k_Kicad);
    // R1's pads at ±1 mm, copper ±0.45 x ±0.3 mm around each: copper box ±1.45 x ±0.3 mm, plus 0.25 mm.
    EXPECT_EQ(board.GetLibCourtyard({0}), (Box{P(-1'700'000, -550'000), P(1'700'000, 550'000)}));
    EXPECT_EQ(board.GetLibCourtyard({2}), (Box{P(-700'000, -550'000), P(700'000, 550'000)})); // one pad at 0
}

TEST(BoardTest, AnEstimatedCourtyardHoldsTheFabBodyAndThePadsCopper)
{
    Recipe recipe;
    recipe.parts[0].courtyard.reset();
    // R1's body: taller and narrower than its copper. U1's: unused (U1 has a courtyard).
    recipe.parts[0].fabBody = Box{P(-1'000'000, -800'000), P(1'000'000, 800'000)};
    recipe.parts[1].fabBody = Box{P(-9'000'000, -9'000'000), P(9'000'000, 9'000'000)};
    const Board board = recipe.Build();
    EXPECT_EQ(board.GetCourtyardSource({0}), CourtyardSource::k_FabLines);
    EXPECT_TRUE(board.IsCourtyardEstimated({0}));
    // x from the copper (±1.45 mm), y from the body (±0.8 mm), plus 0.25 mm each side.
    EXPECT_EQ(board.GetLibCourtyard({0}), (Box{P(-1'700'000, -1'050'000), P(1'700'000, 1'050'000)}));
    EXPECT_EQ(board.GetCourtyardSource({1}), CourtyardSource::k_Kicad);
    EXPECT_EQ(board.GetLibCourtyard({1}), (Box{P(-3'000'000, -3'000'000), P(3'000'000, 3'000'000)}));
}

TEST(BoardTest, PartValuesPinsAndZoneNetsAreKept)
{
    Recipe recipe;
    recipe.parts[0].value = "10k";
    recipe.parts[0].libId = "Resistor_SMD:R_0402_1005Metric";
    recipe.zoneNets = {NetIndex{0}};
    const Board board = recipe.Build();
    const Design& design = board.GetDesignConst();
    EXPECT_EQ(design.partValues, (std::vector<std::string>{"10k", "", ""}));
    EXPECT_EQ(design.partLibIds[0], "Resistor_SMD:R_0402_1005Metric");
    ASSERT_EQ(design.padPinNames.size(), board.PadCount());
    EXPECT_EQ(design.padPinNames[0], "VDD");
    EXPECT_EQ(design.padPinTypes[6], "power_in");
    EXPECT_EQ(design.netHasZone, (std::vector<std::uint8_t>{1, 0, 0}));
    // A refresh keeps them: a placement commit can't change them, so its input leaves them empty.
    Board refreshed = recipe.Build();
    PartInput moved = recipe.parts[0];
    moved.value.clear();
    moved.libId.clear();
    std::vector<PadInput> pads = recipe.PadInputs(0);
    for (PadInput& pad : pads) {
        pad.pinName.clear();
        pad.pinType.clear();
    }
    BoardBuilder::RefreshPart(refreshed, {0}, moved, pads);
    EXPECT_EQ(refreshed.GetDesignConst(), design);
}

// The digest of Recipe{} in this format. A change to the model's layout or the digest's order changes it on
// purpose: then update this number in the same commit (M4-T6 and exit check 8 rely on the digest being
// stable).
constexpr std::uint64_t k_recipeDigest = 0xf12faf1a44e148a2ULL; // D1-T13b: holes

// The recipe's outline box as one ring, with a notch cut into its top edge, and a hole.
std::vector<std::vector<Point>> NotchedRings()
{
    return {{P(0, 0), P(20'000'000, 0), P(25'000'000, 4'000'000), P(30'000'000, 0), P(50'000'000, 0),
             P(50'000'000, 30'000'000), P(0, 30'000'000)},
            {P(40'000'000, 20'000'000), P(45'000'000, 20'000'000), P(45'000'000, 25'000'000)}};
}

TEST(BoardTest, TheDigestIsStableAndChangesWithAnyField)
{
    const std::uint64_t base = Digest(Recipe{}.Build());
    EXPECT_EQ(base, k_recipeDigest) << std::hex << "0x" << base;
    EXPECT_EQ(Digest(Recipe{}.Build()), base);
    const std::vector<std::function<void(Recipe&)>> changes{
        [](Recipe& r) { r.parts[0].pose.anchor.x += Nm(1); },
        [](Recipe& r) { r.parts[0].pose.anchor.y += Nm(1); },
        [](Recipe& r) { r.parts[1].pose.angleDegrees = 33.4; },
        [](Recipe& r) { r.parts[1].pose.scaleX = 1.5; },
        [](Recipe& r) { r.parts[1].pose.scaleY = 1.5; },
        [](Recipe& r) { r.parts[0].isBottom = true; },
        [](Recipe& r) { r.parts[0].isLocked = true; },
        [](Recipe& r) { r.parts[1].isLockedByGroup = false; },
        [](Recipe& r) { r.parts[0].reach += Nm(1); },
        [](Recipe& r) { r.parts[0].sheet = "/A/"; },
        [](Recipe& r) { r.parts[0].hasEdgeCuts = true; },
        [](Recipe& r) { r.parts[0].value = "10k"; },
        [](Recipe& r) { r.parts[0].libId = "Resistor_SMD:R_0402_1005Metric"; },
        [](Recipe& r) { r.parts[2].fabBody = Box{P(-2'000'000, -100'000), P(2'000'000, 100'000)}; },
        [](Recipe& r) { r.pinName = "VCC"; },
        [](Recipe& r) { r.pinType = "passive"; },
        [](Recipe& r) { r.padNumber = "A3"; },
        [](Recipe& r) { r.zoneNets = {NetIndex{1}}; },
        [](Recipe& r) { r.groups.push_back({"g", "G", true, false, {0}}); },
        [](Recipe& r) {
            r.groups.push_back({"g", "", true, false, {}});
        }, // an unnamed one, named by the model
        [](Recipe& r) {
            RuleArea area;
            area.id = "a";
            area.name = "A";
            r.areas.push_back(area);
        },
        [](Recipe& r) { r.netClasses.push_back({"Default", Nm(200'000), std::nullopt}); },
        [](Recipe& r) { r.parts[0].courtyard->max.x += Nm(1); },
        [](Recipe& r) { r.parts[0].courtyard.reset(); },
        [](Recipe& r) { r.pads[0][0][0] += 1; },
        [](Recipe& r) { r.pads[0][0][1] += 1; },
        [](Recipe& r) { r.pads[0][0][2] = 2; },
        [](Recipe& r) { r.pads[0][0][2] = -1; },
        [](Recipe& r) { r.parts[2].id = "id-other"; },
        [](Recipe& r) { r.parts[2].refdes = "TP2"; },
        [](Recipe& r) { r.nets[2] = "SIG2"; },
        [](Recipe& r) { r.pads[2].push_back({1, 1, -1}); },
        [](Recipe& r) { r.holes.push_back({1, 0}); },
        [](Recipe& r) { r.holes.push_back({1, 2}); }, // another pad of the same part
        [](Recipe& r) { r.outline->max.x += Nm(1); },
        [](Recipe& r) { r.outline.reset(); },
        [](Recipe& r) { r.rings = NotchedRings(); },
        [](Recipe& r) {
            r.rings = NotchedRings();
            r.rings[1][2].x += Nm(1); // only the hole changes: the outline's box stays
        },
        [](Recipe& r) {
            r.rings = NotchedRings();
            r.rings.pop_back();
        },
    };
    std::set<std::uint64_t> seen{base};
    for (std::size_t i = 0; i < changes.size(); ++i) {
        SCOPED_TRACE(i);
        Recipe recipe;
        changes[i](recipe);
        EXPECT_TRUE(seen.insert(Digest(recipe.Build())).second) << "the digest did not change";
    }
}

using BoardBuilderDeathTest = ::testing::Test;

Box Around(const std::int64_t xNm, const std::int64_t yNm)
{
    return {P(xNm, yNm), P(xNm, yNm)};
}

PartInput Part(const std::string& id, const ExactPose& pose = {})
{
    return {id, "R1", pose, false, false, std::nullopt, false, Nm(0)};
}

// Adds one part with this pose to a fresh builder (a function, so EXPECT_DEATH sees no commas in braces).
void AddPartAt(const std::int64_t xNm, const double angleDegrees, const double scaleX)
{
    BoardBuilder builder({"N"});
    static_cast<void>(builder.AddPart(Part("a", ExactPose{P(xNm, 0), angleDegrees, scaleX, 1.0})));
}

// Adds one part changed by `change` to a fresh builder.
void AddPartWith(const std::function<void(PartInput&)>& change)
{
    PartInput part = Part("a");
    change(part);
    BoardBuilder builder({"N"});
    static_cast<void>(builder.AddPart(part));
}

// Adds a part with an upside-down courtyard.
void AddUpsideDownCourtyard()
{
    PartInput part = Part("a");
    part.courtyard = Box{P(1, 0), P(0, 0)};
    BoardBuilder builder({"N"});
    static_cast<void>(builder.AddPart(part));
}

TEST_F(BoardBuilderDeathTest, BrokenInputStopsTheProgram)
{
    EXPECT_DEATH(
        {
            BoardBuilder builder({"N"});
            builder.AddPad({PartIndex{0}, P(0, 0), std::nullopt, Around(0, 0)});
        },
        "pads must come right after their part");
    EXPECT_DEATH(
        {
            BoardBuilder builder({"N"});
            static_cast<void>(builder.AddPart(Part("same")));
            static_cast<void>(builder.AddPart(Part("same")));
            static_cast<void>(builder.Build());
        },
        "a part ID repeats");
    EXPECT_DEATH(
        {
            BoardBuilder builder({"N"});
            const PartIndex part = builder.AddPart(Part("a"));
            builder.AddPad({part, P(0, 0), NetIndex{1}, Around(0, 0)});
        },
        "a net index is too big");
    EXPECT_DEATH(AddPartAt(3'000'000'000, 0.0, 1.0), "32-bit range");
    EXPECT_DEATH(AddPartAt(0, 0.0, 0.0), "scale is not a usable");
    EXPECT_DEATH(AddPartAt(0, std::nan(""), 1.0), "angle is not a usable");
    EXPECT_DEATH(AddUpsideDownCourtyard(), "courtyard is upside down");
    EXPECT_DEATH(AddPartWith([](PartInput& part) { part.reach = Nm(-1); }), "a reach is negative");
    EXPECT_DEATH(AddPartWith([](PartInput& part) { part.isLockedByGroup = true; }),
                 "a part in a locked group must be locked");
    EXPECT_DEATH(
        {
            BoardBuilder builder({"N"});
            const PartIndex part = builder.AddPart(Part("a"));
            builder.AddPad({part, P(3'000'000'000, 0), std::nullopt, Around(0, 0)});
        },
        "pad offset is outside");
}

TEST(BoardTest, TheOutlineIsItsRingsAndTheirBox)
{
    Recipe recipe;
    // The box as a rectangle ring, corner by corner.
    const Board box = recipe.Build();
    ASSERT_EQ(box.GetOutlineRings().size(), 1U);
    EXPECT_EQ(box.GetOutlineRings()[0],
              (std::vector<Point>{P(0, 0), P(50'000'000, 0), P(50'000'000, 30'000'000), P(0, 30'000'000)}));
    recipe.rings = NotchedRings();
    const Board notched = recipe.Build();
    EXPECT_EQ(notched.GetOutlineRings().size(), 2U);
    EXPECT_EQ(notched.GetOutlineBox(), (Box{P(0, 0), P(50'000'000, 30'000'000)}));
    recipe.rings.clear();
    recipe.outline.reset();
    const Board none = recipe.Build();
    EXPECT_TRUE(none.GetOutlineRings().empty());
    EXPECT_FALSE(none.GetOutlineBox().has_value());
}

TEST(BoardTest, ARefreshedOutlineIsWhatAFreshBuildGives)
{
    Board board = Recipe{}.Build();
    Recipe notched;
    notched.rings = NotchedRings();
    BoardBuilder::RefreshOutline(board, NotchedRings());
    EXPECT_EQ(Digest(board), Digest(notched.Build()));
    BoardBuilder::RefreshOutline(board, {});
    Recipe none;
    none.outline.reset();
    EXPECT_EQ(Digest(board), Digest(none.Build()));
}

// Sets an outline of these rings on a fresh builder.
void SetRings(const std::vector<std::vector<Point>>& rings)
{
    BoardBuilder builder({"N"});
    builder.SetOutline(rings);
}

TEST_F(BoardBuilderDeathTest, ABrokenOutlineStopsTheProgram)
{
    EXPECT_DEATH(
        {
            BoardBuilder builder({"N"});
            builder.MarkNetsWithZones(std::vector<NetIndex>{NetIndex{1}});
        },
        "a zone's net index is too big");
    EXPECT_DEATH(SetRings({{P(0, 0), P(1, 0)}}), "fewer than 3 points");
    EXPECT_DEATH(SetRings({{P(0, 0), P(3'000'000'000, 0), P(0, 1)}}), "outside KiCad's 32-bit range");
}

TEST(BoardTest, FindPartFindsEveryPartByIdAndNothingElse)
{
    const Board board = Recipe{}.Build(); // IDs not added in ID order: "id-tp1" sorts before "id-u1"
    EXPECT_EQ(board.FindPart("id-r1"), PartIndex{0});
    EXPECT_EQ(board.FindPart("id-u1"), PartIndex{1});
    EXPECT_EQ(board.FindPart("id-tp1"), PartIndex{2});
    EXPECT_FALSE(board.FindPart("id-r").has_value());
    EXPECT_FALSE(board.FindPart("").has_value());
    EXPECT_FALSE(BoardBuilder({}).Build().FindPart("id-r1").has_value());
}

// U1 moved, turned, flipped (its pads' lib y negated), unlocked (its group too), reaching further, and its
// courtyard gone (now estimated).
Recipe MovedU1()
{
    Recipe recipe;
    recipe.parts[1].pose = {P(12'000'000, 20'000'000), -45.0, 1.0, 1.0};
    recipe.parts[1].isBottom = false;
    recipe.parts[1].isLocked = false;
    recipe.parts[1].isLockedByGroup = false;
    recipe.parts[1].reach = Nm(5'000'000);
    recipe.parts[1].courtyard.reset();
    for (auto& pad : recipe.pads[1]) {
        pad[1] = -pad[1];
    }
    return recipe;
}

TEST(BoardTest, ARefreshedPartIsWhatAFreshBuildGives)
{
    const Recipe moved = MovedU1();
    Board board = Recipe{}.Build();
    const std::vector<PadInput> pads = moved.PadInputs(1);
    BoardBuilder::RefreshPart(board, {1}, moved.parts[1], pads);
    EXPECT_EQ(Digest(board), Digest(moved.Build()));
    EXPECT_TRUE(board.IsCourtyardEstimated({1}));
    EXPECT_FALSE(board.IsLocked({1}));
    // And back: the board is the one it was.
    const Recipe start;
    const std::vector<PadInput> back = start.PadInputs(1);
    BoardBuilder::RefreshPart(board, {1}, start.parts[1], back);
    EXPECT_EQ(Digest(board), k_recipeDigest);
}

// D1-T13b: a part with holes, moved, keeps them; its hole boxes come from the refresh.
TEST(BoardTest, ARefreshedPartKeepsItsHoles)
{
    Recipe withHoles;
    withHoles.holes = {{1, 0}, {1, 2}};
    Board board = withHoles.Build();
    ASSERT_EQ(board.HoleCount(), 2U);
    EXPECT_EQ(board.GetFirstHole({1}).value, 0U);
    EXPECT_EQ(board.GetHoleCount({1}), 2U);
    EXPECT_EQ(board.GetHoleCount({0}), 0U);
    Recipe moved = MovedU1();
    moved.holes = withHoles.holes;
    BoardBuilder::RefreshPart(board, {1}, moved.parts[1], moved.PadInputs(1));
    EXPECT_EQ(Digest(board), Digest(moved.Build()));
}

// Refreshes U1 of the recipe board after `change` (a function, so EXPECT_DEATH sees no commas in braces).
void RefreshU1(const std::function<void(PartInput&, std::vector<PadInput>&)>& change)
{
    const Recipe recipe;
    Board board = recipe.Build();
    PartInput part = recipe.parts[1];
    std::vector<PadInput> pads = recipe.PadInputs(1);
    change(part, pads);
    BoardBuilder::RefreshPart(board, {1}, part, pads);
}

TEST_F(BoardBuilderDeathTest, ARefreshMustKeepTheIdRefdesPadsAndNets)
{
    EXPECT_DEATH(RefreshU1([](PartInput& part, std::vector<PadInput>&) { part.id = "id-x"; }),
                 "keep the part's ID, refdes and sheet");
    EXPECT_DEATH(RefreshU1([](PartInput& part, std::vector<PadInput>&) { part.sheet = "/other/"; }),
                 "keep the part's ID, refdes and sheet");
    EXPECT_DEATH(RefreshU1([](PartInput& part, std::vector<PadInput>&) { part.refdes = "U2"; }),
                 "keep the part's ID, refdes and sheet");
    EXPECT_DEATH(RefreshU1([](PartInput&, std::vector<PadInput>& pads) { pads.pop_back(); }),
                 "keep the pad count");
    EXPECT_DEATH(RefreshU1([](PartInput&, std::vector<PadInput>& pads) { pads[0].net = NetIndex{2}; }),
                 "keep every pad's net");
    EXPECT_DEATH(RefreshU1([](PartInput&, std::vector<PadInput>& pads) { pads[0].net.reset(); }),
                 "keep every pad's net");
    EXPECT_DEATH(RefreshU1([](PartInput&, std::vector<PadInput>& pads) { pads[0].part = PartIndex{0}; }),
                 "a pad of another part");
    EXPECT_DEATH(RefreshU1([](PartInput& part, std::vector<PadInput>&) { part.pose.scaleX = 0.0; }),
                 "scale is not a usable");
    EXPECT_DEATH(
        RefreshU1([](PartInput&, std::vector<PadInput>& pads) { pads[0].libHole = Box{P(-1, -1), P(1, 1)}; }),
        "keep the pads with holes");
}

TEST(BoardTest, FindPartsByRefdesGivesEveryMatchInIdOrder)
{
    BoardBuilder builder({});
    for (const char* id : {"z", "m", "q", "b"}) { // added out of ID order; "q" has another refdes
        PartInput part = Part(id);
        part.refdes = std::string(id) == "q" ? "R2" : "R1";
        static_cast<void>(builder.AddPart(part));
    }
    const Board board = builder.Build();
    const auto found = board.FindPartsByRefdes("R1");
    std::vector<std::string> ids;
    for (const std::uint32_t part : found) {
        ids.push_back(board.GetDesignConst().partIds[part]);
    }
    EXPECT_EQ(ids, (std::vector<std::string>{"b", "m", "z"}));
    ASSERT_EQ(board.FindPartsByRefdes("R2").size(), 1U);
    EXPECT_EQ(board.GetDesignConst().partIds[board.FindPartsByRefdes("R2").front()], "q");
    EXPECT_TRUE(board.FindPartsByRefdes("R3").empty());
    EXPECT_TRUE(board.FindPartsByRefdes("").empty());
}

TEST(BoardTest, EveryPartGetsAUniqueName)
{
    BoardBuilder builder({});
    const auto add = [&builder](const std::string& id, const std::string& refdes) {
        PartInput part = Part(id);
        part.refdes = refdes;
        static_cast<void>(builder.AddPart(part));
    };
    add("1a2b3c4d-0000-4000-8000-000000000001", "R1");      // unique: its refdes
    add("aaaabbbb-1111-4000-8000-000000000002", "STITCH1"); // repeated: refdes + 8 digits
    add("ccccdddd-2222-4000-8000-000000000003", "STITCH1");
    add("eeeeffff-3333-4000-8000-000000000004", "");   // empty: "@" + 8 digits
    add("00000000-0000-0000-0000-000054a581e5", "J1"); // KiCad's old IDs: after the zeros
    add("00000000-0000-0000-0000-000054a581e6", "J1");
    add("abcdef01-9999-4000-8000-000000000007", "X"); // these two clash at 8 digits
    add("abcdef01-8888-4000-8000-000000000008", "X");
    add("12345678-5555-4000-8000-000000000009", "R1@1a2b3c4d"); // a refdes that looks like a name
    const Board board = builder.Build();
    const std::vector<std::string>& names = board.GetDesignConst().partNames;
    EXPECT_EQ(names[0], "R1");
    EXPECT_EQ(names[1], "STITCH1@aaaabbbb");
    EXPECT_EQ(names[2], "STITCH1@ccccdddd");
    EXPECT_EQ(names[3], "@eeeeffff");
    EXPECT_EQ(names[4], "J1@54a581e5");
    EXPECT_EQ(names[5], "J1@54a581e6");
    EXPECT_EQ(names[6], "X@abcdef019"); // "abcdef01" taken by the other X (smaller ID): one more digit
    EXPECT_EQ(names[7], "X@abcdef01");
    EXPECT_EQ(names[8], "R1@1a2b3c4d");
    EXPECT_EQ(std::set<std::string>(names.begin(), names.end()).size(), names.size());
    EXPECT_EQ(board.GetDesignConst().partRefdes[1], "STITCH1"); // the refdes stays as KiCad has it
    // D1-T17d: each name finds its part; a shared refdes, or no name, finds none
    for (std::uint32_t part = 0; part < names.size(); ++part) {
        EXPECT_EQ(board.FindPartByName(names[part]), PartIndex{part}) << names[part];
    }
    EXPECT_FALSE(board.FindPartByName("STITCH1").has_value());
    EXPECT_FALSE(board.FindPartByName("").has_value());
}

TEST(BoardTest, UnnamedGroupsAndAreasGetFreeNamesInIdOrder)
{
    BoardBuilder builder({});
    static_cast<void>(builder.AddPart(Part("a")));
    static_cast<void>(builder.AddPart(Part("b")));
    builder.AddGroup({"g-z", "", true, false, {1, 0, 1}}); // a part listed twice is kept once
    builder.AddGroup({"g-a", "", true, false, {}});
    builder.AddGroup({"g-m", "group-1", true, false, {0}}); // a board group already called "group-1"
    RuleArea area;
    area.id = "z";
    builder.AddRuleArea(area);
    const Board board = builder.Build();
    const std::vector<Group>& groups = board.GetDesignConst().groups;
    ASSERT_EQ(groups.size(), 3U);
    EXPECT_EQ(groups[0].name, "group-1"); // the board's own
    EXPECT_TRUE(groups[0].isNamed);
    EXPECT_EQ(groups[1].name, "group-2"); // g-a: first unnamed by ID; "group-1" is taken
    EXPECT_EQ(groups[1].id, "g-a");
    EXPECT_FALSE(groups[1].isNamed);
    EXPECT_EQ(groups[2].name, "group-3"); // g-z
    EXPECT_EQ(groups[2].parts, (std::vector<std::uint32_t>{0, 1}));
    EXPECT_EQ(board.GetDesignConst().ruleAreas[0].name, "area-1");
}

TEST_F(BoardBuilderDeathTest, DesignDataMustNameRealParts)
{
    EXPECT_DEATH(
        {
            BoardBuilder builder({});
            static_cast<void>(builder.AddPart(Part("a")));
            builder.AddGroup({"g", "G", true, false, {1}});
            static_cast<void>(builder.Build());
        },
        "names a part that doesn't exist");
    EXPECT_DEATH(
        {
            BoardBuilder builder({"N"});
            builder.SetNetClasses({}, {0});
        },
        "class index is too big");
}

TEST(BoardTest, AnAngleOffTheTenthGridKeepsKicadsAngleAndIsFlagged)
{
    BoardBuilder builder({});
    static_cast<void>(builder.AddPart(Part("a", {P(0, 0), 12.345, 1.0, 1.0}))); // KiCad keeps 10 digits
    static_cast<void>(builder.AddPart(Part("b", {P(0, 0), 33.3, 1.0, 1.0})));
    const Board board = builder.Build();
    EXPECT_TRUE(board.IsAngleOffGrid({0}));
    EXPECT_EQ(board.GetExactPoseConst({0}).angleDegrees, 12.345); // kept exactly
    EXPECT_EQ(board.GetPose({0}).angle, Ddeg(123));               // the nearest 0.1° step
    EXPECT_FALSE(board.IsAngleOffGrid({1}));
}

TEST(BoardTest, AHugeAngleIsFoldedBeforeItIsRounded)
{
    BoardBuilder builder({});
    static_cast<void>(builder.AddPart(
        Part("a", {P(0, 0), 999'999'720.0 + 90.0, 1.0, 1.0}))); // 999,999,720 = 2,777,777 turns
    const Board board = builder.Build();
    EXPECT_EQ(board.GetPose({0}).angle, Ddeg(900));
}

} // namespace
