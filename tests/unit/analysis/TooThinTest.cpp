// analysis TooThin (M5-T17), on a hand-made model of tests/boards/too-thin (its README has every case and the
// answer it must give): a net given 2 A and a 20 °C rise on 35 um outer copper needs 0.506634 mm, so its 0.25
// mm track is too thin and its 1 mm track is not; the controls 0.506 and 0.507 mm sit each side of that
// limit; an inner layer at 35 um is not checked (B225) and one at 2 oz is; nets with no current, given names
// with no net or no tracks, and a source with no title are named, never skipped; a pour on the layer, copper
// outside the fitted weights and an assumed stackup are said; arcs count with their width and length; the
// switch node's routed length is the sum of its tracks. After the review: a thin track whose centre line lies
// on its own net's pad or fill is not judged, one that leaves it is (only it counted), one beside a pour is,
// stale fills are not used; a rise by the fit far above the allowed one is read as "far too thin"; both fits'
// warnings are kept; a track of no length is never the narrowest.
//
// Over the ~400 lines of docs/STRUCTURE.md: one hand-made board and its hand-worked cases, kept together.
//
// Every expected number is worked by hand here, from Brooks and Adam's outer fit (Eq. 3-2, p. 11):
// ΔT = 215.3 × I² × W^-1.15 × Th^-1.0, I in A, W and Th in mil (1 mil = 25 400 nm), so W = (215.3 × I² / Th /
// ΔT)^(1/1.15). At I = 2 A, Th = 35 000 nm = 1.3779528 mil, ΔT = 20 °C: 215.3 × 4 / 1.3779528 = 624.98514;
// / 20 = 31.249257; ^(1/1.15) = 19.946220 mil = 506 633.99 nm, rounded up to the next nm: **506 634 nm**. The
// rise of a 0.25 mm track (9.8425197 mil) at 2 A: 624.98514 / 9.8425197^1.15 = 624.98514 / 13.869865 =
// **45.061 °C**.

#include "perfboard/analysis/TooThin.hpp"

#include "perfboard/analysis/OwnCopper.hpp"
#include "perfboard/calc/TrackWidth.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/CopperBuilder.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <numbers>
#include <optional>
#include <regex>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace {

using namespace perfboard;

constexpr std::int32_t k_front = 0;
constexpr std::int32_t k_back = 2;
constexpr std::int32_t k_in1 = 4;
constexpr std::int32_t k_in2 = 6;
constexpr std::int64_t k_needed2A20C35UmNm = 506'634; // worked at the top of this file

model::Point Mm(const double x, const double y)
{
    return {core::Nm(std::llround(x * 1e6)), core::Nm(std::llround(y * 1e6))};
}

core::Nm MmLength(const double mm)
{
    return core::Nm(std::llround(mm * 1e6));
}

const std::vector<std::string>& Nets()
{
    static const std::vector<std::string> nets = {"PWR", "EDGE_LO", "EDGE_HI", "INNER", "NOCUR",
                                                  "SW",  "VIN",     "GND",     "VOUT",  "IO1",
                                                  "IO2", "ARC",     "NECK",    "NECK2", "BESIDE"};
    return nets;
}

model::NetIndex Net(const std::string& name)
{
    return {static_cast<std::uint32_t>(std::ranges::find(Nets(), name) - Nets().begin())};
}

// U1 (VIN, GND, SW) at (50, 20) and L1 (SW, VOUT) at (60, 20), as the planted board; R1 and R2 on IO1 and
// IO2.
model::Board PlantedModel()
{
    model::BoardBuilder builder(Nets());
    const auto add = [&](const std::string& refdes, const model::Point at,
                         const std::vector<std::tuple<double, std::string, std::string>>& pins) {
        model::PartInput part;
        part.id = refdes;
        part.refdes = refdes;
        part.value = refdes;
        part.pose = {at, 0.0, 1.0, 1.0};
        part.courtyard = model::Box{Mm(-2, -1), Mm(2, 1)};
        const model::PartIndex index = builder.AddPart(part);
        int number = 1;
        for (const auto& [dx, net, name] : pins) {
            model::PadInput pad{index, Mm(dx, 0), Net(net), std::nullopt};
            pad.pinName = name;
            pad.pinType = "passive";
            pad.number = std::to_string(number++);
            static_cast<void>(builder.AddPad(pad));
        }
    };
    add("U1", Mm(50, 20), {{-1, "VIN", "VIN"}, {0, "GND", "GND"}, {1, "SW", "SW"}});
    add("L1", Mm(60, 20), {{-1, "SW", "1"}, {1, "VOUT", "2"}});
    add("R1", Mm(55, 45), {{-0.5, "IO1", "1"}, {0.5, "IO2", "2"}});
    add("R2", Mm(60, 45), {{-0.5, "IO1", "1"}, {0.5, "IO2", "2"}});
    add("J1", Mm(40, 40), {{0, "NECK", "1"}});  // case 9: one 3 x 3 mm pad
    add("J2", Mm(40, 46), {{0, "NECK2", "1"}}); // the unit cases' second big pad
    builder.SetOutlineBox(model::Box{Mm(10, 10), Mm(70, 50)});
    return builder.Build();
}

