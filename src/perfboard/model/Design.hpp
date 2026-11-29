// Design: the model's cold data (M4, ADR-0014): what the search never reads but the views and the adapter
// need: each part's ID, refdes, sheet, value and library ID, each pad's schematic pin, each net's name, class
// and whether a copper zone is on it, and the board's own design data
// (M4-T10): groups, rule areas (keepouts and placement areas) and net classes. All read from KiCad at load;
// no edit changes them in M4 (a placement commit moves parts, it doesn't regroup or rename them).
//
// Names: a group or rule area KiCad left unnamed gets one from the model ("group-1", "area-1", ... numbered
// in ID order, skipping names already used), and `isNamed` says the name is the model's, not the board's.

#pragma once

#include "perfboard/model/Geometry.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace perfboard::model {

// A KiCad group (PCB_GROUP): its parts, those inside nested groups too.
struct Group
{
    std::string id;   // KiCad's item ID
    std::string name; // KiCad's name, or the model's for an unnamed group (then isNamed is false)
    bool isNamed = true;
    bool isLocked = false;
    std::vector<std::uint32_t> parts; // part indices, ascending

    bool operator==(const Group&) const = default;
};

// Where a placement area takes its parts from (KiCad's PLACEMENT_SOURCE_T).
enum class PlacementSource : std::uint8_t { k_Sheet, k_ComponentClass, k_Group, k_DesignBlock };

// A KiCad rule area (a ZONE with GetIsRuleArea): what it forbids, and for a placement area, its parts.
struct RuleArea
{
    std::string id;
    std::string name; // KiCad's zone name, or the model's ("area-1") for an unnamed one
    bool isNamed = true;
    std::vector<std::string> layers;          // the copper layers it covers, KiCad's names, in stack order
    std::vector<std::vector<Point>> outlines; // its outline(s) on the board (holes left out)
    Box box;                                  // around every outline
    // What it forbids (KiCad's "keepout" settings).
    bool noFootprints = false;
    bool noPads = false;
    bool noTracks = false;
    bool noVias = false;
    bool noZoneFills = false;
    // A placement area: the parts KiCad's multichannel tool would place in it.
    bool isPlacementArea = false;
    PlacementSource source = PlacementSource::k_Sheet;
    // The sheet path, component class or group name it names.
    std::string sourceName;
    // Part indices, ascending. Known unless `arePartsKnown` is false: a design-block area (KiCad knows its
    // parts only while its tool runs) or a rule KiCad couldn't compile; then empty.
    std::vector<std::uint32_t> parts;
    bool arePartsKnown = true;

    bool operator==(const RuleArea&) const = default;
};

// A net class as KiCad resolves it for a net (its effective class, maybe made of several: "Default,Power").
struct NetClass
{
    std::string name;
    std::optional<core::Nm> clearance;  // nothing: the class doesn't set it
    std::optional<core::Nm> trackWidth; // nothing: the class doesn't set it

    bool operator==(const NetClass&) const = default;
};

struct Design
{
    std::vector<std::string> partIds; // KiCad's item ID (UUID text), unique
    // KiCad's refdes as is: can repeat (the planner's refdes lookup needs it so).
    std::vector<std::string> partRefdes;
    // A name no other part has (M4-T11), for the views: the refdes when no other part uses it, else the
    // refdes,
    // "@" and 8 hex digits of the part's ID ("STITCH1@1a2b3c4d"; "@1a2b3c4d" for an empty refdes). Digits
    // from the ID's start (for KiCad's old IDs, "00000000-...-000054a581e5", after their leading zeros:
    // "54a581e5"); more digits if 8 still clash.
    std::vector<std::string> partNames;
    // The sheet each part comes from: KiCad's sheet name, a path such as "/CH1/" ("/" for the root sheet, ""
    // for a part not linked to the schematic).
    std::vector<std::string> partSheets;
    // Each part's value and footprint library ID as KiCad has them (D1-T5): "100nF",
    // "Capacitor_SMD:C_0402_1005Metric".
    std::vector<std::string> partValues;
    std::vector<std::string> partLibIds;
    // Each pad's pin as the schematic names it (D1-T5): its name (KiCad's pin function: "VDD", "GPIO4") and
    // its electrical type ("power_in", "passive", ...); "" where the board doesn't say (no linked pin).
    std::vector<std::string> padPinNames;
    std::vector<std::string> padPinTypes;
    // Each pad's number in its footprint (D1-T9): "1", "A3"; "" for a pad KiCad numbers so (a mounting hole).
    std::vector<std::string> padNumbers;
    std::vector<std::string> netNames; // by net index
    // By net index: 1 if a copper zone of the board is on it (D1-T5; teardrops and rule areas don't count).
    std::vector<std::uint8_t> netHasZone;
    std::vector<std::uint32_t> netClassOfNet; // by net index: index into netClasses
    std::vector<NetClass> netClasses;         // by name
    std::vector<Group> groups;                // by name (model names included)
    std::vector<RuleArea> ruleAreas;          // by name (model names included)

    bool operator==(const Design&) const = default;
};

} // namespace perfboard::model
