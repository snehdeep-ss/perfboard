// PowerNets: which nets of a design are power nets, and which of them need a PWR_FLAG (KiCad's mark that a
// rail is fed from outside the sheet). The rules are the lead's (M8b-T5's op rules in
// docs/plan/milestones/M8b-schematic-engine.md); the drawing (M8b-T6) puts a power symbol of the net's name
// on each pin of a power net and a PWR_FLAG where this says so. Power symbols and flags are drawn by the
// engine; they are not parts of the design.

#pragma once

#include "perfboard/schematic/Design.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

// True for the fixed list GND, GNDA, GNDD, GNDPWR, Earth, VCC, VDD, VEE, VSS, VBUS, VBAT, and for names of
// the form sign, digits, "V", digits: "+3V3", "+5V", "-12V", "+1V8" (case matters, as in KiCad's names).
[[nodiscard]] bool IsPowerNetName(std::string_view name) noexcept;

// The letters a reference starts with: "BT" for "BT1", "R" for "R10". Empty when it starts with no letter.
[[nodiscard]] std::string_view RefdesPrefixOf(std::string_view refdes) noexcept;

struct PowerNet
{
    std::string name;
    // Why it is a power net: "pin U1.1 is power_in" (the first such pin), or "its name is on the power list".
    std::string reason;
    bool needsPwrFlag = false;
    // When needsPwrFlag: why, naming the pins that feed it ("no power_out pin; fed through J1.1").
    std::string flagReason;
    // When needsPwrFlag: the net's pins on a connector (J, P) or a battery (BT), sorted.
    std::vector<PinRef> feedPins;

    bool operator==(const PowerNet&) const = default;
};

// Every power net of the design, by name. A net is a power net when one of its pins is power_in or
// power_out, or IsPowerNetName(its name). It needs a PWR_FLAG when it has no power_out pin and one of its
// pins belongs to a connector or a battery (a reference starting "J", "P" or "BT", exactly those letters): a
// rail fed through a plug or a cell. Otherwise no flag, so ERC's "power pin not driven" stays: a rail nothing
// feeds is a real mistake, and a flag would hide it. A pin whose part or pin is missing is skipped.
[[nodiscard]] std::vector<PowerNet> FindPowerNets(const Design& design);

} // namespace perfboard::schematic