// The pads' copper as kicad::ReadRouting gives it (model::RoutingFacts): every pad on F.Cu only, a 0.5 x 0.5
// mm square round its centre, but J1's and J2's 3 x 3 mm.
model::RoutingFacts PadFacts(const model::Board& board)
{
    model::RoutingFacts facts;
    for (std::uint32_t pad = 0; pad < board.PadCount(); ++pad) {
        const model::PadIndex index{pad};
        const std::string& part = board.GetDesignConst().partNames[board.GetPart(index).value];
        const double half = (part == "J1" || part == "J2") ? 1.5 : 0.25;
        const model::Point at = board.GetLibPosition(index);
        const double x = static_cast<double>(at.x.GetValue()) / 1e6;
        const double y = static_cast<double>(at.y.GetValue()) / 1e6;
        facts.padLibCopper.push_back({Mm(x - half, y - half), Mm(x + half, y + half)});
        facts.padCopperLayers.push_back(std::uint64_t{1} << k_front);
    }
    return facts;
}

analysis::TooThinResult Check(const model::Copper& copper, const std::vector<analysis::NetCurrent>& currents)
{
    const model::Board board = PlantedModel();
    const model::RoutingFacts pads = PadFacts(board);
    return analysis::FindTooThinTracks(board, copper, currents, &pads);
}

// F.Cu, In1.Cu, In2.Cu, B.Cu, each `copperUm` thick.
model::Stackup FourLayers(const double copperUm = 35.0, const bool isAssumed = false)
{
    const auto layer = [&](const std::int32_t number, const char* name, const double belowMm) {
        return model::StackLayer{number, name, MmLength(copperUm / 1000.0), MmLength(belowMm)};
    };
    return {{layer(k_front, "F.Cu", 0.2), layer(k_in1, "In1.Cu", 1.06), layer(k_in2, "In2.Cu", 0.2),
             layer(k_back, "B.Cu", 0.0)},
            isAssumed,
            isAssumed ? "the board has no stackup of its own" : ""};
}

class CopperMaker
{
public:
    explicit CopperMaker(model::Stackup stackup = FourLayers()) : m_builder(Nets().size())
    {
        m_builder.SetStackup(std::move(stackup));
    }
    CopperMaker& Track(const std::string& net, const std::int32_t layer, const double widthMm,
                       const double x0, const double y0, const double x1, const double y1)
    {
        m_builder.AddSegment({Mm(x0, y0), Mm(x1, y1), MmLength(widthMm), layer, Net(net)});
        return *this;
    }
    CopperMaker& Via(const std::string& net, const double x, const double y)
    {
        m_builder.AddVia(
            {Mm(x, y), MmLength(0.6), MmLength(0.3), k_front, k_back, model::ViaKind::k_Through, Net(net)});
        return *this;
    }
    // A quarter circle of radius 5 mm round (cx, cy + 5), from (cx, cy) to (cx + 5, cy + 5).
    CopperMaker& QuarterArc(const std::string& net, const std::int32_t layer, const double widthMm,
                            const double cx, const double cy)
    {
        const double half = 5.0 / std::numbers::sqrt2;
        model::ArcInput arc;
        arc.arc = {Mm(cx, cy),
                   Mm(cx + half, cy + 5.0 - half),
                   Mm(cx + 5, cy + 5),
                   Mm(cx, cy + 5),
                   MmLength(widthMm),
                   layer,
                   Net(net)};
        arc.polyline = {arc.arc.start, arc.arc.mid, arc.arc.end};
        m_builder.AddArc(std::move(arc));
        return *this;
    }
    // A pour of `net` on `layer`: a 4 x 4 mm square at (x, y); a teardrop if asked.
    CopperMaker& Pour(const std::string& net, const std::int32_t layer, const double x, const double y,
                      const bool isTeardrop = false)
    {
        model::ZoneInput zone;
        zone.zone.id = std::format("zone-{}", m_zones++);
        zone.zone.net = Net(net);
        zone.zone.isTeardrop = isTeardrop;
        zone.fills.push_back({layer, {{{Mm(x, y), Mm(x + 4, y), Mm(x + 4, y + 4), Mm(x, y + 4)}}}});
        m_builder.AddZone(std::move(zone));
        return *this;
    }
    // A pour of `net` on `layer`: the rectangle (x0, y0) to (x1, y1).
    CopperMaker& PourRect(const std::string& net, const std::int32_t layer, const double x0, const double y0,
                          const double x1, const double y1)
    {
        model::ZoneInput zone;
        zone.zone.id = std::format("zone-{}", m_zones++);
        zone.zone.net = Net(net);
        zone.fills.push_back({layer, {{{Mm(x0, y0), Mm(x1, y0), Mm(x1, y1), Mm(x0, y1)}}}});
        m_builder.AddZone(std::move(zone));
        return *this;
    }
    CopperMaker& Stale()
    {
        m_builder.SetFillsStale(true);
        return *this;
    }
    [[nodiscard]] model::Copper Build() { return m_builder.Build(); }

private:
    model::CopperBuilder m_builder;
    int m_zones = 0;
};

