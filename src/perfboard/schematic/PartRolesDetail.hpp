// PartRolesDetail: the working facts FindSheetRoles shares between its two files (PartRoles.cpp: nets, parts,
// groups; PartHomes.cpp: homes, roles, the attach and up pins). Not API: use PartRoles.hpp.
#pragma once

#include "perfboard/schematic/PartRoles.hpp"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace perfboard::schematic::roles_detail {

struct PinFacts
{
    PinRef pin;
    std::string net;             // empty: on no net
    std::optional<NetKind> kind; // none: on no net
};

struct PartFacts
{
    const Part* part = nullptr;
    std::vector<PinFacts> pins;       // every pin of the part, in its order (by number)
    std::set<std::string> signalNets; // the signal nets its pins are on
    std::set<std::string> rails;      // the power nets its pins are on that are not ground
};

struct SheetFacts
{
    std::map<std::string, PartFacts> parts;  // every part on the sheet, by reference
    std::map<std::string, NetKind> netKinds; // every net with a pin of a part on the sheet
    std::vector<std::string> anchors;        // natural order
    std::vector<std::string> small;          // natural order
};

// Every small part's home (H-a, H-b, H-c): rule 1 and 2 parts first, then rule 3 parts from their mates.
void FindHomes(const SheetFacts& facts, std::vector<SmallPart>& small);

// One small part's role, attach pin and up pin (T2.7 rules 5 and 6), after its home.
void FindRoleAndPins(const SheetFacts& facts, SmallPart& small);

} // namespace perfboard::schematic::roles_detail
