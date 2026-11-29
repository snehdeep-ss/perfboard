// Readability: the readability score of a drawn sheet (M8b2-T3; the rules are the lead's, T2.2 and T2.6 in
// docs/plan/milestones/M8b2-readable-drawing.md, and the plan's "The readability score"). One plain form of a
// drawn sheet (ScoredSheet), the whole-number counts on it (ReadabilityCounts), the five numbers R1 to R5
// made from them, and the judge: the bar of the engineers' sheets, or no worse than the engineer's own sheet
// of the same circuit (Q100, Q101, Q102).
//
// The form is filled two ways and counted by one code: from our own layout (MakeScoredSheet,
// ScoredSheetFromLayout.hpp, no KiCad) and from a sheet KiCad loaded (kicad_sch's SheetReadability). The
// reference for every count is the spike's script, docs/research/schematic-readability-spike/readability.py
// (its function `measure`): its numbers on the 19 reference pages are what this code must give again.
//
// The five numbers (lower is better for R1 to R3, higher for R4 and R5):
// - R1, labels per signal net: local, global and hierarchical labels on the sheet / signal nets on the sheet.
// - R2, crossings per signal net: points where two wires cross, each at an inner point, with no junction
//   there.
// - R3, wire detour: over the wired pieces with 2 or more pins, their wire length / the half-perimeter of
//   their pins' box. A wired piece is the pins of the sheet joined by wires that share an end or pass one
//   junction.
// - R4, parts in their group: small parts whose nearest anchor on the page is one of their group's set and at
//   most 25.4 mm away (x gap plus y gap between the two parts' pin boxes) / small parts with a group.
// - R5, the wired share: signal pins on a wired piece of 2 or more pins / signal pins.
// Groups are T4's (the group rule's third form): FindSheetRoles gives them (PartRoles.hpp, ToScoredGroups).
//
// A pure function of its inputs: no KiCad, no file, no clock. Positions are integer nm; the two lengths of R3
// are kept in KiCad's unit of 100 nm so that a compare of two products stays inside 64 bits (T2.2).
#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/SchematicGeometry.hpp"

#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

// A box on the page: its corners, both inclusive.
struct ScoredBoxNm
{
    PointNm minNm;
    PointNm maxNm;
    auto operator<=>(const ScoredBoxNm&) const = default;
};

// One part on the sheet: one box per drawn unit, each the box round both ends of every pin of that unit (and
// of unit 0), rounded out to the 1.27 mm grid (part 1's BoxOf; the box the bar was measured with, T2.6 rule
// 2).
struct ScoredPart
{
    std::string refdes;
    std::vector<ScoredBoxNm> boxesNm;
    auto operator<=>(const ScoredPart&) const = default;
};

// One pin of a part on the sheet, at its connection point. A pin the design puts on no net has an empty net.
struct ScoredPin
{
    PinRef pin;
    std::string net;
    PointNm atNm;
    auto operator<=>(const ScoredPin&) const = default;
};

struct ScoredWire
{
    PointNm aNm;
    PointNm bNm;
    auto operator<=>(const ScoredWire&) const = default;
};

enum class ScoredLabelKind : std::uint8_t {
    k_Local,
    k_Global,
    k_Hierarchical,
};

struct ScoredLabel
{
    ScoredLabelKind kind = ScoredLabelKind::k_Local;
    std::string text;
    PointNm atNm;
    auto operator<=>(const ScoredLabel&) const = default;
};

// The plain form of one drawn sheet. Power symbols and PWR_FLAGs are not parts and not labels: they are
// counted for the shown numbers only. Sheet symbols' boxes count for the area only.
struct ScoredSheet
{
    std::string name;
    std::vector<ScoredPart> parts;
    std::vector<ScoredPin> pins;
    std::vector<ScoredWire> wires;
    std::vector<PointNm> junctions;
    std::vector<ScoredLabel> labels;
    std::vector<PointNm> powerSymbolsNm; // power symbols, not PWR_FLAGs
    std::int32_t pwrFlags = 0;
    std::vector<ScoredBoxNm> sheetSymbolsNm;
};

