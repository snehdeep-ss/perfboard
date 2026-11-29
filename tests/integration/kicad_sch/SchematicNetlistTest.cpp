// M8b-T3: KiCad's netlist of a loaded schematic read into our design (kicad_sch/SchematicNetlist.hpp). The
// expected numbers and nets are kicad-cli's: `kicad-cli sch export netlist --format kicadsexpr` from our
// KiCad pin, on a copy with no footprint table (the M8b spike's reference,
// docs/research/schematic-headless-spike.md, L2): the parts are its (comp) entries, the joined nets its nets
// of two pins or more.

#include "perfboard/kicad_sch/SchematicNetlist.hpp"

#include "DemoProject.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/Digest.hpp"
#include "perfboard/schematic/Netlist.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <ostream>
#include <string>
#include <vector>

namespace perfboard::test_schematics {
namespace {

using kicad_sch::SchematicLoader;

struct Expected
{
    const char* folder;
    const char* rootSheet;
    std::size_t parts;
    std::size_t joinedNets; // nets of two pins or more
    const char* netName;    // one net, exactly
    std::vector<std::string> netPins;
};

void PrintTo(const Expected& expected, std::ostream* out)
{
    *out << expected.rootSheet;
}

std::vector<std::string> PinTexts(const schematic::NetlistNet& net)
{
    std::vector<std::string> pins;
    pins.reserve(net.pins.size());
    for (const schematic::PinRef& pin : net.pins) {
        pins.push_back(pin.ToText());
    }
    return pins;
}

class SchematicNetlistTest : public ::testing::TestWithParam<Expected>
{
};

TEST_P(SchematicNetlistTest, PartsAndNetsAreKicadClis)
{
    const Expected& expected = GetParam();
    const DemoProject demo(expected.folder);
    SchematicLoader loader(demo.GetFolderConst() / expected.rootSheet);
    const schematic::Design design = kicad_sch::ReadDesign(loader.GetSchematic());
    const schematic::Netlist netlist = schematic::MakeNetlist(design);

    EXPECT_EQ(design.parts.size(), expected.parts);
    const auto joined =
        std::ranges::count_if(netlist.nets, [](const auto& net) { return net.pins.size() >= 2; });
    EXPECT_EQ(static_cast<std::size_t>(joined), expected.joinedNets);
    const auto net =
        std::ranges::find(netlist.nets, std::string(expected.netName), &schematic::NetlistNet::name);
    ASSERT_NE(net, netlist.nets.end()) << "no net " << expected.netName;
    EXPECT_EQ(PinTexts(*net), expected.netPins);
}

// The same file gives the same netlist and the same design digest in every load.
TEST_P(SchematicNetlistTest, TwoLoadsGiveTheSameNetlist)
{
    const DemoProject demo(GetParam().folder);
    std::vector<std::string> texts;
    std::vector<std::uint64_t> digests;
    for (int load = 0; load < 2; ++load) {
        SchematicLoader loader(demo.GetFolderConst() / GetParam().rootSheet);
        const schematic::Design design = kicad_sch::ReadDesign(loader.GetSchematic());
        texts.push_back(schematic::ToCanonicalText(schematic::MakeNetlist(design)));
        digests.push_back(schematic::Digest(design));
    }
    EXPECT_EQ(texts[0], texts[1]);
    EXPECT_EQ(digests[0], digests[1]);
}

INSTANTIATE_TEST_SUITE_P(Demos, SchematicNetlistTest,
                         ::testing::Values(Expected{"ecc83",
                                                    "ecc83-pp.kicad_sch",
                                                    15,
                                                    9,
                                                    "GND",
                                                    {"C1.2", "P1.1", "P2.2", "P3.2", "R2.2", "R3.2", "R4.2"}},
                                           Expected{"multichannel",
                                                    "multichannel_mixer.kicad_sch",
                                                    114,
                                                    79,
                                                    "/CH1/OUT",
                                                    {"C13.2", "C22.2", "C31.2", "C40.2", "IC1.2", "R3.1"}},
                                           Expected{"complex_hierarchy",
                                                    "complex_hierarchy.kicad_sch",
                                                    68,
                                                    50,
                                                    "+12V",
                                                    {"C104.1", "D101.1", "U101.3", "U201.8", "U301.8"}}),
                         [](const ::testing::TestParamInfo<Expected>& param) {
                             std::string name = param.param.folder;
                             std::erase(name, '_');
                             return name;
                         });

} // namespace
} // namespace perfboard::test_schematics
