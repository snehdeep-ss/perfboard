// Netlist: which pins are joined, in one canonical form, so two can be compared (NetlistCompare.hpp) and
// printed in a test failure. Every pin of every part is in exactly one net: a pin on no net sits alone in a
// net with no name.

#pragma once

#include "perfboard/schematic/Design.hpp"

#include <compare>
#include <string>
#include <vector>

namespace perfboard::schematic {

// One net of a netlist. Nets of the design that share a pin are one net here (they are joined in fact): it
// takes the first of their names in byte order, not counting empty ones, and lists the rest in otherNames.
struct NetlistNet
{
    std::string name;         // empty: no net of the design named it
    std::vector<PinRef> pins; // sorted, unique, never empty
    // NOLINTNEXTLINE(readability-redundant-member-init): "{}" for GCC, as in kernel/SessionTypes.hpp
    std::vector<std::string> otherNames{}; // the other names of the joined nets: sorted, unique, none empty

    auto operator<=>(const NetlistNet&) const = default;
};

struct Netlist
{
    // Nets sorted by their first pin; a pin in one net only.
    std::vector<NetlistNet> nets;
    // The pins marked "no connect", sorted and unique (they are in `nets` too, each alone or on its net).
    std::vector<PinRef> noConnectPins{}; // NOLINT(readability-redundant-member-init): "{}" for GCC

    auto operator<=>(const Netlist&) const = default;
};

// The design's netlist: each net of the design with its pins (also a pin whose part is missing, so a compare
// can name it), and every pin of a part that is on no net alone in a net with no name. A net with no pin is
// left out. Nets that share a pin (Validate's k_PinOnTwoNets) are joined into one: a drawing that puts one
// pin on two nets has shorted them.
[[nodiscard]] Netlist MakeNetlist(const Design& design);

// The netlist the proof is handed for the intended design (Q99, T2.7b rule 8): MakeNetlist with every engine
// name ("N$3", IsEngineNetName) made empty. The compare checks a name only for an intended net that has one,
// so a net with no name passes under any drawn name (KiCad's own "Net-(R7-Pad2)", or "/sheet/N$3" when it had
// to be labelled); its pins are still proved one by one (missing, extra, split, short).
[[nodiscard]] Netlist MakeIntendedNetlist(const Design& design);

// One line per net, in the netlist's order: "GND: C1.2 U1.4\n"; a joined net "GND (also VCC): ...". A net
// with no name is printed as "(no name)". Then one line "no-connect: U1.3 U1.5" when there are such pins.
[[nodiscard]] std::string ToCanonicalText(const Netlist& netlist);

} // namespace perfboard::schematic
