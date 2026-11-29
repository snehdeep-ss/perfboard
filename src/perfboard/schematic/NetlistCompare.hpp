// NetlistCompare: the proof (ADR-0030, point 6). It sets the drawing's netlist beside the intended one and
// names every difference, so a refused transaction says which nets and pins to fix. Nets are matched as
// groups of pins, not by their names: KiCad names a net with no label itself ("Net-(R1-Pad1)",
// "unconnected-(R1-Pad2)").
//
// Names that are there are compared exactly, prefixes and all. KiCad names a net made by a local label
// "/NAME" on the root sheet and "/sheet/NAME" on a sheet (M8b-T6's rule drew every named net with a global
// label or a power symbol). Since M8b2-T6b (T2.10 rule 3, Q97 a) the caller may give, for each named net
// drawn with local labels, the one name KiCad must give it (LocalLabelNetNames): that exact text is accepted
// for that net and for no other. The compare never strips a prefix by itself.

#pragma once

#include "perfboard/schematic/Netlist.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

// In the order findings are sorted by.
enum class NetlistFindingKind : std::uint8_t {
    k_MissingPin, // pins of an intended net that are in no drawn net
    k_ExtraPin,   // pins of a drawn net that are in no intended net
    k_SplitNet,   // one intended net with 2 or more pins, spread over 2 or more drawn nets
    // One drawn net holding pins of 2 or more intended nets (a pin meant to be alone counts as one).
    k_Short,
    // An intended net drawn exactly, under another name (never for an intended net with no name).
    k_NetNameDiffers,
    // A pin marked no-connect on one side and not on the other.
    k_NoConnectDiffers,
};

// A short, stable name, e.g. "split_net". Part of the API: never change one, only add.
[[nodiscard]] std::string_view ToString(NetlistFindingKind kind) noexcept;

// One net a finding is about, and the pins of it the finding concerns (sorted).
struct NetPart
{
    std::string name; // the net's name; empty for a net with no name
    std::vector<PinRef> pins;
    // NOLINTNEXTLINE(readability-redundant-member-init): "{}" for GCC, as in kernel/SessionTypes.hpp
    std::vector<std::string> otherNames{}; // the names of other nets joined into it (NetlistNet::otherNames)

    auto operator<=>(const NetPart&) const = default;
};

struct NetlistFinding
{
    NetlistFindingKind kind = NetlistFindingKind::k_MissingPin;
    // The nets on each side, in the order of their first pin. A split: one intended net, then the drawn nets
    // its pins sit in, each with those of its pins. A short: the drawn net, then the intended nets its pins
    // belong to. A missing pin: its intended net, no drawn one; an extra pin: its drawn net, no intended one.
    // A no-connect mark on one side only: the pin and its net on the marking side, nothing on the other.
    std::vector<NetPart> intended;
    std::vector<NetPart> drawn;
    std::vector<PinRef> pins; // every pin involved, sorted

    // Plain English naming the nets and pins, e.g. "net GND is split in two in the drawing: GND (C1.2, U1.4),
    // Net-(C1-Pad2) (C2.2)".
    [[nodiscard]] std::string ToText() const;

    auto operator<=>(const NetlistFinding&) const = default;
};

struct NetlistDiff
{
    std::vector<NetlistFinding> findings; // sorted by kind, then first pin, then the rest

    // True when the drawing joins exactly the intended pins: no finding at all.
    [[nodiscard]] bool IsEqual() const noexcept { return findings.empty(); }

    // Each finding's ToText on its own line.
    [[nodiscard]] std::string ToText() const;
};

// For each intended net's name, the one other name KiCad gives it when it is drawn with local labels (T2.10
// rule 3): "/NAME" on the root page, "/sheet/NAME" on a sheet.
using LocalNetNames = std::map<std::string, std::string>;

// Compares the two as partitions of pins. Both are expected as MakeNetlist gives them (each pin in one net).
// A named intended net drawn exactly passes under its own name, or under `localNames`' name for it.
[[nodiscard]] NetlistDiff CompareNetlists(const Netlist& intended, const Netlist& drawn,
                                          const LocalNetNames& localNames = {});

} // namespace perfboard::schematic
