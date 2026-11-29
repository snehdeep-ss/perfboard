// analysis ReturnPath (M5-T16), on a hand-made model of tests/boards/return-path (its README has every case
// and its expected finding): a slot crossed across (its length is the slot's width), a split between two
// plane nets, a layer change with no return via within 200 mils, and the controls that must stay quiet (a
// small cut-out, solid plane, a via's own clearance hole, a return via 2 mm away, a capacitor between two
// plane nets 3 mm away, a layer change with a plane between). Fills are written as KiCad stores them
// (fractured: a hole is a slit pair in one outline), and once as hole rings, which must give the same answer.

#include "perfboard/analysis/ReturnPath.hpp"

#include "perfboard/analysis/NetRoles.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/CopperBuilder.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace perfboard;
using Ring = std::vector<model::Point>;

constexpr std::int32_t k_front = 0;
constexpr std::int32_t k_back = 2;
constexpr std::int32_t k_in1 = 4;
constexpr std::int32_t k_in2 = 6;

model::Point Mm(const double x, const double y)
{
    return {core::Nm(std::llround(x * 1e6)), core::Nm(std::llround(y * 1e6))};
}

core::Nm MmLength(const double mm)
{
    return core::Nm(std::llround(mm * 1e6));
}

Ring Rect(const double x0, const double y0, const double x1, const double y1)
{
    return {Mm(x0, y0), Mm(x1, y0), Mm(x1, y1), Mm(x0, y1)};
}

// A via's clearance hole in a plane: 8 points 0.6 mm round its centre.
Ring ViaHole(const double x, const double y)
{
    Ring ring;
    for (int k = 0; k < 8; ++k) {
        const double angle = k * std::numbers::pi / 4.0;
        ring.push_back(Mm(x + 0.6 * std::cos(angle), y - 0.6 * std::sin(angle)));
    }
    return ring;
}

// The nets, by index (a function's own static, so building it can't throw before main).
const std::vector<std::string>& Nets()
{
    static const std::vector<std::string> nets = {"GND",  "+3V3", "SIG1", "SIG2", "SIG3",   "SIG4",
                                                  "SIG5", "SIG6", "SIG7", "SIG8", "USB_D+", "Net-(J1-Pad1)"};
    return nets;
}

model::NetIndex Net(const std::string& name)
{
    return {static_cast<std::uint32_t>(std::ranges::find(Nets(), name) - Nets().begin())};
}

// What a variant of the planted board changes.
struct Variant
{
    bool isFractured = true; // In1's slot and square as KiCad stores them (else hole rings)
    std::optional<model::Point> returnVia = Mm(45, 57); // SIG6's GND via
    bool hasCapacitor = true;                           // C1 between GND and +3V3 next to SIG7's via
    bool hasPlanes = true;
};

// `groundPin`: a one-pad part on GND with a hole there (plated: a through-hole pin), if given. `capacitorAt`:
// where C1 stands (its GND pad 0.5 mm left of it, its +3V3 pad 0.5 mm right).
model::Board PlantedModel(const bool hasCapacitor = true,
                          const std::optional<model::Point> groundPin = std::nullopt,
                          const bool isGroundPinPlated = true, const model::Point capacitorAt = Mm(75, 58))
{
    model::BoardBuilder builder(Nets());
    if (groundPin) {
        model::PartInput part;
        part.id = "J1";
        part.refdes = "J1";
        part.value = "GND";
        part.pose = {*groundPin, 0.0, 1.0, 1.0};
        part.courtyard = model::Box{Mm(-1, -1), Mm(1, 1)};
        const model::PartIndex j1 = builder.AddPart(part);
        model::PadInput pin{j1, Mm(0, 0), Net("GND"), std::nullopt};
        pin.number = "1";
        pin.libHole = model::Box{Mm(-0.85, -0.85), Mm(0.85, 0.85)};
        pin.isPlatedHole = isGroundPinPlated;
        static_cast<void>(builder.AddPad(pin));
    }
    if (hasCapacitor) {
        model::PartInput part;
        part.id = "C1";
        part.refdes = "C1";
        part.value = "100nF";
        part.pose = {capacitorAt, 0.0, 1.0, 1.0};
        part.courtyard = model::Box{Mm(-1, -0.5), Mm(1, 0.5)};
        const model::PartIndex c1 = builder.AddPart(part);
        model::PadInput gnd{c1, Mm(-0.5, 0), Net("GND"), std::nullopt};
        gnd.number = "1";
        model::PadInput power{c1, Mm(0.5, 0), Net("+3V3"), std::nullopt};
        power.number = "2";
        static_cast<void>(builder.AddPad(gnd));
        static_cast<void>(builder.AddPad(power));
    }
    builder.SetOutlineBox(model::Box{Mm(10, 10), Mm(110, 70)});
    const std::vector<model::NetIndex> zoneNets{Net("GND"), Net("+3V3"), Net("Net-(J1-Pad1)")};
    builder.MarkNetsWithZones(zoneNets);
    return builder.Build();
}

