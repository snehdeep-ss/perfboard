// schematic readability score (M8b2-T3, T2.6's tests): known answers on hand-made sheets, every number worked
// out by hand in the comment beside it, and the faults T2.6 names, each caught by its own test.

#include "perfboard/schematic/Readability.hpp"

#include "SchematicTestSupport.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/ReadabilityReport.hpp"
#include "perfboard/schematic/ReadabilityWires.hpp"

#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::P;
using test_support::Resistor;

constexpr std::int64_t k_mmNm = 1'000'000;

PointNm Mm(const std::int64_t xMm, const std::int64_t yMm)
{
    return {xMm * k_mmNm, yMm * k_mmNm};
}

ScoredBoxNm BoxMm(const std::int64_t x0, const std::int64_t y0, const std::int64_t x1, const std::int64_t y1)
{
    return {Mm(x0, y0), Mm(x1, y1)};
}

// R1 and R2, net A = R1.2 R2.1 (their other pins on no net). R1.2 at (10, 0) mm, R2.1 at (30, 0) mm.
Design TwoResistors()
{
    return Design{{Resistor("R1"), Resistor("R2")}, {{"A", {P("R1", "2"), P("R2", "1")}}}, {}, {}};
}

ScoredSheet TwoPinsSheet()
{
    ScoredSheet sheet;
    sheet.name = "s";
    sheet.parts = {{"R1", {BoxMm(5, 0, 10, 0)}}, {"R2", {BoxMm(30, 0, 35, 0)}}};
    sheet.pins = {{P("R1", "1"), "", Mm(5, 0)},
                  {P("R1", "2"), "A", Mm(10, 0)},
                  {P("R2", "1"), "A", Mm(30, 0)},
                  {P("R2", "2"), "", Mm(35, 0)}};
    return sheet;
}

ReadabilityCounts Count(const ScoredSheet& sheet, const Design& design, const SignalNetRule& rule = {})
{
    return CountReadability(sheet, design, rule, nullptr).counts;
}

