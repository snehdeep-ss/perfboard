// schematic KicadNetlist (M8b-T2): real netlists KiCad wrote (data/README.md) read into a Design. The counts
// were checked against the files apart from this reader: parts are the (comp) entries; pins are each part's
// libpart pins together with the pins its (node)s name; nets are the (net) entries less those of one
// no-connect pin.

#include "perfboard/schematic/KicadNetlist.hpp"

#include "SchematicTestSupport.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/schematic/Digest.hpp"
#include "perfboard/schematic/Validate.hpp"

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <gtest/gtest.h>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using perfboard::core::EngineException;
using perfboard::schematic::Design;
using perfboard::schematic::Field;
using perfboard::schematic::Net;
using perfboard::schematic::Part;
using perfboard::schematic::PinRef;
using perfboard::schematic::PinType;
using perfboard::schematic::ReadKicadNetlist;
using perfboard::schematic::Sheet;
using perfboard::schematic::Validate;
using perfboard::schematic::test_support::P;

std::string ReadData(const std::string& name)
{
    const std::ifstream file(std::string(PERFBOARD_SCHEMATIC_DATA_DIR) + "/" + name, std::ios::binary);
    EXPECT_TRUE(file.good()) << name;
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

std::size_t PinCount(const Design& design)
{
    std::size_t count = 0;
    for (const Part& part : design.parts) {
        count += part.pins.size();
    }
    return count;
}

Net NetNamed(const Design& design, const std::string& name)
{
    const auto net = std::ranges::find(design.nets, name, &Net::name);
    EXPECT_NE(net, design.nets.end()) << name;
    return *net;
}

Part PartNamed(const Design& design, const std::string& refdes)
{
    const auto part = std::ranges::find(design.parts, refdes, &Part::refdes);
    EXPECT_NE(part, design.parts.end()) << refdes;
    return *part;
}

std::string ErrorOf(const std::string_view text)
{
    try {
        static_cast<void>(ReadKicadNetlist(text));
    } catch (const EngineException& e) {
        return e.what();
    }
    return {};
}

TEST(KicadNetlistTest, NoConnects)
{
    const Design design = ReadKicadNetlist(ReadData("noconnects.net"));
    EXPECT_EQ(design.parts.size(), 1U);
    EXPECT_EQ(PinCount(design), 16U);
    EXPECT_EQ(design.nets.size(),
              13U); // 15 in the file; /VS and unconnected-(U1-CSD-Pad6) are no-connect marks
    EXPECT_EQ(design.noConnectPins, (std::vector<PinRef>{P("U1", "11"), P("U1", "6")}));
    EXPECT_EQ(NetNamed(design, "Net-(U1-COM)").pins, (std::vector<PinRef>{P("U1", "7"), P("U1", "9")}));
    EXPECT_EQ(design.sheets, (std::vector<Sheet>{{"/", ""}}));

    const Part& chip = design.parts.front();
    EXPECT_EQ(chip.refdes, "U1");
    EXPECT_EQ(chip.libId, "Amplifier_Audio:IR4301");
    EXPECT_EQ(chip.value, "IR4301");
    EXPECT_EQ(chip.footprint, "Package_DFN_QFN:Infineon_PQFN-22-15-4EP_6x5mm_P0.65mm");
    EXPECT_EQ(chip.sheet, "/");
    EXPECT_EQ(chip.datasheet,
              "https://www.infineon.com/dgdl/ir4301.pdf?fileId=5546d462533600a4015355d5fc691819");
    // From the libsource: this older file has no (description) of its own.
    EXPECT_EQ(chip.description,
              "PowIRaudio Integrated Analog Input Class D Audio Amplifier, 160W/4ohm, 80V, PQFN-22");
    // Its (property) entries are Sheetname, Sheetfile and two ki_* fields: no user field.
    EXPECT_TRUE(chip.fields.empty());
    EXPECT_EQ(chip.pins.front().number, "1");
    EXPECT_EQ(chip.pins.front().name, "VAA");
    EXPECT_EQ(chip.pins.front().type, PinType::k_PowerIn);
    const auto pin15 = std::ranges::find(chip.pins, "15", &perfboard::schematic::Pin::number);
    ASSERT_NE(pin15, chip.pins.end());
    EXPECT_EQ(pin15->type, PinType::k_NoConnect);
    EXPECT_TRUE(Validate(design).empty());
}

TEST(KicadNetlistTest, ComplexHierarchy)
{
    const Design design = ReadKicadNetlist(ReadData("complex_hierarchy.net"));
    EXPECT_EQ(design.parts.size(), 68U);
    EXPECT_EQ(PinCount(design), 164U);
    EXPECT_EQ(design.nets.size(), 50U); // 52 in the file, less U1.6 and U1.7's no-connect marks
    EXPECT_EQ(design.noConnectPins, (std::vector<PinRef>{P("U1", "6"), P("U1", "7")}));
    EXPECT_EQ(design.sheets,
              (std::vector<Sheet>{{"/", ""}, {"/ampli_ht_horizontal/", "/"}, {"/ampli_ht_vertical/", "/"}}));
    EXPECT_EQ(NetNamed(design, "-VAA").pins,
              (std::vector<PinRef>{P("C11", "2"), P("U1", "5"), P("U3", "4"), P("U4", "4")}));
    EXPECT_EQ(NetNamed(design, "/ampli_ht_vertical/PIEZO_OUT").pins,
              (std::vector<PinRef>{P("P3", "1"), P("R25", "1"), P("R5", "1")}));

    const Part opAmp = PartNamed(design, "U3");
    EXPECT_EQ(opAmp.libId, "complex_hierarchy_schlib:LM358N");
    EXPECT_EQ(opAmp.sheet, "/ampli_ht_vertical/");
    EXPECT_EQ(opAmp.value, "~"); // KiCad writes "~" for an empty value
    ASSERT_EQ(opAmp.pins.size(), 8U);
    EXPECT_EQ(opAmp.pins[3].name, "V-");
    EXPECT_EQ(opAmp.pins[3].type, PinType::k_PowerIn);
    EXPECT_TRUE(Validate(design).empty());
}

TEST(KicadNetlistTest, HierarchyWithNoConnects)
{
    const Design design = ReadKicadNetlist(ReadData("test_hier_no_connect.net"));
    EXPECT_EQ(design.parts.size(), 6U);
    EXPECT_EQ(PinCount(design), 14U);
    EXPECT_EQ(design.nets.size(), 8U);
    EXPECT_EQ(design.noConnectPins, (std::vector<PinRef>{P("U1", "1")}));
    EXPECT_EQ(design.sheets.size(), 4U);
    // A stacked group marked no-connect stays a net: both pins carry the mark, but they are joined.
    EXPECT_EQ(NetNamed(design, "/sub1/PIN").pins, (std::vector<PinRef>{P("U3", "1"), P("U3", "2")}));
    EXPECT_EQ(PartNamed(design, "U4").sheet, "/sub3/");
    EXPECT_TRUE(Validate(design).empty());
}

TEST(KicadNetlistTest, SameFileSameDigest)
{
    const std::string text = ReadData("complex_hierarchy.net");
    EXPECT_EQ(Digest(ReadKicadNetlist(text)), Digest(ReadKicadNetlist(text)));
    EXPECT_NE(Digest(ReadKicadNetlist(text)), Digest(ReadKicadNetlist(ReadData("noconnects.net"))));
}

TEST(KicadNetlistTest, BadInputsAreRefusedWithTheirLine)
{
    const std::string text = ReadData("noconnects.net");
    // Cut after line 50, inside the libpart's (pins on line 45; and cut in the middle of a string.
    std::size_t end = 0;
    for (int line = 0; line < 50; ++line) {
        end = text.find('\n', end) + 1;
    }
    EXPECT_EQ(ErrorOf(text.substr(0, end)),
              "KiCad netlist, line 51: the text ends inside a list opened on line 45");
    EXPECT_EQ(ErrorOf(text.substr(0, text.size() / 2)),
              "KiCad netlist, line 53: the text ends inside a string that starts here");
    EXPECT_EQ(ErrorOf("(exports (version \"E\"))"),
              "KiCad netlist, line 1: expected (export ...), found (exports ...)");
    EXPECT_EQ(ErrorOf("(export\n (components (comp (value \"1k\"))))"),
              "KiCad netlist, line 2: expected (ref \"...\") in (comp ...)");
    EXPECT_EQ(ErrorOf("(export (components) (nets (net (name \"A\")\n (node (ref \"R1\") (pin \"1\") "
                      "(pintype \"pasive\")))))"),
              "KiCad netlist, line 2: unknown pin type \"pasive\"");
    EXPECT_EQ(ErrorOf("(export (components) (nets (net (name \"A\") (node (ref \"R1\")))))"),
              "KiCad netlist, line 1: expected (pin \"...\") in (node ...)");
    EXPECT_EQ(ErrorOf("(export (version \"E\")\n (nets))"),
              "KiCad netlist, line 1: expected (components ...) in (export ...)");
    EXPECT_EQ(ErrorOf("(export (version \"E\")\n (components))"),
              "KiCad netlist, line 1: expected (nets ...) in (export ...)");
}

// One part written in the newer form (the comp's (fields ...), as netlist_exporter_xml.cpp near lines 255-283
// writes it at KiCad 137344c0) and in the older (property ...) form: both give the same Part.
constexpr std::string_view k_newerForm = R"x((export (version "E")
  (components
    (comp (ref "R1")
      (value "10k")
      (footprint "Resistor_SMD:R_0402_1005Metric")
      (datasheet "~")
      (description "Resistor")
      (fields
        (field (name "Datasheet") "~")
        (field (name "Description") "Resistor")
        (field (name "Footprint") "Resistor_SMD:R_0402_1005Metric")
        (field (name "MPN") "RC0402FR-0710KL"))
      (libsource (lib "Device") (part "R") (description "Resistor"))
      (property (name "MPN") (value "RC0402FR-0710KL"))
      (property (name "Sheetname") (value "Root"))
      (property (name "Sheetfile") (value "demo.kicad_sch"))
      (property (name "ki_keywords") (value "R res resistor"))
      (sheetpath (names "/") (tstamps "/"))
      (tstamps "6f0a6a7e-0000-0000-0000-000000000001")))
  (libparts
    (libpart (lib "Device") (part "R")
      (pins
        (pin (num "1") (name "") (type "passive")))))
  (nets
    (net (code "1") (name "/IN")
      (node (ref "R1") (pin "1") (pintype "passive")))
    (net (code "2") (name "/OUT")
      (node (ref "R1") (pin "2") (pinfunction "B_2") (pintype "passive")))))
)x";

