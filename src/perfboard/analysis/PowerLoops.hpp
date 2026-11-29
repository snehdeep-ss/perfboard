// PowerLoops (M5-T14): the loops a switching regulator's and a decoupling capacitor's fast current runs
// round, and how long each is. An estimate from geometry (pad centres and straight lines), not a field
// solver: docs/design/physics-estimates.md says what it sees and what it does not.
//
// A loop: capacitor + pad, IC pin, IC ground pin, capacitor - pad. Its **length** is the two connections:
// capacitor + to the IC pin, plus the IC ground pin to capacitor -, each a straight line from pad centre to
// pad centre, rounded to the nm. That is the least copper the tracks must cover. It grows as the capacitor
// moves away from the pins, and a capacitor turned round gets longer by itself. Its **area** here is a rough
// figure: half the length times the capacitor's pad gap, as if the two connections ran side by side one pad
// gap apart with no plane under them (the model knows no stackup before M5-T15; over a plane the real area
// is smaller).
//
// Hot loops (the switching loop of TI's and ADI's layout notes; sources in docs/design/physics-estimates.md).
// These are heuristics (pin names and refdes letters), and every loop says why it was chosen:
// 1. a switch node: a part with at least 3 pads and a pin named SW, LX or PH (a number may follow: SW1) whose
//    net also holds a pad of an inductor (refdes L and a number, 2 pads). Each such net of the chip is one
//    switch node and one hot loop, measured only for a buck (step 2); the others are named and not measured:
//    - a controller: the chip has a gate-drive pin (k_gateDriveNames: HO, LO, HG, LG, DRVH, DRVL, UGATE,
//      LGATE, HDRV, LDRV, TG, BG; a number may follow). Its switches are outside it, and so is its hot loop;
//    - a boost: the inductor's other pad is on the net of one of the chip's input pins (step 3's names). Its
//      hot loop is on the output side (switch, rectifier, output capacitor, ground);
//    - an inverting converter: the inductor's other pad is on the net of one of the chip's ground pins (step
//      4's names). Its hot loop also runs through the output side;
//    - a buck-boost (the BQ25672 form): the inductor's other pad is on another switch node of the same chip.
//      Each side is measured as a buck (SW1 with PMID, SW2 with SYS);
//    - else a buck: the inductor's other pad is the output.
// 2. its input pin: of the chip's power input pins, named PVIN, PVDD or PMID, and SYS when the chip is a
//    buck-boost (its boost side's loop closes through SYS), else of its pins named VIN (a number may follow),
//    the one nearest the switch node's pins in the chip's own frame;
// 3. its ground pin: of the chip's pins named PGND or PVSS (a number may follow), else GND or VSS (not AGND
//    or SGND), the one nearest the switch node's pins in the chip's own frame;
// 4. its capacitor: of the capacitors (refdes C and a number, 2 pads) between the input pin's net and the
//    ground pin's net, the one whose whole loop is shortest where the parts stand now (not the one whose +
//    pad is nearest the pin; any value: bulk capacitors count here, unlike in FindDecoupling); ties to the
//    lower refdes in natural order.
// Pin names, not net roles: a VIN pin on a net named Net-(U6-EN) counts. Names are read with KiCad's markup
// taken out (V_{IN} is VIN) and with case ignored.
// The switch node: the straight line from the chip's switch pin to the inductor's pad on that net (the
// nearest pair if there are several); its routed length comes with M5-T17.
// Decoupling loops: the pairs FindDecoupling gives (D1-T9), measured the same way.
//
// The pins come from names and the chip's own frame, so moving parts never changes them; only a hot loop's
// capacitor (the shortest now) and the lengths read where the parts stand. Plain C++ on the model: no KiCad.

#pragma once

#include "perfboard/analysis/Decoupling.hpp"
#include "perfboard/model/Board.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::analysis {

// The move of the property test: each capacitor 5 mm straight away from its pins (M5 exit check 19).
inline constexpr core::Nm k_moveAwayNm{5'000'000};

// What a switch node belongs to (step 1 above). Only a buck's and a buck-boost's loops are measured.
enum class SwitchKind : std::uint8_t { k_Buck, k_BuckBoost, k_Boost, k_Inverting, k_Controller };

// "buck", "buck-boost", "boost", "inverting", "controller".
[[nodiscard]] std::string_view SwitchKindName(SwitchKind kind) noexcept;

// One capacitor that can close a loop: `plus` on the IC pin's net, `minus` on the ground pin's net.
struct LoopCapacitor
{
    model::PartIndex cap;
    model::PadIndex plus;
    model::PadIndex minus;

