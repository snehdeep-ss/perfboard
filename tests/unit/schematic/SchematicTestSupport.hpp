// Small made-up designs for the schematic tests: three resistors and a chip, and a way to build the "drawn"
// netlist of the same parts with other nets.

#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/Netlist.hpp"

#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::test_support {

inline PinRef P(std::string refdes, std::string pin)
{
    return PinRef{std::move(refdes), std::move(pin)};
}

inline Part Resistor(std::string refdes)
{
    return Part{std::move(refdes),
                "Device:R",
                "10k",
                "Resistor_SMD:R_0402_1005Metric",
                "",
                "Resistor",
                "",
                {},
                {{"1", "", PinType::k_Passive}, {"2", "", PinType::k_Passive}}};
}

// U1: 1 VCC, 2 OUT, 3 IN, 4 GND.
inline Part Chip()
{
    return Part{"U1",
                "MCU:Chip",
                "CHIP",
                "Package_SO:SOIC-8",
                "chip.pdf",
                "A chip",
                "",
                {{"MPN", "CHIP-1"}},
                {{"1", "VCC", PinType::k_PowerIn},
                 {"2", "OUT", PinType::k_Output},
                 {"3", "IN", PinType::k_Input},
                 {"4", "GND", PinType::k_PowerIn}}};
}

// R1 pulls U1's output up; R2 and R3 divide it to the input. Every pin is on a net.
//   VCC: R1.1 U1.1    OUT: R1.2 R2.1 U1.2    IN: R2.2 R3.1 U1.3    GND: R3.2 U1.4
inline Design ThreeResistorsAndAChip()
{
    return Design{{Resistor("R1"), Resistor("R2"), Resistor("R3"), Chip()},
                  {{"VCC", {P("R1", "1"), P("U1", "1")}},
                   {"OUT", {P("R1", "2"), P("R2", "1"), P("U1", "2")}},
                   {"IN", {P("R2", "2"), P("R3", "1"), P("U1", "3")}},
                   {"GND", {P("R3", "2"), P("U1", "4")}}},
                  {},
                  {}};
}

// The netlist of `design`'s parts joined by `nets` instead of its own.
inline Netlist WithNets(Design design, std::vector<Net> nets)
{
    design.nets = std::move(nets);
    return MakeNetlist(design);
}

} // namespace perfboard::schematic::test_support