model::Stackup FourLayers()
{
    const auto layer = [](const std::int32_t number, const char* name, const double below) {
        return model::StackLayer{number, name, MmLength(0.035), MmLength(below)};
    };
    return {{layer(k_front, "F.Cu", 0.2), layer(k_in1, "In1.Cu", 1.065), layer(k_in2, "In2.Cu", 0.2),
             layer(k_back, "B.Cu", 0.0)},
            false,
            ""};
}

class CopperMaker
{
public:
    CopperMaker() : m_builder(Nets().size()) { m_builder.SetStackup(FourLayers()); }

    void Track(const std::string& net, const std::int32_t layer, const double x0, const double y0,
               const double x1, const double y1)
    {
        m_builder.AddSegment({Mm(x0, y0), Mm(x1, y1), MmLength(0.2), layer, Net(net)});
    }
    void Via(const std::string& net, const double x, const double y)
    {
        m_builder.AddVia(
            {Mm(x, y), MmLength(0.6), MmLength(0.3), k_front, k_back, model::ViaKind::k_Through, Net(net)});
    }
    // One zone on `net` with one fill on `layer`: each polygon its outline, then its holes.
    void Fill(const std::string& net, const std::int32_t layer, std::vector<std::vector<Ring>> polygons)
    {
        model::ZoneInput zone;
        zone.zone.id = std::format("zone-{}", m_zones++);
        zone.zone.net = Net(net);
        zone.fills.push_back({layer, std::move(polygons)});
        m_builder.AddZone(std::move(zone));
    }
    [[nodiscard]] model::Copper Build() { return m_builder.Build(); }

private:
    model::CopperBuilder m_builder;
    int m_zones = 0;
};

// In1's GND plane over the board with the slot (x 29.75 to 30.25, y 24 to 36) and the 1 mm square (x 49.5 to
// 50.5, y 29.5 to 30.5) cut out, fractured as KiCad's filler leaves it: the square joined to the right edge
// by a slit at y 29.5, the slot to the left edge at y 24.
Ring FracturedIn1()
{
    return {Mm(10, 10),     Mm(110, 10),    Mm(110, 29.5), Mm(50.5, 29.5), Mm(49.5, 29.5), Mm(49.5, 30.5),
            Mm(50.5, 30.5), Mm(50.5, 29.5), Mm(110, 29.5), Mm(110, 70),    Mm(10, 70),     Mm(10, 24),
            Mm(29.75, 24),  Mm(29.75, 36),  Mm(30.25, 36), Mm(30.25, 24),  Mm(29.75, 24),  Mm(10, 24)};
}