constexpr std::string_view k_olderForm = R"x((export (version "E")
  (components
    (comp (ref "R1")
      (value "10k")
      (footprint "Resistor_SMD:R_0402_1005Metric")
      (datasheet "~")
      (libsource (lib "Device") (part "R") (description "Resistor"))
      (property (name "MPN") (value "RC0402FR-0710KL"))
      (property (name "Sheetname") (value "Root"))
      (property (name "Sheetfile") (value "demo.kicad_sch"))
      (property (name "ki_description") (value "Resistor"))
      (sheetpath (names "/") (tstamps "/"))
      (tstamps "6f0a6a7e-0000-0000-0000-000000000001")))
  (libparts
    (libpart (lib "Device") (part "R")
      (pins
        (pin (num "1") (name "") (type "passive")))))
  (nets
    (net (code "1") (name "/IN")
      (node (ref "R1") (pin "1") (pintype "passive")))
    (net (code "2") (name "/OUT")
      (node (ref "R1") (pin "2") (pinfunction "B") (pintype "passive")))))
)x";

TEST(KicadNetlistTest, NewerAndOlderFieldFormsGiveTheSamePart)
{
    const Design newer = ReadKicadNetlist(k_newerForm);
    const Design older = ReadKicadNetlist(k_olderForm);
    ASSERT_EQ(newer.parts.size(), 1U);
    EXPECT_EQ(newer.parts, older.parts);
    const Part& part = newer.parts.front();
    EXPECT_EQ(part.value, "10k");
    EXPECT_EQ(part.footprint, "Resistor_SMD:R_0402_1005Metric");
    EXPECT_EQ(part.datasheet, "~");
    EXPECT_EQ(part.description, "Resistor");
    EXPECT_EQ(part.fields, (std::vector<Field>{{"MPN", "RC0402FR-0710KL"}}));
    // Pin 2 is not in the libpart: it comes from its node, named from the pinfunction ("B_2" in the newer
    // writer's NAME_NUM form, "B" in the older one).
    ASSERT_EQ(part.pins.size(), 2U);
    EXPECT_EQ(part.pins[1].name, "B");
}

} // namespace