// The planted board's copper (tests/boards/too-thin/README.md, cases 1 to 5 and 7).
CopperMaker& PlantedTracks(CopperMaker& maker)
{
    return maker
        .Track("PWR", k_front, 0.25, 15, 15, 25, 15)      // 1: the 0.25 mm track: too thin
        .Track("PWR", k_front, 1.0, 25, 15, 35, 15)       // 1: the 1 mm track: not listed
        .Track("EDGE_LO", k_front, 0.506, 15, 20, 25, 20) // 2: 634 nm under: too thin
        .Track("EDGE_HI", k_back, 0.507, 15, 25, 25, 25)  // 3: 366 nm over: wide enough
        .Track("INNER", k_in1, 0.25, 15, 30, 25, 30)      // 4: inner at 35 um: not checked
        .Track("NOCUR", k_front, 0.2, 15, 35, 25, 35)     // 5: no current: named
        .Track("SW", k_front, 0.5, 51, 20, 54, 20)        // 7: 3 mm
        .Track("SW", k_front, 0.5, 54, 20, 54, 24)        // 7: 4 mm
        .Via("SW", 54, 24)                                // 7: one via
        .Track("NECK", k_front, 0.2, 39.5, 40, 40.5, 40); // 9: inside J1's pad: not judged
}

model::Copper PlantedCopper()
{
    CopperMaker maker;
    return PlantedTracks(maker).Build();
}

calc::Source PlantedSource(const std::string& what)
{
    return {"user", "tests/boards/too-thin, the planted case", what, {}};
}

analysis::NetCurrent Given(const std::string& net, const double currentMa = 2000.0, const double riseC = 20.0)
{
    return {net, {currentMa, PlantedSource("current")}, {riseC, PlantedSource("rise")}};
}

// currents.json: PWR, EDGE_LO, EDGE_HI, INNER, IO1, NOSUCH and NECK, each 2 A and 20 °C.
std::vector<analysis::NetCurrent> PlantedCurrents()
{
    return {Given("PWR"), Given("EDGE_LO"), Given("EDGE_HI"), Given("INNER"),
            Given("IO1"), Given("NOSUCH"),  Given("NECK")};
}

const analysis::LayerWidthCheck* Find(const analysis::TooThinResult& result, const std::string& net,
                                      const std::int32_t layer)
{
    const auto found = std::ranges::find_if(result.checks, [&](const analysis::LayerWidthCheck& check) {
        return check.net == Net(net) && check.layer == layer;
    });
    return found == result.checks.end() ? nullptr : &*found;
}

std::vector<std::string> Names(const std::vector<model::NetIndex>& nets)
{
    std::vector<std::string> names;
    names.reserve(nets.size());
    for (const model::NetIndex net : nets) {
        names.push_back(Nets()[net.value]);
    }
    return names;
}

// The whole answer as text, to compare two runs.
std::string Summary(const analysis::TooThinResult& result)
{
    std::string text;
    for (const analysis::LayerWidthCheck& check : result.checks) {
        text += std::format("{} {} {} {} {} {} {}|", check.net.value, check.layer,
                            analysis::WidthVerdictName(check.verdict),
                            check.neededWidth ? check.neededWidth->GetValue() : -1, check.thinPieces.size(),
                            check.thinLengthNm.GetValue(), check.why);
    }
    return text;
}