model::Copper PlantedCopper(const Variant& variant, CopperMaker maker = CopperMaker())
{
    const std::vector<std::pair<double, double>> signalVias{{25, 55}, {45, 55}, {75, 55}};
    if (variant.hasPlanes) {
        std::vector<Ring> in1 = variant.isFractured
                                    ? std::vector<Ring>{FracturedIn1()}
                                    : std::vector<Ring>{Rect(10, 10, 110, 70), Rect(29.75, 24, 30.25, 36),
                                                        Rect(49.5, 29.5, 50.5, 30.5)};
        std::vector<Ring> in2Left{Rect(10, 10, 59.5, 70)};
        std::vector<Ring> in2Right{Rect(60, 10, 110, 70)};
        for (const auto& [x, y] : signalVias) {
            in1.push_back(ViaHole(x, y));
            (x < 60 ? in2Left : in2Right).push_back(ViaHole(x, y));
        }
        maker.Fill("GND", k_in1, {in1});
        maker.Fill("GND", k_in2, {in2Left});
        maker.Fill("+3V3", k_in2, {in2Right});
    }
    maker.Track("SIG1", k_front, 25, 30, 35, 30); // across the slot: planted
    maker.Track("SIG2", k_front, 45, 30, 55, 30); // across the 1 mm square: quiet
    maker.Track("SIG3", k_back, 55, 50, 65, 50);  // across In2's split: planted
    maker.Track("SIG4", k_front, 70, 20, 90, 20); // over solid plane: quiet
    const std::vector<std::string> changing{"SIG5", "SIG6", "SIG7"};
    for (std::size_t k = 0; k < changing.size(); ++k) {
        const auto [x, y] = signalVias[k];
        maker.Track(changing[k], k_front, x - 5, y, x, y);
        maker.Via(changing[k], x, y);
        maker.Track(changing[k], k_back, x, y, x + 5, y);
    }
    if (variant.returnVia) {
        maker.Via("GND", static_cast<double>(variant.returnVia->x.GetValue()) / 1e6,
                  static_cast<double>(variant.returnVia->y.GetValue()) / 1e6);
    }
    return maker.Build();
}

analysis::ReturnPathResult Check(const model::Board& board, const model::Copper& copper)
{
    return analysis::FindReturnPathProblems(board, copper, analysis::FindNetRoles(board));
}

analysis::ReturnPathResult CheckPlanted(const Variant& variant = Variant())
{
    const model::Board board = PlantedModel(variant.hasCapacitor);
    return Check(board, PlantedCopper(variant));
}

std::vector<std::string> GapNets(const analysis::ReturnPathResult& result)
{
    std::vector<std::string> nets;
    nets.reserve(result.gaps.size());
    for (const analysis::GapCrossing& gap : result.gaps) {
        nets.push_back(Nets()[gap.net.value]);
    }
    return nets;
}

TEST(ReturnPathTest, PlantedBoardGivesExactlyThePlantedFindings)
{
    const analysis::ReturnPathResult result = CheckPlanted();
    ASSERT_EQ(result.gaps.size(), 2U);
    // Worst first: the split has no way round in the plane, the slot's is 6 mm.
    EXPECT_EQ(result.gaps[0].kind, analysis::GapKind::k_Split);
    EXPECT_EQ(Nets()[result.gaps[0].net.value], "SIG3");
    EXPECT_EQ(result.gaps[1].kind, analysis::GapKind::k_Void);
    EXPECT_EQ(Nets()[result.gaps[1].net.value], "SIG1");
    ASSERT_EQ(result.layerChanges.size(), 1U);
    const analysis::LayerChange& change = result.layerChanges[0];
    EXPECT_EQ(Nets()[change.net.value], "SIG5");
    EXPECT_EQ(change.at, Mm(25, 55));
    EXPECT_EQ(change.fromLayer, k_front);
    EXPECT_EQ(change.toLayer, k_back);
    EXPECT_EQ(change.fromReference, k_in1);
    EXPECT_EQ(change.toReference, k_in2);
    EXPECT_EQ(change.fromPlaneNet, Net("GND"));
    EXPECT_EQ(change.toPlaneNet, Net("GND"));
    // The nearest GND via joining In1 and In2 is SIG6's, at (45, 57): √(20² + 2²) mm.
    EXPECT_EQ(change.nearestReturnNm, MmLength(std::sqrt(404.0)));
    EXPECT_EQ(result.signalViasChanging, 3U);
    EXPECT_EQ(result.viasWithNoPlaneNear, 0U);
    EXPECT_EQ(result.piecesWithNoPlane, 0U);
    EXPECT_TRUE(result.hasTracks);
    EXPECT_FALSE(result.isStackupAssumed);
}

