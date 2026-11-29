// api::AiViews (M3-T8/T9, M4-T10): the views' format rules (docs/design/ai-views.md), on made-up footprints
// and a hand-made model. Links no KiCad.

#include "perfboard/api/AiViews.hpp"

#include "perfboard/model/BoardBuilder.hpp"

#include <functional>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::api::ViewDecoupling;
using perfboard::api::ViewFootprints;
using perfboard::api::ViewNet;
using perfboard::api::ViewRegions;
using perfboard::api::ViewUnrouted;
using perfboard::kicad::ConnectionEnd;
using perfboard::kicad::FootprintView;
using perfboard::kicad::UnroutedConnection;

constexpr std::int64_t k_mm = 1'000'000;

// For views that never look at the model (refdes, uuid and region queries).
const perfboard::model::Board& NoModel()
{
    static const perfboard::model::Board empty;
    return empty;
}

FootprintView Footprint(const std::string& refdes, const std::int64_t xNm, const std::string& id = "")
{
    FootprintView view;
    view.id = id.empty() ? "id-" + refdes : id;
    view.refdes = refdes;
    view.value = "10k";
    view.library = "R:R_0603";
    view.placement.anchor = {perfboard::core::Nm(xNm), perfboard::core::Nm(2 * k_mm)};
    view.boxMin = {perfboard::core::Nm(xNm - k_mm), perfboard::core::Nm(k_mm)};
    view.boxMax = {perfboard::core::Nm(xNm + k_mm), perfboard::core::Nm(3 * k_mm)};
    view.padCount = 2;
    return view;
}

pb::QueryRequest ItemsQuery(const std::vector<std::string>& refdes)
{
    pb::QueryRequest request;
    for (const std::string& name : refdes) {
        request.mutable_items()->add_items()->set_refdes(name);
    }
    return request;
}

pb::QueryRequest RegionQuery(const std::int64_t minX, const std::int64_t maxX)
{
    pb::QueryRequest request;
    request.mutable_region()->mutable_min()->set_x_nm(minX);
    request.mutable_region()->mutable_min()->set_y_nm(0);
    request.mutable_region()->mutable_max()->set_x_nm(maxX);
    request.mutable_region()->mutable_max()->set_y_nm(10 * k_mm);
    return request;
}

TEST(AiViewsTest, OneFootprintHasTheDocumentedFormat)
{
    FootprintView view = Footprint("R1", 12'345'500); // 12.3455 mm: rounds to 12.346
    view.placement.angle = perfboard::core::Ddeg(900);
    view.placement.isOnBottom = true;
    view.placement.isLocked = true;
    const auto answer = ViewFootprints({view}, NoModel(), ItemsQuery({"R1"}));
    EXPECT_EQ(answer.itemsJson,
              R"({"footprints":[{"ref":"R1","val":"10k","fp":"R:R_0603","at":[12.346,2],"rot":90,"bot":true,)"
              R"("lock":true,"box":[11.346,1,13.346,3],"pads":2}]})");
    EXPECT_EQ(answer.summary, "1 footprint");
}