TEST(TooThinTest, PlantedBoardGivesTheHandWorkedAnswers)
{
    const analysis::TooThinResult result = Check(PlantedCopper(), PlantedCurrents());
    // Cases 1 and 2 too thin, 9 covered by its own copper, 3 wide enough, 4 not checked (README).
    EXPECT_EQ(result.tooThinCount, 2U);
    EXPECT_EQ(result.coveredCount, 1U);
    EXPECT_EQ(result.wideEnoughCount, 1U);
    EXPECT_EQ(result.notCheckedCount, 1U);
    ASSERT_EQ(result.checks.size(), 5U);
    EXPECT_EQ(result.checks[0].net, Net("PWR")); // 0.25 / 0.506634 = 0.49, the worst
    EXPECT_EQ(result.checks[1].net, Net("EDGE_LO"));
    EXPECT_EQ(result.checks[2].net, Net("NECK"));
    EXPECT_EQ(result.checks[3].net, Net("EDGE_HI"));
    EXPECT_EQ(result.checks[4].net, Net("INNER"));
    const analysis::LayerWidthCheck& pwr = result.checks[0];
    EXPECT_EQ(pwr.layer, k_front);
    EXPECT_TRUE(pwr.isOuter);
    EXPECT_EQ(pwr.neededWidth, core::Nm(k_needed2A20C35UmNm));
    EXPECT_EQ(pwr.narrowest.width, MmLength(0.25));
    EXPECT_EQ(pwr.pieces, 2U);
    EXPECT_EQ(pwr.trackLengthNm, MmLength(20));
    EXPECT_NEAR(pwr.riseAtNarrowestC.value_or(-1.0), 45.061, 0.001); // worked at the top
    EXPECT_EQ(pwr.copperThickness, core::Nm(35'000));
    EXPECT_EQ(pwr.copperSource.title, "the board's own stackup");
    EXPECT_EQ(pwr.copperSource.locator, "F.Cu copper thickness");
    // Its method: Brooks and Adam's outer fit.
    EXPECT_EQ(pwr.widthSource.locator, "§3, Eq. 3-2, p. 11");
    EXPECT_NE(pwr.why.find("0.506634 mm"), std::string::npos) << pwr.why;
    EXPECT_EQ(Names(result.netsWithNoCurrent), (std::vector<std::string>{"NOCUR", "SW"}));
    EXPECT_EQ(Names(result.givenWithNoTracks), (std::vector<std::string>{"IO1"}));
    EXPECT_EQ(result.givenNotOnBoard, (std::vector<std::string>{"NOSUCH"}));
    EXPECT_TRUE(result.givenTwice.empty());
    EXPECT_EQ(result.tracksWithNoNet, 0U);
    EXPECT_FALSE(result.isStackupAssumed);
    EXPECT_FALSE(result.methodSources.empty());
    EXPECT_FALSE(result.warnings.empty());
}

// The width is the calculator's own (the MCP tool calc_track_width's function), to the nm, and equals the
// hand sum (506 634 nm).
TEST(TooThinTest, NeededWidthEqualsTheCalculatorToTheNanometre)
{
    calc::TrackWidthRequest request;
    request.layer = calc::TrackWidthRequest::Layer::k_Outer;
    request.currentMa = calc::CitedNumber{2000.0, PlantedSource("current")};
    request.copperThickness = calc::CitedLength{35'000, PlantedSource("copper")};
    request.temperatureRiseC = calc::CitedNumber{20.0, PlantedSource("rise")};
    const auto outcome = calc::CalculateTrackWidth(request);
    const auto* done = std::get_if<calc::Calculation<calc::TrackWidthResult>>(&outcome);
    ASSERT_NE(done, nullptr);
    EXPECT_EQ(done->result.widthNm, k_needed2A20C35UmNm);
    const analysis::TooThinResult result = Check(PlantedCopper(), PlantedCurrents());
    const analysis::LayerWidthCheck* pwr = Find(result, "PWR", k_front);
    ASSERT_NE(pwr, nullptr);
    EXPECT_EQ(pwr->neededWidth, core::Nm(done->result.widthNm));
}

// 0.506 mm is 634 nm under the 0.506634 mm needed: too thin (its rise, 20.03 °C, just over 20); 0.507 mm is
// 366 nm over: wide enough (19.98 °C).
TEST(TooThinTest, ControlsSitEachSideOfTheLimit)
{
    const analysis::TooThinResult result = Check(PlantedCopper(), PlantedCurrents());
    const analysis::LayerWidthCheck* low = Find(result, "EDGE_LO", k_front);
    const analysis::LayerWidthCheck* high = Find(result, "EDGE_HI", k_back);
    ASSERT_NE(low, nullptr);
    ASSERT_NE(high, nullptr);
    EXPECT_EQ(low->verdict, analysis::WidthVerdict::k_TooThin);
    EXPECT_EQ(high->verdict, analysis::WidthVerdict::k_WideEnough);
    EXPECT_TRUE(high->isOuter); // B.Cu, the other outer layer
    EXPECT_NEAR(low->riseAtNarrowestC.value_or(-1.0), 20.029, 0.001);
    EXPECT_NEAR(high->riseAtNarrowestC.value_or(-1.0), 19.983, 0.001);
    EXPECT_TRUE(high->thinPieces.empty());
}

// PWR's 0.25 mm track is listed; its 1 mm track is not (exit check 23's words).
TEST(TooThinTest, OnlyTheThinTracksAreListed)
{
    const analysis::TooThinResult result = Check(PlantedCopper(), PlantedCurrents());
    const analysis::LayerWidthCheck* pwr = Find(result, "PWR", k_front);
    ASSERT_NE(pwr, nullptr);
    ASSERT_EQ(pwr->thinPieces.size(), 1U);
    EXPECT_EQ(pwr->thinPieces[0].width, MmLength(0.25));
    EXPECT_EQ(pwr->thinPieces[0].start, Mm(15, 15));
    EXPECT_EQ(pwr->thinPieces[0].end, Mm(25, 15));
    EXPECT_EQ(pwr->thinLengthNm, MmLength(10));
}

// An inner layer at 35 um: the calculator's inner fit is 2 oz only (B225), so not checked, with its refusal.
TEST(TooThinTest, InnerLayerNot2OzIsNotChecked)
{
    const analysis::TooThinResult result = Check(PlantedCopper(), PlantedCurrents());
    const analysis::LayerWidthCheck* inner = Find(result, "INNER", k_in1);
    ASSERT_NE(inner, nullptr);
    EXPECT_FALSE(inner->isOuter);
    EXPECT_EQ(inner->verdict, analysis::WidthVerdict::k_NotChecked);
    EXPECT_FALSE(inner->neededWidth.has_value());
    EXPECT_NE(inner->why.find("UNSUPPORTED_CASE"), std::string::npos) << inner->why;
    EXPECT_NE(inner->why.find("wait for a worked example"), std::string::npos) << inner->why;
    EXPECT_FALSE(std::regex_search(inner->why, std::regex("B[0-9]{2,}"))) << inner->why; // M5-T19
}

// At 2 oz (70 um = 2.7559055 mil) the inner fit (Table 3-1, p. 15) answers: W = (300 × 4 × 2.7559055^-1.52 /
// 20)^(1/1.15); 2.7559055^1.52 = 4.668762, 1200 / 4.668762 / 20 = 12.851372, ^(1/1.15) = 9.210939 mil = 233
// 957.84 nm, rounded up 233 958 nm. A 0.2 mm track there is too thin; the outer tracks at 70 um need less.
TEST(TooThinTest, InnerLayerAt2OzIsChecked)
{
    CopperMaker maker(FourLayers(70.0));
    const model::Copper copper = maker.Track("INNER", k_in1, 0.2, 15, 30, 25, 30).Build();
    const std::vector<analysis::NetCurrent> currents{Given("INNER")};
    const analysis::TooThinResult result = Check(copper, currents);
    ASSERT_EQ(result.checks.size(), 1U);
    EXPECT_EQ(result.checks[0].verdict, analysis::WidthVerdict::k_TooThin);
    EXPECT_EQ(result.checks[0].neededWidth, core::Nm(233'958));
    EXPECT_EQ(result.checks[0].widthSource.locator, "§3, Table 3-1, p. 15");
}

TEST(TooThinTest, NoCurrentIsNotCheckedAndNamed)
{
    const analysis::TooThinResult result = Check(PlantedCopper(), std::vector<analysis::NetCurrent>{});
    EXPECT_TRUE(result.checks.empty());
    EXPECT_EQ(Names(result.netsWithNoCurrent),
              (std::vector<std::string>{"PWR", "EDGE_LO", "EDGE_HI", "INNER", "NOCUR", "SW", "NECK"}));
    EXPECT_TRUE(result.methodSources.empty());
}

// A name not on the board, a net with no tracks and a name given twice: each named; the second current of a
// name given twice is not used (PWR's first, 2 A, judges it).
TEST(TooThinTest, GivenNamesWithNoNetOrNoTracksAreNamed)
{
    const std::vector<analysis::NetCurrent> currents{Given("NOSUCH"), Given("IO1"), Given("PWR"),
                                                     Given("PWR", 100.0)};
    const analysis::TooThinResult result = Check(PlantedCopper(), currents);
    EXPECT_EQ(result.givenNotOnBoard, (std::vector<std::string>{"NOSUCH"}));
    EXPECT_EQ(Names(result.givenWithNoTracks), (std::vector<std::string>{"IO1"}));
    EXPECT_EQ(result.givenTwice, (std::vector<std::string>{"PWR"}));
    ASSERT_EQ(result.checks.size(), 1U);
    EXPECT_EQ(result.checks[0].given, 2U);
    EXPECT_EQ(result.checks[0].neededWidth, core::Nm(k_needed2A20C35UmNm));
}

// A current whose source has no title: the calculator refuses it (SOURCE_MISSING), so not checked.
TEST(TooThinTest, MissingSourceIsNotChecked)
{
    analysis::NetCurrent given = Given("PWR");
    given.currentMa.source.title.clear();
    const std::vector<analysis::NetCurrent> currents{given};
    const analysis::TooThinResult result = Check(PlantedCopper(), currents);
    ASSERT_EQ(result.checks.size(), 1U);
    EXPECT_EQ(result.checks[0].verdict, analysis::WidthVerdict::k_NotChecked);
    EXPECT_NE(result.checks[0].why.find("SOURCE_MISSING"), std::string::npos) << result.checks[0].why;
}

// A pour of PWR on F.Cu is said on F.Cu's answer; a teardrop of PWR on B.Cu is no pour; the answer stays too
// thin.
TEST(TooThinTest, APourOnTheLayerIsSaid)
{
    CopperMaker maker;
    const model::Copper copper = PlantedTracks(maker)
                                     .Track("PWR", k_back, 0.25, 15, 15, 25, 15)
                                     .Pour("PWR", k_front, 40, 30)
                                     .Pour("PWR", k_back, 40, 30, true)
                                     .Build();
    const std::vector<analysis::NetCurrent> currents{Given("PWR")};
    const analysis::TooThinResult result = Check(copper, currents);
    const analysis::LayerWidthCheck* front = Find(result, "PWR", k_front);
    const analysis::LayerWidthCheck* back = Find(result, "PWR", k_back);
    ASSERT_NE(front, nullptr);
    ASSERT_NE(back, nullptr);
    EXPECT_TRUE(front->hasPourOnLayer);
    EXPECT_NE(front->why.find("pour"), std::string::npos) << front->why;
    EXPECT_EQ(front->verdict, analysis::WidthVerdict::k_TooThin);
    EXPECT_FALSE(back->hasPourOnLayer);
    EXPECT_EQ(back->why.find("pour"), std::string::npos) << back->why;
}

// A 0.3 mm quarter arc of radius 5 mm: π/2 × 5 = 7.853982 mm, too thin at 2 A (needs 0.506634 mm).
TEST(TooThinTest, ArcsCountWithTheirWidthAndLength)
{
    CopperMaker maker;
    const model::Copper copper = maker.QuarterArc("ARC", k_front, 0.3, 15, 40).Build();
    const std::vector<analysis::NetCurrent> currents{Given("ARC")};
    const analysis::TooThinResult result = Check(copper, currents);
    ASSERT_EQ(result.checks.size(), 1U);
    const analysis::LayerWidthCheck& arc = result.checks[0];
    EXPECT_EQ(arc.verdict, analysis::WidthVerdict::k_TooThin);
    EXPECT_TRUE(arc.narrowest.isArc);
    EXPECT_EQ(arc.narrowest.width, MmLength(0.3));
    EXPECT_NEAR(static_cast<double>(arc.thinLengthNm.GetValue()), 7'853'982.0, 2.0);
}

// 10 um copper (under 0.5 oz, 17 145 nm) is outside the weights Brooks and Adam fitted: said (B233), still
// answered. At 10 um, W = (215.3 × 4 / 0.3937008 / 20)^(1/1.15) = 109.3724^(1/1.15) = 59.287516 mil = 1 505
// 902.90 nm, rounded up 1 505 903 nm.
TEST(TooThinTest, CopperOutsideTheFittedWeightsIsSaid)
{
    CopperMaker maker(FourLayers(10.0));
    const model::Copper copper = maker.Track("PWR", k_front, 0.25, 15, 15, 25, 15).Build();
    const std::vector<analysis::NetCurrent> currents{Given("PWR")};
    const analysis::TooThinResult result = Check(copper, currents);
    ASSERT_EQ(result.checks.size(), 1U);
    EXPECT_TRUE(result.checks[0].isCopperOutsideFit);
    EXPECT_EQ(result.checks[0].neededWidth, core::Nm(1'505'903));
    EXPECT_NE(result.checks[0].why.find("outside the 0.5 to 3 oz"), std::string::npos)
        << result.checks[0].why;
    EXPECT_FALSE(std::regex_search(result.checks[0].why, std::regex("B[0-9]{2,}"))) << result.checks[0].why;
    // 35 um is inside: nothing said.
    const analysis::TooThinResult planted = Check(PlantedCopper(), PlantedCurrents());
    EXPECT_FALSE(planted.checks[0].isCopperOutsideFit);
    EXPECT_EQ(planted.checks[0].why.find("outside the 0.5 to 3 oz"), std::string::npos);
}

TEST(TooThinTest, AssumedStackupIsSaid)
{
    CopperMaker maker(FourLayers(35.0, true));
    const model::Copper copper = maker.Track("PWR", k_front, 0.25, 15, 15, 25, 15).Build();
    const std::vector<analysis::NetCurrent> currents{Given("PWR")};
    const analysis::TooThinResult result = Check(copper, currents);
    EXPECT_TRUE(result.isStackupAssumed);
    EXPECT_EQ(result.whyStackupAssumed, "the board has no stackup of its own");
    ASSERT_EQ(result.checks.size(), 1U);
    EXPECT_EQ(result.checks[0].copperSource.title,
              "KiCad's default stackup, assumed: the board has no stackup of its own");
}

// Worst first whatever order the currents come in, and the same answer twice.
TEST(TooThinTest, WorstFirstAndDeterministic)
{
    std::vector<analysis::NetCurrent> currents = PlantedCurrents();
    const analysis::TooThinResult first = Check(PlantedCopper(), currents);
    std::ranges::reverse(currents);
    const analysis::TooThinResult reversed = Check(PlantedCopper(), currents);
    ASSERT_EQ(first.checks.size(), reversed.checks.size());
    for (std::size_t k = 0; k < first.checks.size(); ++k) {
        EXPECT_EQ(first.checks[k].net, reversed.checks[k].net);
        EXPECT_EQ(first.checks[k].layer, reversed.checks[k].layer);
    }
    const analysis::TooThinResult again = Check(PlantedCopper(), currents);
    EXPECT_EQ(Summary(reversed), Summary(again));
    EXPECT_EQ(first.checks[0].net, Net("PWR"));
}

// U1's switch node: its tracks 3 + 4 = 7 mm, 2 pieces, 1 via, 0.5 mm the narrowest; the straight line from
// U1's SW pad (51, 20) to L1's (59, 20) 8 mm.
TEST(TooThinTest, SwitchNodeRoutedLength)
{
    const model::Board board = PlantedModel();
    const analysis::PowerLoopsResult loops =
        analysis::MeasurePowerLoops(board, analysis::FindHotLoops(board), {});
    const std::vector<analysis::SwitchNodeTracks> nodes =
        analysis::MeasureSwitchNodeTracks(PlantedCopper(), loops);
    ASSERT_EQ(nodes.size(), 1U);
    EXPECT_EQ(nodes[0].net, Net("SW"));
    EXPECT_EQ(nodes[0].trackLengthNm, MmLength(7));
    EXPECT_EQ(nodes[0].straightNm, MmLength(8));
    EXPECT_EQ(nodes[0].pieces, 2U);
    EXPECT_EQ(nodes[0].vias, 1U);
    EXPECT_EQ(nodes[0].narrowestWidth, MmLength(0.5));
    EXPECT_TRUE(nodes[0].pourLayers.empty());
    CopperMaker maker;
    const model::Copper withPour = PlantedTracks(maker).Pour("SW", k_back, 52, 21).Build();
    EXPECT_EQ(analysis::MeasureSwitchNodeTracks(withPour, loops)[0].pourLayers,
              (std::vector<std::int32_t>{k_back}));
}

// The review's item 2, by hand. J2's pad covers x 38.5 to 41.5, y 44.5 to 47.5 on F.Cu; NECK2's pour on F.Cu
// covers x 41 to 44, y 45 to 47. Every track 0.2 mm, NECK2 given 2 A and 20 °C (needs 0.506634 mm). Samples
// every 0.1 mm along the centre line, both ends included.
// - A: (39.5, 46) to (40.5, 46), 1 mm: all 11 samples in the pad.
// - B: (40.5, 46) to (43.5, 46), 3 mm: x 40.5 to 41.5 in the pad, 41 to 43.5 in the pour: all 31 covered.
// So with A and B only, every thin track is covered: "covered by its own copper: not judged", 2 tracks, 4 mm.
TEST(TooThinTest, ANeckInsideItsPadAndFillIsNotJudged)
{
    CopperMaker maker;
    const model::Copper copper = maker.Track("NECK2", k_front, 0.2, 39.5, 46, 40.5, 46)
                                     .Track("NECK2", k_front, 0.2, 40.5, 46, 43.5, 46)
                                     .PourRect("NECK2", k_front, 41, 45, 44, 47)
                                     .Build();
    const analysis::TooThinResult result = Check(copper, {Given("NECK2")});
    ASSERT_EQ(result.checks.size(), 1U);
    const analysis::LayerWidthCheck& check = result.checks[0];
    EXPECT_EQ(check.verdict, analysis::WidthVerdict::k_CoveredNotJudged);
    EXPECT_EQ(result.coveredCount, 1U);
    EXPECT_EQ(result.tooThinCount, 0U);
    EXPECT_EQ(check.thinPieces.size(), 2U);
    EXPECT_EQ(check.thinLengthNm, MmLength(4));
    EXPECT_FALSE(check.riseAtNarrowestC.has_value()); // no rise printed
    EXPECT_NE(check.why.find("heuristic"), std::string::npos) << check.why;
}

// - C: (43.5, 46) to (46, 46), 2.5 mm: x 44 to 46 off every copper of NECK2. With A, B and C: A and B
// covered, C
//   not: too thin, only C listed (2.5 mm), 2 covered tracks counted apart; the fit's rise at 0.2 mm (7.874016
//   mil): 624.98514 / 7.874016^1.15 = 624.98514 / 10.730642 = 58.243 °C, more than 3 × 20 °C: "far outside"
//   said.
TEST(TooThinTest, ANeckThatLeavesItsFillIsTooThinAlone)
{
    CopperMaker maker;
    const model::Copper copper = maker.Track("NECK2", k_front, 0.2, 39.5, 46, 40.5, 46)
                                     .Track("NECK2", k_front, 0.2, 40.5, 46, 43.5, 46)
                                     .Track("NECK2", k_front, 0.15, 43.5, 46, 46, 46)
                                     .PourRect("NECK2", k_front, 41, 45, 44, 47)
                                     .Build();
    const analysis::TooThinResult result = Check(copper, {Given("NECK2")});
    ASSERT_EQ(result.checks.size(), 1U);
    const analysis::LayerWidthCheck& check = result.checks[0];
    EXPECT_EQ(check.verdict, analysis::WidthVerdict::k_TooThin);
    ASSERT_EQ(check.thinPieces.size(), 1U);
    EXPECT_EQ(check.thinPieces[0].start, Mm(43.5, 46));
    EXPECT_EQ(check.thinLengthNm, MmLength(2.5));
    EXPECT_EQ(check.coveredThinPieces, 2U);
    EXPECT_NEAR(check.riseAtNarrowestC.value_or(-1.0), 81.082, 0.001);
    EXPECT_TRUE(check.isRiseFarOutsideFit);
    EXPECT_NE(check.why.find("far outside what the fit was made from"), std::string::npos) << check.why;
    EXPECT_NE(check.why.find("by the fit for a long track"), std::string::npos) << check.why;
}

// A thin track beside its own pour, not inside it (and the control for "far outside"): BESIDE on F.Cu along y
// 44 from x 20 to 30, its pour x 20 to 30, y 44.2 to 48 (the centre line 0.2 mm off the pour's edge): too
// thin, with the pour note.
TEST(TooThinTest, AThinTrackBesideAPourIsTooThin)
{
    CopperMaker maker;
    const model::Copper copper = maker.Track("BESIDE", k_front, 0.2, 20, 44, 30, 44)
                                     .PourRect("BESIDE", k_front, 20, 44.2, 30, 48)
                                     .Build();
    const analysis::TooThinResult result = Check(copper, {Given("BESIDE")});
    ASSERT_EQ(result.checks.size(), 1U);
    EXPECT_EQ(result.checks[0].verdict, analysis::WidthVerdict::k_TooThin);
    EXPECT_TRUE(result.checks[0].hasPourOnLayer);
    EXPECT_NE(result.checks[0].why.find("pour on this layer"), std::string::npos) << result.checks[0].why;
    // 0.2 mm: 58.243 °C by the fit (worked above), under 3 × 20 °C: the words of the fit, not "far outside".
    EXPECT_NEAR(result.checks[0].riseAtNarrowestC.value_or(-1.0), 58.243, 0.001);
    EXPECT_FALSE(result.checks[0].isRiseFarOutsideFit);
    EXPECT_EQ(result.checks[0].why.find("far outside"), std::string::npos) << result.checks[0].why;
}

// The first case with the fills stale: the pour is not used, so B's samples past x 41.5 are covered by
// nothing: B too thin (3 mm), A still covered by its pad (pads are not stale); the words say why.
TEST(TooThinTest, StaleFillsAreNotUsedForTheCover)
{
    CopperMaker maker;
    const model::Copper copper = maker.Track("NECK2", k_front, 0.2, 39.5, 46, 40.5, 46)
                                     .Track("NECK2", k_front, 0.2, 40.5, 46, 43.5, 46)
                                     .PourRect("NECK2", k_front, 41, 45, 44, 47)
                                     .Stale()
                                     .Build();
    const analysis::TooThinResult result = Check(copper, {Given("NECK2")});
    ASSERT_EQ(result.checks.size(), 1U);
    EXPECT_FALSE(result.areFillsUsedForCover);
    EXPECT_EQ(result.checks[0].verdict, analysis::WidthVerdict::k_TooThin);
    EXPECT_EQ(result.checks[0].thinLengthNm, MmLength(3));
    EXPECT_EQ(result.checks[0].coveredThinPieces, 1U);
    EXPECT_NE(result.checks[0].why.find("the fills are stale"), std::string::npos) << result.checks[0].why;
}

// The review's item 4: on a 70 um board with INNER (In1.Cu only) given first and PWR (F.Cu) second, both
// fits' warnings are kept: the outer fit's 1 oz note and the inner fit's note, the outer's first.
TEST(TooThinTest, BothFitsWarningsAreKept)
{
    CopperMaker maker(FourLayers(70.0));
    const model::Copper copper =
        maker.Track("INNER", k_in1, 0.2, 15, 30, 25, 30).Track("PWR", k_front, 0.25, 15, 15, 25, 15).Build();
    const analysis::TooThinResult result = Check(copper, {Given("INNER"), Given("PWR")});
    const auto has = [&](const std::string& words) {
        return std::ranges::any_of(result.warnings, [&](const std::string& warning) {
            return warning.find(words) != std::string::npos;
        });
    };
    EXPECT_TRUE(has("no separate 1 Oz. external data"));
    EXPECT_TRUE(has("Fitting the Internal IPC data"));
    const auto outer = std::ranges::find_if(
        result.warnings, [](const std::string& w) { return w.find("1 Oz") != std::string::npos; });
    const auto inner = std::ranges::find_if(result.warnings, [](const std::string& w) {
        return w.find("Fitting the Internal") != std::string::npos;
    });
    EXPECT_LT(outer, inner);
}

// The review's item 5: a track of no length (start = end) is never the narrowest: PWR has a 0.1 mm track of
// no length and a 1 mm track 10 mm long: wide enough at 2 A, one track of no length said.
TEST(TooThinTest, ATrackOfNoLengthIsNeverTheNarrowest)
{
    CopperMaker maker;
    const model::Copper copper =
        maker.Track("PWR", k_front, 0.1, 15, 15, 15, 15).Track("PWR", k_front, 1.0, 15, 15, 25, 15).Build();
    const analysis::TooThinResult result = Check(copper, {Given("PWR")});
    ASSERT_EQ(result.checks.size(), 1U);
    EXPECT_EQ(result.checks[0].verdict, analysis::WidthVerdict::k_WideEnough);
    EXPECT_EQ(result.checks[0].narrowest.width, MmLength(1.0));
    EXPECT_EQ(result.checks[0].zeroLengthPieces, 1U);
    EXPECT_NE(result.checks[0].why.find("1 tracks of no length left out"), std::string::npos)
        << result.checks[0].why;
}

// The samples: a 1 mm segment gives both ends and every 0.1 mm: 11 points, the 6th its middle.
TEST(TooThinTest, CoverSamplesEveryTenthOfAMillimetre)
{
    const std::vector<model::Point> samples = analysis::CoverSamples(Mm(0, 0), Mm(0.5, 0), Mm(1, 0));
    ASSERT_EQ(samples.size(), 11U);
    EXPECT_EQ(samples.front(), Mm(0, 0));
    EXPECT_EQ(samples[1], Mm(0.1, 0));
    EXPECT_EQ(samples[5], Mm(0.5, 0));
    EXPECT_EQ(samples.back(), Mm(1, 0));
}

} // namespace