TEST(ReturnPathTest, SlotCrossingLengthIsTheSlotWidth)
{
    const analysis::ReturnPathResult result = CheckPlanted();
    ASSERT_EQ(result.gaps.size(), 2U);
    const analysis::GapCrossing& slot = result.gaps[1];
    EXPECT_EQ(slot.lengthNm, MmLength(0.5)); // the slot's width, exact to the nm
    EXPECT_EQ(slot.start, Mm(29.75, 30));
    EXPECT_EQ(slot.end, Mm(30.25, 30));
    EXPECT_EQ(slot.middle, Mm(30, 30));
    EXPECT_EQ(slot.layer, k_front);
    EXPECT_EQ(slot.referenceLayers, std::vector<std::int32_t>{k_in1});
    // h: F.Cu's copper whole, the prepreg, half of In1's copper: 0.035 + 0.2 + 0.0175 mm; the band 6.3138 h.
    EXPECT_EQ(slot.heightNm, MmLength(0.2525));
    EXPECT_EQ(slot.bandNm, core::Nm(std::llround(analysis::k_band90PerHeight * 252'500.0)));
    EXPECT_EQ(slot.reachLeftNm, MmLength(6));
    EXPECT_EQ(slot.reachRightNm, MmLength(6));
    EXPECT_EQ(slot.wayRoundNm, MmLength(6));
    EXPECT_EQ(slot.planeNets, (std::vector<model::NetIndex>{Net("GND"), Net("GND")}));
    // In2's GND lies under the slot: named as the far plane (F.Cu's copper, the prepreg, In1 whole, the core,
    // half of In2's copper: 0.035 + 0.2 + 0.035 + 1.065 + 0.0175 mm), not judged.
    EXPECT_EQ(slot.farPlane, (analysis::FarPlane{k_in2, Net("GND"), MmLength(1.3525)}));
}

TEST(ReturnPathTest, SmallCutOutAndViaHoleAreQuiet)
{
    // SIG2 crosses the 1 mm square (1 mm along, 0.5 mm round: inside the band), the tracks into each via
    // cross the via's own hole, SIG4 runs over solid plane: none of them is in the planted findings.
    const std::vector<std::string> nets = GapNets(CheckPlanted());
    EXPECT_EQ(nets, (std::vector<std::string>{"SIG3", "SIG1"}));
}

TEST(ReturnPathTest, SplitBetweenTwoNetsIsReported)
{
    const analysis::GapCrossing split = CheckPlanted().gaps[0];
    EXPECT_EQ(split.kind, analysis::GapKind::k_Split);
    EXPECT_EQ(split.layer, k_back);
    EXPECT_EQ(split.referenceLayers, std::vector<std::int32_t>{k_in2});
    EXPECT_EQ(split.lengthNm, MmLength(0.5));
    EXPECT_EQ(split.planeNets, (std::vector<model::NetIndex>{Net("GND"), Net("+3V3")}));
    EXPECT_FALSE(split.wayRoundNm.has_value());
}

TEST(ReturnPathTest, OffPlaneByTheBand)
{
    // In1's plane only left of x 50; the band is 1.594 mm. A track beside its edge 1 mm away is quiet, 3 mm
    // away reported; a track that leaves the plane and ends 1 mm past its edge is quiet, 2.5 mm past
    // reported, 20 mm past too (the farthest first).
    model::CopperBuilder builder(Nets().size());
    builder.SetStackup(FourLayers());
    model::ZoneInput zone;
    zone.zone.id = "plane";
    zone.zone.net = Net("GND");
    zone.fills.push_back({k_in1, {{Rect(10, 10, 50, 70)}}});
    builder.AddZone(std::move(zone));
    builder.AddSegment({Mm(51, 20), Mm(51, 60), MmLength(0.2), k_front, Net("SIG1")});
    builder.AddSegment({Mm(53, 20), Mm(53, 60), MmLength(0.2), k_front, Net("SIG2")});
    builder.AddSegment({Mm(40, 65), Mm(70, 65), MmLength(0.2), k_front, Net("SIG3")});
    builder.AddSegment({Mm(45, 15), Mm(51, 15), MmLength(0.2), k_front, Net("SIG4")});
    builder.AddSegment({Mm(45, 12), Mm(52.5, 12), MmLength(0.2), k_front, Net("SIG5")});
    const analysis::ReturnPathResult result = Check(PlantedModel(), builder.Build());
    ASSERT_EQ(result.gaps.size(), 3U);
    EXPECT_EQ(Nets()[result.gaps[0].net.value], "SIG3");
    EXPECT_EQ(result.gaps[0].kind, analysis::GapKind::k_OffPlane);
    EXPECT_EQ(result.gaps[0].lengthNm, MmLength(20));
    EXPECT_EQ(result.gaps[0].wayRoundNm, MmLength(20));
    EXPECT_EQ(Nets()[result.gaps[1].net.value], "SIG2");
    EXPECT_EQ(result.gaps[1].kind, analysis::GapKind::k_OffPlane);
    EXPECT_EQ(result.gaps[1].wayRoundNm, MmLength(3));
    EXPECT_EQ(result.gaps[1].lengthNm, MmLength(40));
    EXPECT_EQ(Nets()[result.gaps[2].net.value], "SIG5");
    EXPECT_EQ(result.gaps[2].wayRoundNm, MmLength(2.5));
}

TEST(ReturnPathTest, EndsOverTwoLayersAreNotASplit)
{
    // SIG8 on In2.Cu has B.Cu and In1.Cu next to it. B.Cu's GND fill ends at x 40, In1.Cu's +3V3 fill starts
    // at x 42: the 2 mm between has no plane on either layer. Its ends lie over two nets of two layers, so it
    // is no split (that is two nets of one plane); with no plane either way along the edge it is off-plane.
    CopperMaker maker;
    maker.Fill("GND", k_back, {{Rect(10, 10, 40, 70)}});
    maker.Fill("+3V3", k_in1, {{Rect(42, 10, 110, 70)}});
    maker.Track("SIG8", k_in2, 30, 40, 50, 40);
    const analysis::ReturnPathResult result = Check(PlantedModel(), maker.Build());
    ASSERT_EQ(result.gaps.size(), 1U);
    EXPECT_EQ(result.gaps[0].kind, analysis::GapKind::k_OffPlane);
    EXPECT_EQ(result.gaps[0].lengthNm, MmLength(2));
    EXPECT_EQ(result.gaps[0].planeNets, (std::vector<model::NetIndex>{Net("GND"), Net("+3V3")}));
    EXPECT_EQ(result.gaps[0].referenceLayers, (std::vector<std::int32_t>{k_back, k_in1}));
}

TEST(ReturnPathTest, AFarPlaneUnderTheWholeStretchIsNamed)
{
    // The review's board: In1 holds only a small +3V3 island (x 80 to 90), In2 is solid GND. An F.Cu track
    // away from the island has no plane next to it (off-plane, still reported) but In2's GND under it all:
    // named. A track where In2 has a hole under part of it gets no far plane.
    CopperMaker maker;
    maker.Fill("+3V3", k_in1, {{Rect(80, 10, 90, 70)}});
    // SIG3 ends at its own via, whose clearance hole (0.6 mm round it) In2 has cut: still under In2 (the
    // via's radius 0.3 mm plus the 0.5 mm allowance covers the hole).
    maker.Fill("GND", k_in2, {{Rect(10, 10, 110, 70), Rect(30, 45, 35, 55), ViaHole(20, 30)}});
    maker.Track("SIG1", k_front, 20, 20, 40, 20);
    maker.Track("SIG2", k_front, 20, 50, 40, 50);
    maker.Track("SIG3", k_front, 20, 30, 20.3, 30.3); // its first piece lies wholly in the via's hole
    maker.Track("SIG3", k_front, 20.3, 30.3, 40, 30);
    maker.Via("SIG3", 20, 30);
    const analysis::ReturnPathResult result = Check(PlantedModel(), maker.Build());
    ASSERT_EQ(result.gaps.size(), 3U);
    const auto sig3 = std::ranges::find(result.gaps, Net("SIG3"), &analysis::GapCrossing::net);
    ASSERT_NE(sig3, result.gaps.end());
    EXPECT_EQ(sig3->farPlane, (analysis::FarPlane{k_in2, Net("GND"), MmLength(1.3525)}));
    const auto sig1 = std::ranges::find(result.gaps, Net("SIG1"), &analysis::GapCrossing::net);
    const auto sig2 = std::ranges::find(result.gaps, Net("SIG2"), &analysis::GapCrossing::net);
    ASSERT_NE(sig1, result.gaps.end());
    ASSERT_NE(sig2, result.gaps.end());
    EXPECT_EQ(sig1->kind, analysis::GapKind::k_OffPlane);
    EXPECT_EQ(sig1->farPlane, (analysis::FarPlane{k_in2, Net("GND"), MmLength(1.3525)}));
    EXPECT_NE(sig1->reason.find("In2.Cu (GND) lies under this stretch"), std::string::npos);
    EXPECT_EQ(sig2->kind, analysis::GapKind::k_OffPlane);
    EXPECT_FALSE(sig2->farPlane.has_value());
}

TEST(ReturnPathTest, AHoleAsWideAsItIsLongIsQuiet)
{
    // A 4 x 4 mm hole crossed through its middle: the way round (2 mm) is beyond the band (1.594 mm) but not
    // longer than the crossing (4 mm), so it is not a slot crossed across: quiet, by the rule.
    CopperMaker maker;
    maker.Fill("GND", k_in1, {{Rect(60, 40, 100, 70), Rect(78, 53, 82, 57)}});
    maker.Track("SIG8", k_front, 75, 55, 85, 55);
    const analysis::ReturnPathResult result = Check(PlantedModel(), maker.Build());
    EXPECT_TRUE(result.gaps.empty());
    EXPECT_EQ(result.signalPieces, 1U);
}

TEST(ReturnPathTest, ABendInsideTheSlotIsOneCrossing)
{
    // SIG8 crosses the slot with a bend at (30, 34) inside it: the two pieces' parts join into one crossing.
    CopperMaker maker;
    maker.Track("SIG8", k_front, 25, 33, 30, 34);
    maker.Track("SIG8", k_front, 30, 34, 35, 33);
    const analysis::ReturnPathResult result =
        Check(PlantedModel(), PlantedCopper(Variant(), std::move(maker)));
    ASSERT_EQ(result.gaps.size(), 3U);
    const auto sig8 = std::ranges::find(result.gaps, Net("SIG8"), &analysis::GapCrossing::net);
    ASSERT_NE(sig8, result.gaps.end());
    EXPECT_EQ(sig8->kind, analysis::GapKind::k_Void);
    // Each piece runs 0.25 mm in x inside the slot at a slope of 1 in 5: 2 × 0.25 × √26 / 5 mm.
    EXPECT_NEAR(static_cast<double>(sig8->lengthNm.GetValue()), 2 * 0.25e6 * std::sqrt(26.0) / 5.0, 1.0);
    EXPECT_EQ(sig8->planeNets, (std::vector<model::NetIndex>{Net("GND"), Net("GND")}));
    // The reach runs along the slot (the plane's edge where the track leaves it), from the middle of the
    // first piece's part, (29.875, 33.975): 2.025 mm down to the slot's end at y 36, 9.975 mm up to y 24.
    ASSERT_TRUE(sig8->reachLeftNm && sig8->reachRightNm);
    const core::Nm left = sig8->reachLeftNm.value_or(core::Nm(0));
    const core::Nm right = sig8->reachRightNm.value_or(core::Nm(0));
    const auto nearNm = static_cast<double>(std::min(left, right).GetValue());
    const auto farNm = static_cast<double>(std::max(left, right).GetValue());
    EXPECT_NEAR(nearNm, 2.025e6, 2.0);
    EXPECT_NEAR(farNm, 9.975e6, 2.0);
}

TEST(ReturnPathTest, FracturedFillReadsAsAHole)
{
    Variant rings;
    rings.isFractured = false;
    EXPECT_EQ(CheckPlanted(rings), CheckPlanted());
}

TEST(ReturnPathTest, LayerChangeNeedsAReturnViaWithin508)
{
    // SIG6's GND via moved from 2 mm to 5.08 mm (still enough), then to 5.09 mm (a finding).
    Variant atReach;
    atReach.returnVia = Mm(45, 55 + 5.08);
    EXPECT_EQ(CheckPlanted(atReach).layerChanges.size(), 1U);
    Variant beyond;
    beyond.returnVia = Mm(45, 55 + 5.09);
    const analysis::ReturnPathResult result = CheckPlanted(beyond);
    ASSERT_EQ(result.layerChanges.size(), 2U);
    EXPECT_EQ(Nets()[result.layerChanges[1].net.value], "SIG6"); // the nearer of the two misses comes second
    EXPECT_EQ(result.layerChanges[1].nearestReturnNm, MmLength(5.09));
    Variant none;
    none.returnVia = std::nullopt;
    const analysis::ReturnPathResult noVia = CheckPlanted(none);
    ASSERT_EQ(noVia.layerChanges.size(), 2U);
    EXPECT_FALSE(noVia.layerChanges[0].nearestReturnNm.has_value()); // none on the board: worst
}

TEST(ReturnPathTest, APlatedGroundPinIsAReturn)
{
    // A through-hole GND pin 3 mm from SIG5's via joins In1's and In2's GND as a via would: SIG5's finding
    // goes. 8 mm away it is too far; the same pad with a bare hole (not plated) is no return.
    const model::Copper copper = PlantedCopper(Variant());
    EXPECT_TRUE(Check(PlantedModel(true, Mm(25, 58)), copper).layerChanges.empty());
    EXPECT_EQ(Check(PlantedModel(true, Mm(25, 63)), copper).layerChanges.size(), 1U);        // 8 mm: too far
    EXPECT_EQ(Check(PlantedModel(true, Mm(25, 58), false), copper).layerChanges.size(), 1U); // a bare hole
}

TEST(ReturnPathTest, CapacitorClosesAChangeBetweenTwoNets)
{
    Variant noCapacitor;
    noCapacitor.hasCapacitor = false;
    const analysis::ReturnPathResult result = CheckPlanted(noCapacitor);
    ASSERT_EQ(result.layerChanges.size(), 2U);
    const auto sig7 = std::ranges::find(result.layerChanges, Net("SIG7"), &analysis::LayerChange::net);
    ASSERT_NE(sig7, result.layerChanges.end());
    EXPECT_EQ(sig7->fromPlaneNet, Net("GND"));
    EXPECT_EQ(sig7->toPlaneNet, Net("+3V3"));
    EXPECT_FALSE(sig7->nearestReturnNm.has_value()); // a GND via doesn't join GND to +3V3
}

TEST(ReturnPathTest, CapacitorWithin508)
{
    // C1 moved so that its GND pad, its nearer pad, is 5.08 mm below SIG7's via at (75, 55): still a return;
    // 5.09 mm: SIG7 is a finding too, with that distance.
    const model::Copper copper = PlantedCopper(Variant());
    EXPECT_EQ(Check(PlantedModel(true, std::nullopt, true, Mm(75.5, 55 + 5.08)), copper).layerChanges.size(),
              1U);
    const analysis::ReturnPathResult beyond =
        Check(PlantedModel(true, std::nullopt, true, Mm(75.5, 55 + 5.09)), copper);
    ASSERT_EQ(beyond.layerChanges.size(), 2U);
    EXPECT_EQ(Nets()[beyond.layerChanges[1].net.value], "SIG7");
    EXPECT_EQ(beyond.layerChanges[1].nearestReturnNm, MmLength(5.09));
}

TEST(ReturnPathTest, UnfilledPlaneZonesAreCounted)
{
    // A GND zone with no fill (never filled) is counted: under it no plane can be seen. A filled one and a
    // signal net's empty zone are not.
    model::CopperBuilder builder(Nets().size());
    builder.SetStackup(FourLayers());
    model::ZoneInput unfilled;
    unfilled.zone.id = "never-filled";
    unfilled.zone.net = Net("GND");
    builder.AddZone(std::move(unfilled));
    model::ZoneInput filled;
    filled.zone.id = "filled";
    filled.zone.net = Net("GND");
    filled.fills.push_back({k_in1, {{Rect(10, 10, 50, 70)}}});
    builder.AddZone(std::move(filled));
    model::ZoneInput signal;
    signal.zone.id = "signal";
    signal.zone.net = Net("SIG1");
    builder.AddZone(std::move(signal));
    EXPECT_EQ(Check(PlantedModel(), builder.Build()).planeZonesUnfilled, 1U);
    EXPECT_EQ(CheckPlanted().planeZonesUnfilled, 0U);
}

TEST(ReturnPathTest, SharedReferenceNeedsNoReturn)
{
    // SIG8 from F.Cu down to In2.Cu: both have In1's plane next to them, so the return passes round the via's
    // own hole in In1 (B.Cu holds no plane, so In2's only reference is In1). No finding.
    CopperMaker maker;
    maker.Track("SIG8", k_front, 15, 40, 20, 40);
    maker.Via("SIG8", 20, 40);
    maker.Track("SIG8", k_in2, 20, 40, 25, 40);
    const analysis::ReturnPathResult result =
        Check(PlantedModel(), PlantedCopper(Variant(), std::move(maker)));
    EXPECT_EQ(result.layerChanges.size(), 1U); // SIG5's only
    EXPECT_EQ(result.signalViasChanging, 4U);
    EXPECT_EQ(GapNets(result), (std::vector<std::string>{"SIG3", "SIG1"}));
}

TEST(ReturnPathTest, NoPlaneAndUnknownNetsAreNotChecked)
{
    Variant noPlanes;
    noPlanes.hasPlanes = false;
    const analysis::ReturnPathResult bare = CheckPlanted(noPlanes);
    EXPECT_TRUE(bare.gaps.empty());
    EXPECT_TRUE(bare.layerChanges.empty());
    EXPECT_EQ(bare.signalPieces, 0U);
    EXPECT_EQ(bare.piecesWithNoPlane, 10U);
    EXPECT_EQ(bare.signalViasChanging, 3U);
    EXPECT_EQ(bare.viasWithNoPlaneNear, 3U);

    CopperMaker maker;
    maker.Track("Net-(J1-Pad1)", k_front, 25, 30, 35, 30); // across the slot, but its role is unknown
    const analysis::ReturnPathResult result =
        Check(PlantedModel(), PlantedCopper(Variant(), std::move(maker)));
    EXPECT_EQ(result.unknownNets, std::vector<std::string>{"Net-(J1-Pad1)"});
    EXPECT_EQ(GapNets(result), (std::vector<std::string>{"SIG3", "SIG1"}));

    const analysis::ReturnPathResult empty = Check(PlantedModel(), CopperMaker().Build());
    EXPECT_FALSE(empty.hasTracks);
}

TEST(ReturnPathTest, LikelyFastByName)
{
    const model::Board board = PlantedModel();
    EXPECT_TRUE(analysis::LikelyFastReason(board, Net("USB_D+")).has_value());
    EXPECT_FALSE(analysis::LikelyFastReason(board, Net("SIG1")).has_value());
    EXPECT_FALSE(analysis::LikelyFastReason(board, Net("GND")).has_value());
}

TEST(ReturnPathTest, WorstFirstAndDeterministic)
{
    const analysis::ReturnPathResult first = CheckPlanted();
    EXPECT_EQ(first, CheckPlanted());
    for (std::size_t k = 0; k + 1 < first.gaps.size(); ++k) {
        const std::optional<core::Nm> a = first.gaps[k].wayRoundNm;
        const std::optional<core::Nm> b = first.gaps[k + 1].wayRoundNm;
        EXPECT_TRUE(!a || (b && *a >= *b));
    }
    EXPECT_FALSE(first.gaps[0].reason.empty());
    EXPECT_FALSE(first.layerChanges[0].reason.empty());
}

} // namespace
