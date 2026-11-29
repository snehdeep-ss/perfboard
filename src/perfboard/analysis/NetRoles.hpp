// NetRoles (D1-T9): which nets are ground, which are power, and which carry signals, each with its reason.
//
// These are heuristics (naming conventions, not physics), in this order:
// 1. the net's name (its last part, for a hierarchical "/MCU/+3V3"): GND, AGND, PGND, VSS, 0V, ... are
//    ground (SHIELD and SHLD too: a shield is not a supply); +3V3, -12V, 3V3, VCC, VDD, VBAT, VIN, VBUS, ...
//    are power;
// 2. its typed pins: pads whose schematic pin is power_in or power_out, but not a regulator's switching node
//    or bootstrap (LX, SW, PH, BST, BOOT); most named like a ground: ground, else power;
// 3. its net class: a class named like a ground or power ("GND", "Power", "PWR");
// 4. a copper zone on a net none of these name stays unknown (a plane, but of what?);
// 5. anything else is a signal.
// The typed pins' own answer is kept apart (`pinRole`), so boards with typed pins check the name rules (D1
// exit check 8: every disagreement listed).
//
// Plain C++ on the model: no KiCad.

#pragma once

#include "perfboard/model/Board.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::analysis {

enum class NetRole : std::uint8_t { k_Unknown, k_Ground, k_Power, k_Signal };

// "unknown", "ground", "power", "signal".
[[nodiscard]] std::string_view RoleName(NetRole role) noexcept;

struct NetRoleInfo
{
    NetRole role = NetRole::k_Unknown;
    std::string reason; // e.g. "its name, GND, is a ground name"
    // What its typed pins alone say: nothing if it has no power_in or power_out pin.
    std::optional<NetRole> pinRole;

    bool operator==(const NetRoleInfo&) const = default;
};

// What a name says on its own: ground, power, or nothing (rule 1; also used on pin names and class names).
[[nodiscard]] std::optional<NetRole> RoleFromName(std::string_view name);

// One per net, in net order.
[[nodiscard]] std::vector<NetRoleInfo> FindNetRoles(const model::Board& board);

} // namespace perfboard::analysis
