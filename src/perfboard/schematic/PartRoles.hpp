// PartRoles: what each part of a sheet is to the drawing, from the design alone (M8b2-T4; the rules are the
// lead's, T2.7 in docs/plan/milestones/M8b2-readable-drawing.md, and the plan's "The readability score": the
// group rule's third form). No geometry: where a pin sits on its symbol is the layout's to know.
//
// - Nets: power by the score's rule (IsScorePowerNet: a power_in or power_out pin, or a name on part 1's
//   list), split into ground (the name in capitals holds GND, or is VSS, EARTH or 0V), negative rail (the
//   name starts with '-' or is VEE) and positive rail (any other power net). A signal net is not power, has a
//   pin on the sheet and 2 or more pins in the whole design; any other net with a pin here is a one-pin net.
// - Parts: an anchor has 5 or more pins, or is a connector (reference J or P and digits); a small part has at
//   most 4. A part's pins are all its own pins in the design.
// - Each small part's group, a set of anchors (the third form): rule 1, the anchors tied on the most signal
//   nets shared; else rule 2, a part on a rail (a power net that is not ground): every anchor with a pin of
//   any type on one of its rails; else rule 3, the group of the first small part in natural order that shares
//   a signal net with it and has a group by rule 1 or 2; else no group.
// - Each small part's home, one anchor of its group (H-a, H-b, H-c in the plan), its role (PartRole), the
//   pin it attaches at, and which of its pins is up.
// The reference for the groups is the spike's script,
// docs/research/schematic-readability-spike/readability.py
// (`measure`, the third form): this code must give its sets on the 19 reference pages, part for part.
//
// A pure function of its inputs: no file, no clock, every list in a fixed order.
#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/Readability.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

// The natural order of references: runs of non-digits by bytes and runs of digits by value, in turn, so "R2"
// comes before "R10"; two references equal by it ("R01" and "R1") by their bytes. A total order (the spike's
// `ref_key`). Not core::NaturalLess (the `sheet` query's order), which compares character by character: the
// two differ where a non-digit sorts below a digit ("A!" against "A1"). The groups, homes and score must give
// the script's answers part for part, so they use the script's order.
[[nodiscard]] bool NaturalRefLess(std::string_view a, std::string_view b) noexcept;

// A connector: "J" or "P" and digits only ("J1", "P12"; not "JP1").
[[nodiscard]] bool IsConnectorRef(std::string_view refdes) noexcept;

// The score's ground names: the name without its sheet path, in capitals, holds "GND", or is "VSS", "EARTH"
// or "0V". Only asked of power nets. (A known limit: "VSSA" is not ground by it.)
[[nodiscard]] bool IsGroundNetName(std::string_view name) noexcept;

enum class NetKind : std::uint8_t {
    k_Signal,
    k_OnePin, // not power, fewer than 2 pins in the design
    k_Ground,
    k_PositiveRail,
    k_NegativeRail,
};

// Which rule of the third form gave a small part its group.
enum class GroupRule : std::uint8_t {
    k_None,       // rule 4: no group
    k_SignalNets, // rule 1
    k_Rail,       // rule 2
    k_BehindSmall // rule 3
};

// How the layout draws a small part (T2.7 rule 5). "Rail" is a power net that is not ground.
enum class PartRole : std::uint8_t {
    k_Decoupling, // a rule 2 part with 2 pins, one on a rail and one on ground
    k_RailOther,  // any other rule 2 part
    k_Tap,     // 2 pins, one on a signal net and the other on a power or ground net; or 1 pin on a signal net
    k_Series,  // 2 pins, one on a signal net, the other on another signal net, a one-pin net or none
    k_Cluster, // any other small part with a group (3 or 4 pins; 2 pins both on one signal net)
    k_Loose,   // no group
};

// "none", "signal_nets", "rail", "behind_small"; and "decoupling", "rail_other", "tap", "series", "cluster",
// "loose". Stable words for reports.
[[nodiscard]] std::string_view ToString(GroupRule rule) noexcept;
[[nodiscard]] std::string_view ToString(PartRole role) noexcept;

struct RoleNet
{
    std::string name;
    NetKind kind = NetKind::k_Signal;
    bool operator==(const RoleNet&) const = default;
};

struct SmallPart
{
    std::string refdes;
    std::vector<std::string> group; // the anchors of its group, in natural order; empty: no group
    GroupRule rule = GroupRule::k_None;
    std::string mate; // rule 3: the small part whose group and home it took; else empty
    std::string home; // one anchor of `group`; empty when it has no group
    PartRole role = PartRole::k_Loose;
    // The pin it attaches at: of the home's pins on the nets the part shares with it (rule 1: the shared
    // signal nets; rule 2: the rail it was dealt on), the first in PinRef order; for rule 3, the mate's first
    // pin on a signal net they share. None when it has no home.
    std::optional<PinRef> attachPin;
    // Its pin drawn up (decoupling, rail parts and taps): a positive rail above any other net, above ground,
    // above a negative rail; two pins of one kind by their net's name in bytes. None for the other roles and
    // for a tap of one pin.
    std::optional<PinRef> upPin;
    bool operator==(const SmallPart&) const = default;
};

struct SheetRoles
{
    std::vector<RoleNet> nets;        // every net with a pin of a part on the sheet, by name
    std::vector<std::string> anchors; // in natural order
    std::vector<SmallPart> small;     // in natural order
    bool operator==(const SheetRoles&) const = default;
};

// The roles of the parts on `sheet` (Part::sheet). It refuses nothing: a net with an empty name, or a net
// that names a pin of a part the design lacks, is a caller's bug (PB_PRECONDITION).
[[nodiscard]] SheetRoles FindSheetRoles(const Design& design, std::string_view sheet);

// The groups as the score takes them (R4).
[[nodiscard]] ScoredGroups ToScoredGroups(const SheetRoles& roles);

} // namespace perfboard::schematic