// The groups of a sheet's small parts, as the score takes them (ToScoredGroups of T4's FindSheetRoles, or a
// test's own): the anchors on the sheet, and for each small part its group's set of anchors (empty: no
// group).
struct ScoredGroup
{
    std::string refdes;
    std::vector<std::string> set;
};
struct ScoredGroups
{
    std::vector<std::string> anchors;
    std::vector<ScoredGroup> small;
};

// Which nets of a sheet are signal nets. With no list: the plan's rule, a net that is not a power net, has a
// pin on the sheet and has 2 or more pins in the design. With a list (Q98, for a sheet cut out of a project):
// a net that is not a power net, has a pin on the sheet and holds one of the listed pins (the pins of the
// nets that have 2 or more pins in the project the sheet was cut from).
struct SignalNetRule
{
    std::optional<std::set<PinRef>> listedPins;
};

// The whole-number counts of one sheet, or of several added (AddCounts). Lengths in units of 100 nm.
struct ReadabilityCounts
{
    std::int64_t labels = 0;
    std::int64_t signalNets = 0;
    std::int64_t crossings = 0;
    std::int64_t pieceWire = 0;     // R3's top: the wire of the pieces with 2 or more pins (100 nm)
    std::int64_t halfPerimeter = 0; // R3's bottom (100 nm)
    std::int64_t smallWithGroup = 0;
    std::int64_t smallInGroup = 0;
    std::int64_t smallNoGroup = 0;
    std::int64_t signalPins = 0;
    std::int64_t wiredSignalPins = 0;
    // Whether R4's counts were made: false when no groups were given (R4 waits for T4).
    bool hasGroups = false;
    // A signal net with 2 or more pins on one sheet: R3 with no value is then a miss (T2.2).
    bool hasNetToWire = false;
    auto operator<=>(const ReadabilityCounts&) const = default;
};

// The shown numbers: never judged (the plan's "Shown, never judged"), and the script's checks.
struct ReadabilityShown
{
    std::int64_t wires = 0;
    std::int64_t wireLength = 0; // all wire, 100 nm
    std::int64_t junctions = 0;
    std::int64_t crossingsWithJunction = 0;
    std::int64_t wiredPieces = 0;      // pieces with 2 or more pins
    std::int64_t zeroBoxPieces = 0;    // of them, all pins on one point
    std::int64_t zeroBoxPieceWire = 0; // their wire, 100 nm (R3 without them is shown)
    std::int64_t bends = 0;
    std::int64_t powerSymbols = 0;
    std::int64_t pwrFlags = 0;
    std::int64_t powerPins = 0;
    std::int64_t mixedNetPieces = 0; // a check: pieces whose pins are on two nets; must be 0
    // A check of the KiCad fill only: pieces whose pins KiCad's connection graph puts in more than one
    // subgraph; must be 0 (it is the judge of the geometry here). The layout fill leaves it 0.
    std::int64_t kicadSplitPieces = 0;
    std::int64_t areaWidthNm = 0;
    std::int64_t areaHeightNm = 0;
    std::int64_t parts = 0;
    std::int64_t anchors = 0;
    std::int64_t groupNotNearest = 0;
    std::int64_t groupTooFar = 0;
    auto operator<=>(const ReadabilityShown&) const = default;
};

struct ReadabilityResult
{
    ReadabilityCounts counts;
    ReadabilityShown shown;
};

// The power net rule of the score (the spike's choice 4): a power_in or power_out pin on the net, or its name
// without its sheet path ("/power/+3V3" -> "+3V3") on part 1's list (IsPowerNetName).
[[nodiscard]] bool IsScorePowerNet(const Net& net, const Design& design);