TEST(AiViewsTest, DefaultsAreLeftOutAndNegativeHalvesRoundAwayFromZero)
{
    FootprintView view = Footprint("R1", -1'500); // -0.0015 mm → -0.002
    view.placement.angle = perfboard::core::Ddeg(-455);
    const auto answer = ViewFootprints({view}, NoModel(), ItemsQuery({"R1"}));
    EXPECT_NE(answer.itemsJson.find(R"("at":[-0.002,2],"rot":-45.5,"box")"), std::string::npos)
        << answer.itemsJson;
    EXPECT_EQ(answer.itemsJson.find("bot"), std::string::npos);
    EXPECT_EQ(answer.itemsJson.find("lock"), std::string::npos);
}

TEST(AiViewsTest, ALockByItsGroupIsShownApart)
{
    FootprintView own = Footprint("R1", 0);
    own.placement.isLocked = true;
    FootprintView byGroup = Footprint("R2", 0);
    byGroup.placement.isLocked = true; // KiCad reports it locked too
    byGroup.isLockedByGroup = true;
    const auto answer = ViewFootprints({own, byGroup}, NoModel(), ItemsQuery({"R1", "R2"}));
    EXPECT_NE(answer.itemsJson.find(R"("ref":"R1",)"), std::string::npos);
    EXPECT_NE(answer.itemsJson.find(R"("lock":true)"), std::string::npos) << answer.itemsJson;
    EXPECT_NE(answer.itemsJson.find(R"("lock":"group")"), std::string::npos) << answer.itemsJson;
    EXPECT_LT(answer.itemsJson.find(R"("lock":true)"), answer.itemsJson.find(R"("lock":"group")"));
}

TEST(AiViewsTest, ItemsAreSortedOnceEachWithUnknownNamesListed)
{
    const std::vector<FootprintView> board{Footprint("R10", 0), Footprint("R2", 0), Footprint("C1", 0)};
    pb::QueryRequest request = ItemsQuery({"R10", "NOPE10", "R2", "NOPE2", "R10", "C1", "NOPE2"});
    request.mutable_items()->add_items()->set_uuid("id-C1"); // the same footprint by uuid
    request.mutable_items()->add_items()->set_uuid("no-such-id");
    const auto answer = ViewFootprints(board, NoModel(), request);
    EXPECT_EQ(answer.itemsJson.find(R"("ref":"C1")"), answer.itemsJson.rfind(R"("ref":"C1")"));
    EXPECT_LT(answer.itemsJson.find(R"("ref":"C1")"), answer.itemsJson.find(R"("ref":"R2")"));
    EXPECT_LT(answer.itemsJson.find(R"("ref":"R2")"), answer.itemsJson.find(R"("ref":"R10")"));
    // Natural order, once each (NOPE2 before NOPE10).
    EXPECT_NE(answer.itemsJson.find(R"(,"unknown":["NOPE2","NOPE10","no-such-id"]})"), std::string::npos)
        << answer.itemsJson;
    EXPECT_EQ(answer.summary, "3 footprints; 3 not found");
}

TEST(AiViewsTest, ARepeatedRefdesCarriesItsUuid)
{
    const std::vector<FootprintView> board{Footprint("R1", 0, "b-id"), Footprint("R1", 0, "a-id"),
                                           Footprint("R2", 0)};
    const auto answer = ViewFootprints(board, NoModel(), ItemsQuery({"R1", "R2"}));
    const std::size_t first = answer.itemsJson.find(R"({"ref":"R1","id":"a-id")"); // repeated: by uuid
    const std::size_t second = answer.itemsJson.find(R"({"ref":"R1","id":"b-id")");
    EXPECT_NE(first, std::string::npos) << answer.itemsJson;
    EXPECT_LT(first, second);
    EXPECT_NE(answer.itemsJson.find(R"({"ref":"R2","val")"), std::string::npos); // unique: no uuid
}

TEST(AiViewsTest, TheCapShowsTheFirstItemsAndCountsTheRest)
{
    std::vector<FootprintView> board;
    for (int i = 1; i <= 5; ++i) {
        board.push_back(Footprint("R" + std::to_string(i), 0));
    }
    pb::QueryRequest request = RegionQuery(-k_mm, k_mm);
    request.set_max_items(2);
    const auto answer = ViewFootprints(board, NoModel(), request);
    EXPECT_NE(answer.itemsJson.find(R"("ref":"R2")"), std::string::npos);
    EXPECT_EQ(answer.itemsJson.find(R"("ref":"R3")"), std::string::npos);
    EXPECT_TRUE(answer.itemsJson.ends_with(R"(],"more":3})")) << answer.itemsJson;
    EXPECT_EQ(answer.summary, "5 footprints in the region, first 2 shown (by refdes)");
}

TEST(AiViewsTest, ARegionTakesEveryBoxThatTouchesIt)
{
    // Boxes: A from -1 to 1 mm, B from 9 to 11 mm, C from 20 to 22 mm.
    const std::vector<FootprintView> board{Footprint("A", 0), Footprint("B", 10 * k_mm),
                                           Footprint("C", 21 * k_mm)};
    const auto answer =
        ViewFootprints(board, NoModel(), RegionQuery(k_mm, 9 * k_mm)); // touches A's and B's edges
    EXPECT_NE(answer.itemsJson.find(R"("ref":"A")"), std::string::npos);
    EXPECT_NE(answer.itemsJson.find(R"("ref":"B")"), std::string::npos);
    EXPECT_EQ(answer.itemsJson.find(R"("ref":"C")"), std::string::npos);
    EXPECT_EQ(ViewFootprints(board, NoModel(), RegionQuery(12 * k_mm, 19 * k_mm)).itemsJson,
              R"({"footprints":[]})");
}

// ── Net and unrouted views (M3-T9) ──

// "U1.4": pad 4 of the part with refdes U1 (and ID "id-U1").
perfboard::kicad::PadRef Ref(const std::string& name)
{
    const std::size_t dot = name.find('.');
    const std::string refdes = name.substr(0, dot);
    return {"id-" + refdes, refdes, name.substr(dot + 1)};
}

ConnectionEnd Pad(const std::string& name)
{
    return {.pad = Ref(name), .kind = "pad", .at = {}};
}

UnroutedConnection Connection(const std::string& net, ConnectionEnd a, ConnectionEnd b, const std::int64_t nm)
{
    return {net, std::move(a), std::move(b), perfboard::core::Nm(nm)};
}

TEST(AiViewsTest, TheUnroutedViewIsLongestFirstWithFixedEnds)
{
    const ConnectionEnd via{
        .pad = {}, .kind = "via", .at = {perfboard::core::Nm(12'500'000), perfboard::core::Nm(-1'000'000)}};
    const std::vector<UnroutedConnection> connections{
        Connection("GND", Pad("R10.1"), Pad("R2.1"), 2 * k_mm), // ends swapped: R2.1 comes first
        Connection("VCC", Pad("C1.1"), via, 5 * k_mm),
        Connection("A", Pad("U1.2"), Pad("U1.3"), 2 * k_mm), // same length as GND's: by net name
    };
    const auto answer = ViewUnrouted(connections, NoModel(), 0);
    EXPECT_EQ(answer.itemsJson,
              R"({"unrouted":[{"a":"C1.1","b":"via@12.5,-1","len_mm":5,"net":"VCC"},)"
              R"({"a":"U1.2","b":"U1.3","len_mm":2,"net":"A"},)"
              R"({"a":"R2.1","b":"R10.1","len_mm":2,"net":"GND"}],"count":3,"total_mm":9})");
    EXPECT_EQ(answer.summary, "3 unrouted connections, 9 mm in all");
}

TEST(AiViewsTest, TheUnroutedViewCapsButCountsEverything)
{
    std::vector<UnroutedConnection> connections;
    for (int i = 1; i <= 4; ++i) {
        connections.push_back(Connection("N", Pad("R" + std::to_string(i) + ".1"), Pad("C1.1"), i * k_mm));
    }
    const auto answer = ViewUnrouted(connections, NoModel(), 1);
    EXPECT_EQ(answer.itemsJson,
              R"({"unrouted":[{"a":"C1.1","b":"R4.1","len_mm":4,"net":"N"}],"more":3,"count":4,)"
              R"("total_mm":10})");
    EXPECT_EQ(answer.summary, "4 unrouted connections, 10 mm in all, longest 1 shown");
    EXPECT_EQ(ViewUnrouted({}, NoModel(), 0).itemsJson, R"({"unrouted":[],"count":0,"total_mm":0})");
    EXPECT_EQ(ViewUnrouted({}, NoModel(), 0).summary, "0 unrouted connections: all routed");
}

TEST(AiViewsTest, TheNetViewSortsPadsAndCapsEachList)
{
    perfboard::kicad::NetView net{
        .name = "GND", .pads = {Ref("U1.4"), Ref("C10.2"), Ref("C2.2")}, .unrouted = {}};
    auto answer = ViewNet(net, NoModel(), 0);
    EXPECT_EQ(answer.itemsJson,
              R"({"net":"GND","pads":["C2.2","C10.2","U1.4"],"unrouted_count":0,"unrouted_mm":0})");
    EXPECT_EQ(answer.summary, "net GND: 3 pads, all routed");

    net.unrouted = {Connection("GND", Pad("U1.4"), Pad("C2.2"), 1'500'000),
                    Connection("GND", Pad("C10.2"), Pad("C2.2"), 500'000)};
    answer = ViewNet(net, NoModel(), 1);
    EXPECT_EQ(answer.itemsJson,
              R"({"net":"GND","pads":["C2.2"],"more_pads":2,"unrouted_count":2,"unrouted_mm":2,)"
              R"("unrouted":[{"a":"C2.2","b":"U1.4","len_mm":1.5}],"more_unrouted":1})");
    EXPECT_EQ(answer.summary, "net GND: 3 pads, 2 unrouted connections (2 mm); lists capped at 1");
}

// ── Regions and items by net, group or region (M4-T10) ──

perfboard::model::Point Mm(const double x, const double y)
{
    return {perfboard::core::Nm(static_cast<std::int64_t>(x * k_mm)),
            perfboard::core::Nm(static_cast<std::int64_t>(y * k_mm))};
}

// R1 (top, root sheet, at 2 mm), R2 (top, sheet /A/, at 5 mm), U1 (bottom, sheet /A/, at 8 mm), each with a
// 2 x 2 mm courtyard and one pad: R1 and R2 on GND, U1 on VCC. Groups: an unnamed locked one (R1, R2) and
// "PWR" (U1). Rule areas: placement area "A-area" by sheet /A/ (0..6 x 0..4 mm: R2 inside, U1 outside) and an
// unnamed keepout on F.Cu (0..3 x 0..4 mm) with no tracks and no vias.
perfboard::model::Board DesignBoard()
{
    using namespace perfboard::model;
    BoardBuilder builder({"GND", "VCC"});
    const Box courtyard{Mm(-1, -1), Mm(1, 1)};
    const auto add = [&](const char* id, const char* refdes, const double x, const bool isBottom,
                         const char* sheet, const std::uint32_t net) {
        const PartIndex part = builder.AddPart({id,
                                                refdes,
                                                {Mm(x, 2), 0.0, 1.0, 1.0},
                                                isBottom,
                                                false,
                                                courtyard,
                                                false,
                                                perfboard::core::Nm(0),
                                                sheet});
        builder.AddPad({part, Mm(0, 0), NetIndex{net}, std::nullopt});
    };
    add("id-R1", "R1", 2, false, "/", 0);
    add("id-R2", "R2", 5, false, "/A/", 0);
    add("id-U1", "U1", 8, true, "/A/", 1);
    builder.AddGroup({"g1", "", true, true, {0, 1}});
    builder.AddGroup({"g2", "PWR", true, false, {2}});
    RuleArea placement;
    placement.id = "z0";
    placement.name = "A-area";
    placement.layers = {"F.Cu", "B.Cu"};
    placement.outlines = {{Mm(0, 0), Mm(6, 0), Mm(6, 4), Mm(0, 4)}};
    placement.box = {Mm(0, 0), Mm(6, 4)};
    placement.isPlacementArea = true;
    placement.source = PlacementSource::k_Sheet;
    placement.sourceName = "/A/";
    placement.parts = {1, 2};
    builder.AddRuleArea(placement);
    RuleArea keepout;
    keepout.id = "z1";
    keepout.layers = {"F.Cu"};
    keepout.outlines = {{Mm(0, 0), Mm(3, 0), Mm(3, 4), Mm(0, 4)}};
    keepout.box = {Mm(0, 0), Mm(3, 4)};
    keepout.noTracks = true;
    keepout.noVias = true;
    builder.AddRuleArea(keepout);
    return builder.Build();
}

TEST(AiViewsTest, TheRegionsViewListsAreasGroupsAndSheets)
{
    const perfboard::model::Board board = DesignBoard();
    const auto answer = ViewRegions(board, 0);
    EXPECT_EQ(
        answer.itemsJson,
        R"({"regions":[{"name":"A-area","layers":["F.Cu","B.Cu"],"box":[0,0,6,4],"place":{"sheet":"/A/"},)"
        R"("parts":2,"outside":1},{"name":"area-1","auto":true,"layers":["F.Cu"],"box":[0,0,3,4],)"
        R"("no":["tracks","vias"]}],"groups":[{"name":"PWR","parts":1},{"name":"group-1","auto":true,)"
        R"("parts":2,"lock":true}],"sheets":[{"name":"/","parts":1},{"name":"/A/","parts":2}]})");
    EXPECT_EQ(answer.summary, "2 rule areas (1 placement), 2 groups, 2 sheets");
    const auto capped = ViewRegions(board, 1);
    EXPECT_NE(capped.itemsJson.find(R"("more_regions":1)"), std::string::npos);
    EXPECT_NE(capped.itemsJson.find(R"("more_groups":1)"), std::string::npos);
    EXPECT_NE(capped.itemsJson.find(R"("more_sheets":1)"), std::string::npos);
    EXPECT_EQ(capped.summary, "2 rule areas (1 placement), 2 groups, 2 sheets; lists capped at 1");
}

std::string RefsOf(const std::string& json)
{
    std::string refs;
    for (std::size_t at = json.find(R"("ref":")"); at != std::string::npos;
         at = json.find(R"("ref":")", at + 1)) {
        const std::size_t start = at + 7;
        refs += json.substr(start, json.find('"', start) - start) + " ";
    }
    return refs;
}

// U1 (VDD on +3V3, GND, and a pad on ZN, a zone net), C1 100nF beside it, C2 22uF, on a 20 x 10 mm board.
perfboard::model::Board DecouplingBoard()
{
    using namespace perfboard::model;
    BoardBuilder builder({"+3V3", "GND", "ZN"});
    builder.SetOutlineBox(Box{Mm(0, 0), Mm(20, 10)});
    const auto add = [&](const char* refdes, const char* value, const double x,
                         const std::vector<std::pair<std::uint32_t, std::string>>& pins) {
        PartInput part;
        part.id = std::string("id-") + refdes;
        part.refdes = refdes;
        part.value = value;
        part.pose = {Mm(x, 5), 0.0, 1.0, 1.0};
        part.courtyard = Box{Mm(-2, -2), Mm(2, 2)};
        const PartIndex index = builder.AddPart(part);
        double at = -1;
        int number = 1;
        for (const auto& [net, name] : pins) {
            PadInput pad{index, Mm(at, 0), NetIndex{net}, std::nullopt};
            pad.pinName = name;
            pad.number = std::to_string(number++);
            builder.AddPad(pad);
            at += 1;
        }
    };
    add("U1", "MCU", 5, {{0, "VDD"}, {1, "GND"}, {2, "SW"}});
    add("C1", "100nF", 9, {{0, ""}, {1, ""}});
    add("C2", "22uF", 15, {{0, ""}, {1, ""}});
    const std::vector<NetIndex> zones{{2}};
    builder.MarkNetsWithZones(zones);
    return builder.Build();
}

TEST(AiViewsTest, TheDecouplingViewListsRailsPairsAndUnpairedCapacitors)
{
    const perfboard::model::Board board = DecouplingBoard();
    const auto answer = ViewDecoupling(board, board, 0);
    const std::string& json = answer.itemsJson;
    EXPECT_NE(
        json.find(
            R"({"rails":[{"net":"+3V3","role":"power","why":"its name, +3V3, is a power name"},)"
            R"({"net":"GND","role":"ground","why":"its name, GND, is a ground name"},)"
            R"({"net":"ZN","role":"unknown","why":"a copper zone is on it, but nothing names its role"}],)"),
        std::string::npos)
        << json;
    EXPECT_NE(json.find(R"("pairs":[{"cap":"C1","val":"100nF","ic":"U1","net":"+3V3","gnd":"GND",)"
                        R"("power":["C1.1","U1.1"],"ground":["C1.2","U1.2"],"pin_name":"VDD","loop_mm":)"),
              std::string::npos)
        << json;
    EXPECT_EQ(json.find(R"("guess")"), std::string::npos); // left out: chosen by the board as opened
    EXPECT_NE(
        json.find(R"("unpaired":[{"cap":"C2","val":"22uF","bulk":true,)"
                  R"("why":"bulk (22uF, at least 10 uF) on +3V3 and GND: listed, not pulled to a pin"}]})"),
        std::string::npos)
        << json;
    EXPECT_EQ(
        answer.summary,
        "1 decoupling pair, 1 capacitor unpaired (1 bulk); 1 power net, 1 ground net and 1 unknown net");
    const auto capped = ViewDecoupling(board, board, 1);
    EXPECT_NE(capped.itemsJson.find(R"("more_rails":2)"), std::string::npos);
    EXPECT_EQ(capped.summary, answer.summary + "; lists capped at 1");
}

TEST(AiViewsTest, ItemsByNetGroupAndRegionComeFromTheModel)
{
    const perfboard::model::Board board = DesignBoard();
    const std::vector<FootprintView> footprints{Footprint("U1", 8 * k_mm), Footprint("R2", 5 * k_mm),
                                                Footprint("R1", 2 * k_mm)};
    const auto ask = [&](const std::function<void(pb::ItemRef&)>& fill) {
        pb::QueryRequest request;
        fill(*request.mutable_items()->add_items());
        return ViewFootprints(footprints, board, request);
    };
    EXPECT_EQ(RefsOf(ask([](pb::ItemRef& r) { r.set_net("GND"); }).itemsJson), "R1 R2 ");
    EXPECT_EQ(RefsOf(ask([](pb::ItemRef& r) { r.set_group("PWR"); }).itemsJson), "U1 ");
    EXPECT_EQ(RefsOf(ask([](pb::ItemRef& r) { r.set_group("group-1"); }).itemsJson), "R1 R2 ");
    EXPECT_EQ(RefsOf(ask([](pb::ItemRef& r) { r.set_region("A-area"); }).itemsJson), "R2 U1 "); // its parts
    EXPECT_EQ(RefsOf(ask([](pb::ItemRef& r) { r.set_region("area-1"); }).itemsJson),
              "R1 "); // top parts touching it
    const auto unknown = ask([](pb::ItemRef& r) { r.set_net("NOPE"); });
    EXPECT_EQ(unknown.itemsJson, R"({"footprints":[],"unknown":["net:NOPE"]})");
    EXPECT_EQ(unknown.summary, "0 footprints; 1 not found");
    pb::QueryRequest mixed; // the same part twice is listed once
    mixed.mutable_items()->add_items()->set_net("GND");
    mixed.mutable_items()->add_items()->set_refdes("R1");
    mixed.mutable_items()->add_items()->set_group("NOPE");
    const auto both = ViewFootprints(footprints, board, mixed);
    EXPECT_EQ(RefsOf(both.itemsJson), "R1 R2 ");
    EXPECT_NE(both.itemsJson.find(R"("unknown":["group:NOPE"])"), std::string::npos);
    // A group or region can also be named by its ID (for when two share a name).
    EXPECT_EQ(RefsOf(ask([](pb::ItemRef& r) { r.set_group("g2"); }).itemsJson), "U1 ");
    EXPECT_EQ(RefsOf(ask([](pb::ItemRef& r) { r.set_region("z0"); }).itemsJson), "R2 U1 ");
}

// D1-T16b: a few parts asked for by name list each pin's net (pads with no net left out); more parts, or a
// region, don't.
TEST(AiViewsTest, AFewNamedPartsListTheirPinsNets)
{
    using namespace perfboard::model;
    BoardBuilder builder({"GND", "Net-(U1-OUT)"});
    std::vector<FootprintView> footprints;
    for (std::uint32_t k = 0; k <= perfboard::api::k_pinNetsUpTo; ++k) {
        const std::string refdes = "U" + std::to_string(k + 1);
        const PartIndex part = builder.AddPart({"id-" + refdes,
                                                refdes,
                                                {Mm(k, 1), 0.0, 1.0, 1.0},
                                                false,
                                                false,
                                                Box{Mm(-1, -1), Mm(1, 1)},
                                                false,
                                                perfboard::core::Nm(0)});
        builder.AddPad({.part = part, .lib = Mm(0, 0), .net = NetIndex{1}, .libCopper = {}, .number = "1"});
        builder.AddPad({.part = part, .lib = Mm(1, 0), .net = NetIndex{0}, .libCopper = {}, .number = "2"});
        builder.AddPad({.part = part, .lib = Mm(2, 0), .net = std::nullopt, .libCopper = {}, .number = "MP"});
        footprints.push_back(Footprint(refdes, k * k_mm));
    }
    const Board board = builder.Build();
    const auto one = ViewFootprints(footprints, board, ItemsQuery({"U1"}));
    EXPECT_NE(one.itemsJson.find(R"x("pads":2,"pins":[["1","Net-(U1-OUT)"],["2","GND"]]})x"),
              std::string::npos)
        << one.itemsJson;
    std::vector<std::string> all;
    all.reserve(footprints.size());
    for (const FootprintView& footprint : footprints) {
        all.push_back(footprint.refdes);
    }
    EXPECT_EQ(ViewFootprints(footprints, board, ItemsQuery(all)).itemsJson.find("\"pins\""),
              std::string::npos);
    EXPECT_EQ(ViewFootprints(footprints, board, RegionQuery(0, k_mm)).itemsJson.find("\"pins\""),
              std::string::npos);
}

// A big part lists its first 64 pins and counts the rest; a thermal pad split into pads of one number, all on
// GND, is listed once.
TEST(AiViewsTest, ABigPartListsItsFirstPinsAndCountsTheRest)
{
    using namespace perfboard::model;
    BoardBuilder builder({"GND", "SIG"});
    const PartIndex part = builder.AddPart({"id-U1",
                                            "U1",
                                            {Mm(0, 1), 0.0, 1.0, 1.0},
                                            false,
                                            false,
                                            Box{Mm(-1, -1), Mm(1, 1)},
                                            false,
                                            perfboard::core::Nm(0)});
    for (int pin = 1; pin <= 70; ++pin) {
        builder.AddPad({.part = part,
                        .lib = Mm(pin, 0),
                        .net = NetIndex{1},
                        .libCopper = {},
                        .number = std::to_string(pin)});
    }
    for (int piece = 0; piece < 9; ++piece) { // the thermal pad: 9 pads numbered 71
        builder.AddPad(
            {.part = part, .lib = Mm(piece, 1), .net = NetIndex{0}, .libCopper = {}, .number = "71"});
    }
    const std::string json =
        ViewFootprints({Footprint("U1", 0)}, builder.Build(), ItemsQuery({"U1"})).itemsJson;
    EXPECT_NE(json.find(R"(["64","SIG"]],"pins_more":7})"), std::string::npos) << json; // 65-70 and 71 once
    EXPECT_EQ(json.find(R"(["65","SIG"])"), std::string::npos);
}

// Two parts share refdes X: the model names them apart, and every view uses those names.
TEST(AiViewsTest, PartsSharingARefdesAreNamedApartInEveryView)
{
    using namespace perfboard::model;
    BoardBuilder builder({"N"});
    for (const char* id : {"id-X-a", "id-X-b"}) {
        const PartIndex part = builder.AddPart({id,
                                                "X",
                                                {Mm(1, 1), 0.0, 1.0, 1.0},
                                                false,
                                                false,
                                                Box{Mm(-1, -1), Mm(1, 1)},
                                                false,
                                                perfboard::core::Nm(0)});
        builder.AddPad({part, Mm(0, 0), NetIndex{0}, std::nullopt});
    }
    const Board board = builder.Build();
    const std::string a = board.GetDesignConst().partNames[0];
    const std::string b = board.GetDesignConst().partNames[1];
    ASSERT_NE(a, b);
    ASSERT_TRUE(a.starts_with("X@"));
    const perfboard::kicad::PadRef padA{"id-X-a", "X", "1"};
    const perfboard::kicad::PadRef padB{"id-X-b", "X", "1"};
    const perfboard::kicad::NetView net{.name = "N", .pads = {padA, padB}, .unrouted = {}};
    EXPECT_NE(ViewNet(net, board, 0).itemsJson.find("\"" + a + ".1\",\"" + b + ".1\""), std::string::npos);
    const UnroutedConnection line{"N", {padA, "pad", {}}, {padB, "pad", {}}, perfboard::core::Nm(k_mm)};
    EXPECT_NE(ViewUnrouted({line}, board, 0).itemsJson.find("\"a\":\"" + a + ".1\""), std::string::npos);
    const auto answer = ViewFootprints({Footprint("X", k_mm, "id-X-a"), Footprint("X", k_mm, "id-X-b")},
                                       board, ItemsQuery({"X"}));
    EXPECT_NE(answer.itemsJson.find(R"({"ref":"X","name":")" + a + R"(","id":"id-X-a","val")"),
              std::string::npos);
}

TEST(AiViewsTest, APlacementAreaWithUnknownPartsSaysSo)
{
    using namespace perfboard::model;
    BoardBuilder builder({});
    RuleArea block;
    block.id = "b";
    block.name = "block";
    block.layers = {"F.Cu"};
    block.box = {Mm(0, 0), Mm(1, 1)};
    block.isPlacementArea = true;
    block.source = PlacementSource::k_DesignBlock;
    block.arePartsKnown = false;
    builder.AddRuleArea(block);
    EXPECT_EQ(ViewRegions(builder.Build(), 0).itemsJson,
              R"({"regions":[{"name":"block","layers":["F.Cu"],"box":[0,0,1,1],"place":{"block":""},)"
              R"("parts_known":false}],"groups":[],"sheets":[]})");
}

} // namespace