TEST(ReadabilityTest, OneStraightWireIsADetourOfExactlyOne)
{
    ScoredSheet sheet = TwoPinsSheet();
    sheet.wires = {{Mm(10, 0), Mm(30, 0)}};
    const ReadabilityCounts counts = Count(sheet, TwoResistors());
    EXPECT_EQ(counts.labels, 0);     // R1 = 0 / 1: no label
    EXPECT_EQ(counts.signalNets, 1); // A: 2 pins in the design
    EXPECT_EQ(counts.crossings, 0);
    EXPECT_EQ(counts.pieceWire, 200'000);     // 20 mm in 100 nm
    EXPECT_EQ(counts.halfPerimeter, 200'000); // the box of (10, 0) and (30, 0): 20 + 0 mm, so R3 = 1.0
    EXPECT_EQ(counts.signalPins, 2);          // R5 = 2 of 2
    EXPECT_EQ(counts.wiredSignalPins, 2);

    sheet.labels = {{ScoredLabelKind::k_Local, "A", Mm(20, 0)}};
    EXPECT_EQ(Count(sheet, TwoResistors()).labels, 1); // R1 = 1 / 1 with the name shown
}

TEST(ReadabilityTest, OneBendMoreThanNeededIsTheExactRatio)
{
    // Up 5, across 20, down 5: 30 mm of wire over a box of 20 mm, R3 = 300,000 / 200,000 = 1.5; two bends.
    ScoredSheet sheet = TwoPinsSheet();
    sheet.wires = {{Mm(10, 0), Mm(10, 5)}, {Mm(10, 5), Mm(30, 5)}, {Mm(30, 5), Mm(30, 0)}};
    const ReadabilityResult result = CountReadability(sheet, TwoResistors(), {}, nullptr);
    EXPECT_EQ(result.counts.pieceWire, 300'000);
    EXPECT_EQ(result.counts.halfPerimeter, 200'000);
    EXPECT_EQ(result.shown.bends, 2);
    EXPECT_EQ(ScoreValue(result.counts, 2), 1.5);
}

TEST(ReadabilityTest, TwoLabelsAndNoWireLeaveRThreeWithNoValueAndItMisses)
{
    // Each pin has a 2.54 mm stub with a label on its end: two pieces of one pin each, so no wired piece.
    ScoredSheet sheet = TwoPinsSheet();
    sheet.wires = {{Mm(10, 0), Mm(10, 3)}, {Mm(30, 0), Mm(30, 3)}};
    sheet.labels = {{ScoredLabelKind::k_Global, "A", Mm(10, 3)}, {ScoredLabelKind::k_Global, "A", Mm(30, 3)}};
    const ReadabilityCounts counts = Count(sheet, TwoResistors());
    EXPECT_EQ(counts.halfPerimeter, 0);   // R3: no value
    EXPECT_EQ(counts.wiredSignalPins, 0); // R5 = 0 of 2: a label is not a wire
    EXPECT_EQ(counts.signalPins, 2);
    EXPECT_TRUE(counts.hasNetToWire);
    EXPECT_EQ(JudgeBar(counts, std::nullopt)[2], Verdict::k_Misses);
}

TEST(ReadabilityTest, ThreePinsTwoWiredOneLabelledIsTwoOfThree)
{
    // Net A = R1.2, R2.1, R3.1; R1.2 and R2.1 wired, R3.1 at (50, 0) on its own stub and label.
    const Design design{{Resistor("R1"), Resistor("R2"), Resistor("R3")},
                        {{"A", {P("R1", "2"), P("R2", "1"), P("R3", "1")}}},
                        {},
                        {}};
    ScoredSheet sheet = TwoPinsSheet();
    sheet.parts.push_back({"R3", {BoxMm(50, 0, 55, 0)}});
    sheet.pins.push_back({P("R3", "1"), "A", Mm(50, 0)});
    sheet.wires = {{Mm(10, 0), Mm(30, 0)}, {Mm(50, 0), Mm(50, 3)}};
    sheet.labels = {{ScoredLabelKind::k_Global, "A", Mm(50, 3)}, {ScoredLabelKind::k_Global, "A", Mm(20, 0)}};
    const ReadabilityCounts counts = Count(sheet, design);
    EXPECT_EQ(counts.signalPins, 3);
    EXPECT_EQ(counts.wiredSignalPins, 2);
}

// Two wires crossing at (20, 0): (10, 0)-(30, 0) and (20, -10)-(20, 10).
std::vector<ScoredWire> Cross()
{
    return {{Mm(10, 0), Mm(30, 0)}, {Mm(20, -10), Mm(20, 10)}};
}

TEST(ReadabilityTest, ACrossingWithAJunctionIsNotACrossing)
{
    EXPECT_EQ(CountCrossings(Cross(), {}).free, 1);
    const CrossingCount joined = CountCrossings(Cross(), {Mm(20, 0)});
    EXPECT_EQ(joined.free, 0);
    EXPECT_EQ(joined.withJunction, 1);
    EXPECT_EQ(CountCrossings(Cross(), {Mm(21, 0)}).free, 1); // a junction elsewhere changes nothing
}

TEST(ReadabilityTest, ADiagonalCrossingIsFoundExactly)
{
    // (0, 0)-(10, 10) and (0, 10)-(10, 0) cross at (5, 5).
    const std::vector<ScoredWire> wires{{Mm(0, 0), Mm(10, 10)}, {Mm(0, 10), Mm(10, 0)}};
    EXPECT_EQ(CountCrossings(wires, {}).free, 1);
    EXPECT_EQ(CountCrossings(wires, {Mm(5, 5)}).withJunction, 1);
}

TEST(ReadabilityTest, AWireEndOnAnotherWiresMiddleIsNotACrossing)
{
    const std::vector<ScoredWire> tee{{Mm(10, 0), Mm(30, 0)}, {Mm(20, 0), Mm(20, 10)}};
    EXPECT_EQ(CountCrossings(tee, {}).free, 0);
}

TEST(ReadabilityTest, TwoWiresAlongEachOtherAreNotACrossing)
{
    const std::vector<ScoredWire> along{{Mm(10, 0), Mm(30, 0)}, {Mm(20, 0), Mm(40, 0)}};
    EXPECT_EQ(CountCrossings(along, {}).free, 0);
}

TEST(ReadabilityTest, APowerSymbolIsNotALabel)
{
    ScoredSheet sheet = TwoPinsSheet();
    sheet.powerSymbolsNm = {Mm(5, 3)};
    const ReadabilityResult result = CountReadability(sheet, TwoResistors(), {}, nullptr);
    EXPECT_EQ(result.counts.labels, 0);
    EXPECT_EQ(result.shown.powerSymbols, 1);
}

TEST(ReadabilityTest, AOnePinNetIsASignalNetOnlyWhenTheListNamesIt)
{
    // Net B holds R1.1 alone: no signal net by the plan's rule; a signal net when Q98's list names R1.1.
    Design design = TwoResistors();
    design.nets.push_back({"B", {P("R1", "1")}});
    ScoredSheet sheet = TwoPinsSheet();
    sheet.pins[0].net = "B";
    EXPECT_EQ(Count(sheet, design).signalNets, 1); // A only
    const SignalNetRule listed{std::set<PinRef>{P("R1", "1"), P("R1", "2"), P("R2", "1")}};
    EXPECT_EQ(Count(sheet, design, listed).signalNets, 2); // A and B
    const SignalNetRule onlyB{std::set<PinRef>{P("R1", "1")}};
    EXPECT_EQ(Count(sheet, design, onlyB).signalNets, 1); // B, and A is left out (none of its pins listed)
}

TEST(ReadabilityTest, PowerPinsAndOpenPinsAreNotSignalPins)
{
    // R1.1 on GND (a power net by its name); R2.2 on no net. Only A's two pins are signal pins.
    Design design = TwoResistors();
    design.nets.push_back({"GND", {P("R1", "1"), P("R9", "1")}});
    ScoredSheet sheet = TwoPinsSheet();
    sheet.pins[0].net = "GND";
    const ReadabilityResult result = CountReadability(sheet, design, {}, nullptr);
    EXPECT_EQ(result.counts.signalPins, 2);
    EXPECT_EQ(result.counts.signalNets, 1);
    EXPECT_EQ(result.shown.powerPins, 1);
}

TEST(ReadabilityTest, APinOfANetThatLeavesTheSheetStaysInRFivesBottom)
{
    // Net A has R1.2 here and R9.1 on another sheet: a signal net, one signal pin, not wired: R5 = 0 of 1.
    const Design design{{Resistor("R1"), Resistor("R9")}, {{"A", {P("R1", "2"), P("R9", "1")}}}, {}, {}};
    ScoredSheet sheet;
    sheet.parts = {{"R1", {BoxMm(5, 0, 10, 0)}}};
    sheet.pins = {{P("R1", "2"), "A", Mm(10, 0)}};
    sheet.wires = {{Mm(10, 0), Mm(10, 3)}};
    sheet.labels = {{ScoredLabelKind::k_Global, "A", Mm(10, 3)}};
    const ReadabilityCounts counts = Count(sheet, design);
    EXPECT_EQ(counts.signalPins, 1);
    EXPECT_EQ(counts.wiredSignalPins, 0);
    EXPECT_FALSE(counts.hasNetToWire); // one pin here: nothing to wire on this sheet
    EXPECT_EQ(JudgeBar(counts, std::nullopt)[2], Verdict::k_NotJudged);
}

TEST(ReadabilityTest, TwoPinsThatTouchWithNoWireAreNoPiece)
{
    ScoredSheet sheet = TwoPinsSheet();
    sheet.pins[2].atNm = Mm(10, 0); // R2.1 on R1.2's point
    EXPECT_EQ(Count(sheet, TwoResistors()).wiredSignalPins, 0);
}

// R4: anchors U1 (two units) and U2; small part C1 in U1's set.
ScoredSheet GroupSheet(const PointNm smallAt)
{
    ScoredSheet sheet;
    sheet.parts = {{"U1", {BoxMm(0, 0, 10, 10), BoxMm(100, 0, 110, 10)}},
                   {"U2", {BoxMm(60, 0, 70, 10)}},
                   {"C1", {{smallAt, {smallAt.xNm + (2 * k_mmNm), smallAt.yNm + (2 * k_mmNm)}}}}};
    return sheet;
}

std::int64_t InGroup(const ScoredSheet& sheet, const ScoredGroups& groups)
{
    return CountReadability(sheet, Design{}, {}, &groups).counts.smallInGroup;
}

TEST(ReadabilityTest, APartOfTwoUnitsIsMeasuredByEachUnitsBox)
{
    // C1 at (50, 20)-(52, 22). By unit: U1's units are 40 + 10 = 50 and 48 + 10 = 58 mm away, U2 8 + 10 = 18
    // mm: the nearest is U2, not C1's U1, so C1 is not in its group. One box round U1's two units (0..110 mm)
    // would be 0 + 10 = 10 mm away and wrongly the nearest.
    const ScoredGroups groups{{"U1", "U2"}, {{"C1", {"U1"}}}};
    EXPECT_EQ(InGroup(GroupSheet(Mm(50, 20)), groups), 0);
}

TEST(ReadabilityTest, ExactlyTwentyFiveFourMillimetresIsInTheGroup)
{
    // C1's box starts 25.4 mm right of U1's second unit (110 + 25.4 = 135.4), level with it: gap 25.4 mm, in.
    const ScoredGroups groups{{"U1", "U2"}, {{"C1", {"U1"}}}};
    ScoredSheet sheet = GroupSheet({135'400'000, 0});
    EXPECT_EQ(InGroup(sheet, groups), 1);
    sheet = GroupSheet({135'400'001, 0}); // one nm further: too far
    const ReadabilityResult far = CountReadability(sheet, Design{}, {}, &groups);
    EXPECT_EQ(far.counts.smallInGroup, 0);
    EXPECT_EQ(far.shown.groupTooFar, 1);
}

TEST(ReadabilityTest, ANearestAnchorTieGoesToTheLowerReference)
{
    // U2 and U10 both 5 mm from C1; natural order puts U2 first (bytes would put U10 first).
    ScoredSheet sheet;
    sheet.parts = {
        {"U2", {BoxMm(0, 0, 10, 10)}}, {"U10", {BoxMm(20, 0, 30, 10)}}, {"C1", {BoxMm(15, 0, 15, 2)}}};
    EXPECT_EQ(InGroup(sheet, {{"U10", "U2"}, {{"C1", {"U2"}}}}), 1);
    EXPECT_EQ(InGroup(sheet, {{"U10", "U2"}, {{"C1", {"U10"}}}}), 0);
}

TEST(ReadabilityTest, ReferencesEqualByValueAreOrderedByTheirBytes)
{
    // U01 and U1 both 5 mm from C1 and equal by value; by bytes "U01" < "U1", so U01 is the nearest, as the
    // script's sort key (gap, natural key, reference) has it, in whatever order the anchors come.
    ScoredSheet sheet;
    sheet.parts = {
        {"U1", {BoxMm(0, 0, 10, 10)}}, {"U01", {BoxMm(20, 0, 30, 10)}}, {"C1", {BoxMm(15, 0, 15, 2)}}};
    EXPECT_EQ(InGroup(sheet, {{"U1", "U01"}, {{"C1", {"U01"}}}}), 1);
    EXPECT_EQ(InGroup(sheet, {{"U01", "U1"}, {{"C1", {"U01"}}}}), 1);
    EXPECT_EQ(InGroup(sheet, {{"U1", "U01"}, {{"C1", {"U1"}}}}), 0);
}

TEST(ReadabilityTest, ASetIsScoredAsAnyOfItsAnchors)
{
    // C1 at (75, 0): U2 is 5 mm away, the nearest; its set holds U2 among others.
    const ScoredGroups groups{{"U1", "U2"}, {{"C1", {"U1", "U2"}}}};
    EXPECT_EQ(InGroup(GroupSheet(Mm(75, 0)), groups), 1);
    const ScoredGroups noGroup{{"U1", "U2"}, {{"C1", {}}}};
    const ReadabilityCounts counts = CountReadability(GroupSheet(Mm(75, 0)), Design{}, {}, &noGroup).counts;
    EXPECT_EQ(counts.smallNoGroup, 1);
    EXPECT_EQ(counts.smallWithGroup, 0);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): R1's top and bottom, in that order, as the tests read
ReadabilityCounts Counts(const std::int64_t labels, const std::int64_t nets)
{
    ReadabilityCounts counts;
    counts.labels = labels;
    counts.signalNets = nets;
    counts.signalPins = 1;
    counts.wiredSignalPins = 1;
    return counts;
}

TEST(ReadabilityTest, EqualToTheEngineersOwnPasses)
{
    // R1 84 / 47 = 1.787 misses the bar (1.3043) and equals the engineer's own: no worse.
    EXPECT_EQ(JudgeBar(Counts(84, 47), Counts(84, 47))[0], Verdict::k_NoWorseThanEngineer);
    EXPECT_EQ(JudgeBar(Counts(85, 47), Counts(84, 47))[0], Verdict::k_Misses);
}

TEST(ReadabilityTest, InsideTheBarPassesWhateverTheEngineersOwn)
{
    // 60 / 47 = 1.2766 <= 1.3043 although the engineer's own is 40 / 47.
    EXPECT_EQ(JudgeBar(Counts(60, 47), Counts(40, 47))[0], Verdict::k_MeetsBar);
    // The bar's edge, exactly: 13,043 labels on 10,000 nets meet it, 13,044 do not.
    EXPECT_EQ(JudgeBar(Counts(13'043, 10'000), std::nullopt)[0], Verdict::k_MeetsBar);
    EXPECT_EQ(JudgeBar(Counts(13'044, 10'000), std::nullopt)[0], Verdict::k_Misses);
}

TEST(ReadabilityTest, RThreeWithNoValueMissesEvenWhenTheEngineerIsPoor)
{
    ReadabilityCounts ours = Counts(1, 1);
    ours.hasNetToWire = true;
    ReadabilityCounts engineer = Counts(1, 1);
    engineer.pieceWire = 300; // a detour of 3.0
    engineer.halfPerimeter = 100;
    EXPECT_EQ(JudgeBar(ours, engineer)[2], Verdict::k_Misses);
}

TEST(ReadabilityTest, RFourWithNoGroupsIsNotJudgedAndARefusedDesignMissesAll)
{
    EXPECT_EQ(JudgeBar(Counts(1, 1), std::nullopt)[3], Verdict::k_NotJudged);
    for (const Verdict verdict : RefusedVerdicts()) {
        EXPECT_EQ(verdict, Verdict::k_Misses);
    }
}

TEST(ReadabilityTest, AddCountsAddsTwoSheets)
{
    // The beacon-like design's engineer's own: nRF54L15 65 / 35 and nPM1300 19 / 12 make 84 / 47.
    const ReadabilityCounts sum = AddCounts(Counts(65, 35), Counts(19, 12));
    EXPECT_EQ(sum.labels, 84);
    EXPECT_EQ(sum.signalNets, 47);
}

TEST(ReadabilityTest, ThePowerNetRuleReadsTheNameWithoutItsSheetPath)
{
    const Design design = TwoResistors();
    EXPECT_TRUE(IsScorePowerNet({"/power/+3V3", {P("R1", "1"), P("R2", "2")}}, design));
    EXPECT_FALSE(IsScorePowerNet({"/power/SDA", {P("R1", "1"), P("R2", "2")}}, design));
    EXPECT_EQ(NetBaseName("/a/b/GND"), "GND");
}

// The report prints the groups and roles R4 was counted with (M8b2-T4), so a script can set them beside the
// spike's: U1 with R1 on A (a series part: its other pin on no net), attached at U1.1.
TEST(ReadabilityTest, TheReportPrintsTheRoles)
{
    Part chip = Resistor("U1");
    chip.pins = {{"1", "", PinType::k_Passive},
                 {"2", "", PinType::k_Passive},
                 {"3", "", PinType::k_Passive},
                 {"4", "", PinType::k_Passive},
                 {"5", "", PinType::k_Passive}};
    const Design design{{Resistor("R1"), chip}, {{"A", {P("R1", "1"), P("U1", "1")}}}, {}, {}};
    const SheetRoles roles = FindSheetRoles(design, "");
    const std::string json = ReadabilityJson("s", ReadabilityResult{}, &roles, nullptr);
    EXPECT_NE(
        json.find(R"("roles":{"anchors":["U1"],"small":[{"ref":"R1","group":["U1"],"rule":"signal_nets",)"
                  R"("mate":"","home":"U1","role":"series","attach":"U1.1","up":""}]})"),
        std::string::npos)
        << json;
    EXPECT_EQ(ReadabilityJson("s", ReadabilityResult{}, nullptr, nullptr).find("roles"), std::string::npos);
}

// B882: H1's pairs by T2.5 rule 5, and the power symbols' whole boxes apart, shown only.
TEST(ReadabilityTest, TheReportShowsTheWholePowerBoxPairsApart)
{
    const SheetOverlaps overlaps{{{"label A", "symbol U1"}},
                                 {{"label A", "symbol U1"}, {"power #PWR1", "symbol C1"}}};
    const std::string json = ReadabilityJson("s", ReadabilityResult{}, nullptr, &overlaps);
    EXPECT_NE(json.find(R"("overlaps":[["label A","symbol U1"]],)"
                        R"("overlaps_whole_power":[["label A","symbol U1"],["power #PWR1","symbol C1"]])"),
              std::string::npos)
        << json;
    EXPECT_EQ(ReadabilityJson("s", ReadabilityResult{}, nullptr, nullptr).find("overlaps"),
              std::string::npos);
}

TEST(ReadabilityTest, TheFileTheWorkerReadsIsReadLineByLine)
{
    EXPECT_EQ(ReadSignalNetPins("R1 2\n\nU3 A1\n"), (std::set<PinRef>{P("R1", "2"), P("U3", "A1")}));
    EXPECT_THROW(static_cast<void>(ReadSignalNetPins("R1\n")), perfboard::core::EngineException);
}

} // namespace