// "/sheet/NAME" -> "NAME": KiCad's net name without its sheet path.
[[nodiscard]] std::string_view NetBaseName(std::string_view name) noexcept;

// Counts one sheet. `groups` null: R4's counts stay 0 and hasGroups false. A pin of `sheet` whose part or net
// the design lacks is counted as a pin on no net.
[[nodiscard]] ReadabilityResult CountReadability(const ScoredSheet& sheet, const Design& design,
                                                 const SignalNetRule& rule, const ScoredGroups* groups);

// Two sheets' counts added (a design of several sheets is judged as one, T2.2). hasGroups only if both have
// them.
[[nodiscard]] ReadabilityCounts AddCounts(const ReadabilityCounts& a, const ReadabilityCounts& b) noexcept;

// The five numbers, in the order R1 to R5.
inline constexpr std::size_t k_scoreCount = 5;

// The bar (T2.2): R1 <= 1.3043, R2 <= 0.2528, R3 <= 1.4973, R4 >= 52.21 %, R5 >= 47.68 %, each as a whole
// number of ten-thousandths, compared by cross-multiplying.
inline constexpr std::array<std::int64_t, k_scoreCount> k_readabilityBar{13'043, 2'528, 14'973, 5'221, 4'768};

enum class Verdict : std::uint8_t {
    k_MeetsBar,
    k_NoWorseThanEngineer,
    k_Misses,
    k_NotJudged,
};

// "meets_bar", "no_worse_than_engineer", "misses", "not_judged".
[[nodiscard]] std::string_view ToString(Verdict verdict) noexcept;

// R1 to R5 judged (T2.2, T2.6 rule 4): each meets the bar, or is no worse than the engineer's own counts when
// they are given and have a value, or misses. A number with no value is "not judged", except R3 with no value
// on a sheet that has a net to wire (hasNetToWire): a miss, whatever the engineer's own. R4 with no groups:
// not judged.
[[nodiscard]] std::array<Verdict, k_scoreCount> JudgeBar(const ReadabilityCounts& ours,
                                                         const std::optional<ReadabilityCounts>& engineerOwn);

// The five verdicts of a design our engine refused to draw: all misses (T2.2).
[[nodiscard]] std::array<Verdict, k_scoreCount> RefusedVerdicts() noexcept;

// Exit check 1's second half (T2.2, T2.6 rule 7, the lead's call that leaves `level_shifter_x8` out): over
// the other reference designs, each (design, number) pair passes when it meets the bar or is no worse than
// that design's own engineer. It passes when at least 75 % of the judged pairs pass (passes x 100 >= 75 x
// judged) and at least k_secondHalfMinJudged pairs are judged. A design our engine refused counts all five
// pairs as misses.
inline constexpr std::int64_t k_secondHalfSharePercent = 75;
inline constexpr std::int64_t k_secondHalfMinJudged = 39; // of 50: 10 designs x 5 numbers

struct DesignVerdicts
{
    std::string design;
    bool isRefused = false; // the engine refused a transaction: all five are misses, whatever `verdicts` say
    std::array<Verdict, k_scoreCount> verdicts{};
};

struct SecondHalfVerdict
{
    std::int64_t pairs = 0;
    std::int64_t judged = 0;
    std::int64_t passes = 0;
    std::vector<std::string> notJudged; // "design R4", in the order given
    bool isShareMet = false;
    bool isJudgedCountMet = false;
    [[nodiscard]] bool IsPassed() const noexcept { return isShareMet && isJudgedCountMet; }
};

[[nodiscard]] SecondHalfVerdict JudgeSecondHalf(const std::vector<DesignVerdicts>& designs);

// A number as top / bottom for printing (R4 and R5 as shares, not percents); nullopt when it has no value.
[[nodiscard]] std::optional<double> ScoreValue(const ReadabilityCounts& counts, std::size_t index);

} // namespace perfboard::schematic
