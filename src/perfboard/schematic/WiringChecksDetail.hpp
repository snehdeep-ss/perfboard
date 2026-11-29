// Shared by WiringChecks.cpp, WiringChecksNet.cpp and WiringChecksRooms.cpp only. Not API.
#pragma once

#include "perfboard/schematic/WiringChecks.hpp"

#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

// The checks of each net's own wires, pin ends, labels and junctions (WiringChecks.hpp: "For one net" and the
// junction findings). `exits` holds the whole page's items, for KiCad's count.
void CheckOwnNet(const SheetWiring& sheet, const ExitItems& exits, std::vector<WiringFinding>& findings);

namespace wiring_detail {

// One page's checks in progress: the page, the findings so far, and what the checks look up.
struct Context
{
    const SheetWiring* sheet = nullptr;
    std::vector<WiringFinding>* findings = nullptr;
    std::map<PointNm, std::set<std::string>> connections; // the nets with a connection point at each point
    // The nets whose room holds each lane point, each with the pin of its first room there ("U1.3").
    std::map<PointNm, std::map<std::string, std::string>> lanes;
    ExitItems exits;
};

[[nodiscard]] std::string PointText(PointNm point);
[[nodiscard]] std::string WireText(const SheetWire& wire);
// A pin's or a room's net, or for an open pin a name of its own: another net to every net.
[[nodiscard]] std::string NetKey(const SheetPin& pin);
[[nodiscard]] std::string NetKey(const SheetRoom& room);
// A finding of `kind`, its nets sorted and each once.
// `labels`: the labels and rooms it is about (WiringFinding::labels), sorted here.
void Add(Context& context, std::string_view kind, std::string text, std::vector<std::string> nets,
         std::vector<FindingLabel> labels = {});
// Each grid point of a straight wire with both ends on the grid, from aNm to bNm; nothing for any other wire.
void ForEachGridPoint(const WireNm& wire, const std::function<void(PointNm)>& visit);
[[nodiscard]] bool IsEndOf(const WireNm& wire, PointNm point) noexcept;

// Rule 6: no two rooms share a lane point, and no item of another net lies on one (WiringChecksRooms.cpp).
void CheckRooms(Context& context);
// A5: another net's label box closes the grid points it covers, but a lane point of the wire's own net.
void CheckLabelBoxes(Context& context);
// Rule 8: no point of 3 or more exits on a lane point of its own net's room.
void CheckRoomTees(Context& context);
// H1: the page's boxes that overlap (T2.5 rule 5).
void CheckBoxes(Context& context);

} // namespace wiring_detail

} // namespace perfboard::schematic