    bool operator==(const LoopCapacitor&) const = default;
};

// A hot loop as found from names and the netlist (never from where parts stand).
struct HotLoopSpec
{
    model::PartIndex ic;
    model::NetIndex switchNet;
    std::vector<model::PadIndex> switchPads;   // the chip's pads on the switch net, in pad order
    std::vector<model::PadIndex> inductorPads; // the inductors' pads on it, in pad order
    SwitchKind kind = SwitchKind::k_Buck;
    // Nothing for a boost, an inverting converter or a controller (not measured: the reason says why).
    std::optional<model::PadIndex> input;  // nothing: no input pin by name
    std::optional<model::PadIndex> ground; // nothing: no ground pin by name
    std::vector<LoopCapacitor> capacitors; // between the two nets, in natural refdes order; may be empty
    std::string reason;

    bool operator==(const HotLoopSpec&) const = default;
};

// The four pad centres of a loop on the board.
struct LoopPoints
{
    model::Point capPlus;
    model::Point capMinus;
    model::Point icPin;
    model::Point icGround;

    bool operator==(const LoopPoints&) const = default;
};

struct LoopLength
{
    core::Nm toPinNm;      // capacitor + to the IC pin
    core::Nm fromGroundNm; // the IC ground pin to capacitor -
    core::Nm totalNm;      // the sum: the loop's length

    bool operator==(const LoopLength&) const = default;
};

// One loop measured where the parts stand now.
struct MeasuredLoop
{
    LoopCapacitor capacitor;
    model::PadIndex icPin;
    model::PadIndex icGround;
    LoopLength length;
    core::Nm padGapNm; // between the capacitor's two pad centres
    // Half the length times the pad gap: the area with no plane under the loop (see the top of this file).
    double areaNoPlaneMm2 = 0.0;

    bool operator==(const MeasuredLoop&) const = default;
};

struct PowerLoopsResult
{
    std::vector<HotLoopSpec> hotSpecs; // chips in natural refdes order, then switch nets in pad order
    // One per spec; nothing: not measured (the spec's kind) or the loop can't be closed.
    std::vector<std::optional<MeasuredLoop>> hot;
    std::vector<core::Nm> switchNodeNm;   // one per spec
    std::vector<MeasuredLoop> decoupling; // one per pair, in the pairs' order
    core::Nm hotTotalNm;                  // the closed hot loops' lengths, summed
    core::Nm switchTotalNm;
    core::Nm decouplingTotalNm;
};

// "U5.29 (PMID)": a pad by its part's name and its number, with its pin name when it has one other than the
// number.
[[nodiscard]] std::string PadText(const model::Board& board, model::PadIndex pad);

// Each straight line by model::RoundedDistance (exact, integers only).
[[nodiscard]] LoopLength MeasureLoop(const LoopPoints& points) noexcept;

// The same loop with the capacitor (both its pads) moved `distance` straight away from its pins: along the
// line from the middle of the two IC pins to the middle of the two capacitor pads (along +x if those two
// middles meet), the step rounded to whole nm with integers only. Along that line the length can't fall (the
// sum of two distances is convex along a line, and it doesn't fall at the start), which the property test
// checks on real boards.
[[nodiscard]] LoopPoints MovedAway(const LoopPoints& points, core::Nm distance) noexcept;

// The hot loops, from names and the netlist.
[[nodiscard]] std::vector<HotLoopSpec> FindHotLoops(const model::Board& board);

// Every hot loop and decoupling loop measured where the parts stand now. `pairs`: FindDecoupling's.
[[nodiscard]] PowerLoopsResult MeasurePowerLoops(const model::Board& board, std::vector<HotLoopSpec> specs,
                                                 std::span<const DecouplingPair> pairs);

// The property test (M5 exit check 19): every capacitor that can close a hot loop, and every decoupling
// capacitor, moved k_moveAwayNm away from its loop's pins (MovedAway). An exception is a move after which
// that capacitor's loop is shorter. Since a hot loop's number is its shortest capacitor's, it can't fall
// either when none of its capacitors' loops does.
struct MoveAwayCheck
{
    std::size_t moves = 0;
    std::vector<std::string> exceptions; // "C3 on U1's hot loop: 6.000000 mm, 5.999999 mm moved"
};

[[nodiscard]] MoveAwayCheck CheckMoveAway(const model::Board& board, const PowerLoopsResult& loops);

} // namespace perfboard::analysis
