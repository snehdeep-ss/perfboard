// Each net's layer limits (M7-T8, kicad::ReadRouting through LayerLimits) on tests/boards/layer-rules (ecc83
// with its own "disallow" rules): each net's track layers and vias as the board's rules say; the rule that
// names a place only named; a hand-made track or via breaking each rule Loom reads gives KiCad's own
// items_not_allowed under that rule's name, and copper that breaks none isn't flagged; and the read is quick
// on One-Air-Max. (Every other corpus board:
// RoutingReaderTest.)
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/LayerLimits.hpp"

#include "TestBoards.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/RoutingReader.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace {

using perfboard::core::Nm;
using perfboard::kicad::BoardEditor;
using perfboard::kicad::BoardInspector;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::ExistingTracks;
using perfboard::kicad::TrackData;
using perfboard::kicad::TrackKind;
using perfboard::model::RoutingFacts;

constexpr std::uint64_t k_front = 0b1;  // F.Cu
constexpr std::uint64_t k_both = 0b101; // F.Cu, B.Cu

BoardLoader LayerRules()
{
    return BoardLoader(perfboard::test_boards::FindTestBoard("layer-rules").path);
}

TEST(LayerLimitsTest, EachNetGetsWhatTheBoardsRulesSay)
{
    BoardLoader loaded = LayerRules();
    const perfboard::model::Board model = perfboard::kicad::BuildModel(loaded.GetBoard()).model;
    const RoutingFacts facts = perfboard::kicad::ReadRouting(loaded.GetBoard(), model);
    EXPECT_EQ(facts.rulesFile, perfboard::model::RulesFile::k_Read);
    EXPECT_EQ(facts.placeRules, std::vector<std::string>{"no_vias_inside_u1"});
    // The rules' nets; every other net: both layers, vias.
    const std::map<std::string, std::pair<std::uint64_t, bool>> limited{
        {"Net-(U1A-G)", {k_front, true}},                                   // u1a_gate_on_front_only
        {"GND", {k_both, false}},                                           // gnd_without_vias
        {"Net-(P4-P1)", {k_front, true}},                                   // output_class_on_front_only
        {"Net-(P4-PM)", {k_front, true}}, {"Net-(U1B-K)", {k_both, false}}, // u1b_cathode_without_holes
    };
    const auto& names = model.GetDesignConst().netNames;
    std::size_t matched = 0;
    for (std::size_t net = 0; net < names.size(); ++net) {
        const auto found = limited.find(names[net]);
        if (found != limited.end()) {
            ++matched;
        }
        const auto [layers, vias] = found != limited.end() ? found->second : std::pair{k_both, true};
        EXPECT_EQ(facts.netTrackLayers[net], layers) << names[net];
        EXPECT_EQ(facts.netCanHaveVias[net] != 0, vias) << names[net];
    }
    EXPECT_EQ(matched, limited.size()) << "a limited net isn't on the board";
}

// The IDs of the items an import created.
std::vector<std::string> CreatedIds(const perfboard::kicad::RoutingResult& imported)
{
    std::vector<std::string> ids;
    ids.reserve(imported.record.created.size());
    for (const perfboard::kicad::RoutingItem& item : imported.record.created) {
        ids.push_back(item.id);
    }
    return ids;
}

// Whether KiCad's DRC reports items_not_allowed on one of `ids`, naming `rule` (its message's detail); any
// rule if `rule` is empty.
bool IsFlagged(const BoardInspector::DrcResult& drc, const std::vector<std::string>& ids,
               const std::string& rule)
{
    return std::ranges::any_of(drc.violations, [&](const BoardInspector::DrcViolation& found) {
        // KiCad names one item in items_not_allowed: `items` holds just it (B441).
        return found.type == "items_not_allowed" &&
               std::ranges::any_of(found.items,
                                   [&ids](const BoardInspector::ViolationItem& item) {
                                       return std::ranges::find(ids, item.id) != ids.end();
                                   }) &&
               found.message.find(rule) != std::string::npos;
    });
}

// Hand-made copper just off the board, breaking each rule Loom reads: KiCad's full DRC reports
// items_not_allowed on it, naming the rule. Copper that breaks none (an F.Cu track on the front-only net, a
// via on a free net) isn't flagged. A via inside U1's courtyard is flagged under the place rule Loom leaves
// to the DRC.
TEST(LayerLimitsTest, KicadsDrcNamesEachReadRule)
{
    BoardLoader loaded = LayerRules();
    BoardEditor editor(loaded.GetBoard());
    const perfboard::model::Board model = perfboard::kicad::BuildModel(loaded.GetBoard()).model;
    const std::optional<perfboard::model::Box> outline = model.GetOutlineBox();
    ASSERT_TRUE(outline.has_value());
    const perfboard::model::Point corner = outline.value_or(perfboard::model::Box{}).min;
    // 5 mm above the board's top edge: away from its copper pours, which would give a via or track their net.
    const auto at = [&corner](const std::int64_t mm) {
        return perfboard::kicad::PointNm{corner.x + Nm(mm * 1'000'000), corner.y - Nm(5'000'000)};
    };
    const auto backSegment = [&at](const std::string& net, const std::int64_t mm) { // on B.Cu
        TrackData track;
        track.net = net;
        track.layer = track.endLayer = 2;
        track.start = at(mm);
        track.end = at(mm + 1);
        track.width = Nm{250'000};
        return track;
    };
    const auto via = [](const std::string& net, const perfboard::kicad::PointNm& where) {
        TrackData made;
        made.kind = TrackKind::k_Via;
        made.net = net;
        made.layer = 0;
        made.endLayer = 2;
        made.start = made.end = where;
        made.width = Nm{800'000};
        made.drill = Nm{400'000};
        return made;
    };
    const std::uint64_t loadHash = perfboard::kicad::ComputeBoardFingerprint(loaded.GetBoard()).hash;
    const std::vector<std::string> breaking =
        CreatedIds(editor.ImportTracks({backSegment("Net-(U1A-G)", 3), backSegment("Net-(P4-P1)", 7),
                                        via("GND", at(12)), via("Net-(U1B-K)", at(16))},
                                       loadHash, 1, ExistingTracks::k_Keep));
    TrackData frontSegment = backSegment("Net-(U1A-G)", 20);
    frontSegment.layer = frontSegment.endLayer = 0; // F.Cu: the net's open layer
    const std::vector<std::string> allowed = CreatedIds(
        editor.ImportTracks({frontSegment, via("Net-(P1-PM)", at(25))}, loadHash, 2, ExistingTracks::k_Keep));
    const auto u1 = model.FindPartsByRefdes("U1");
    ASSERT_EQ(u1.size(), 1U);
    const perfboard::model::Point inside = model.GetExactPoseConst({u1.front()}).anchor;
    const std::vector<std::string> placed = CreatedIds(
        editor.ImportTracks({via("Net-(P1-PM)", {inside.x, inside.y})}, loadHash, 3, ExistingTracks::k_Keep));
    const BoardInspector::DrcResult drc = BoardInspector(loaded.GetBoard()).RunFullDrc();
    for (const char* rule : {"u1a_gate_on_front_only", "output_class_on_front_only", "gnd_without_vias",
                             "u1b_cathode_without_holes"}) {
        EXPECT_TRUE(IsFlagged(drc, breaking, rule)) << rule;
    }
    EXPECT_FALSE(IsFlagged(drc, allowed, ""));
    EXPECT_TRUE(IsFlagged(drc, placed, "no_vias_inside_u1"));
}

// The plan's bar: the layer limits read in at most 20 ms on One-Air-Max (the best of 3, warm).
TEST(LayerLimitsTest, OneAirMaxReadsQuickly)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("One-Air-Max").path);
    const perfboard::model::Board model = perfboard::kicad::BuildModel(loaded.GetBoard()).model;
    const RoutingFacts facts = perfboard::kicad::ReadRouting(loaded.GetBoard(), model);
    double bestMs = 1e9;
    for (int run = 0; run < 3; ++run) {
        const auto start = std::chrono::steady_clock::now();
        const auto limits = perfboard::kicad::ReadLayerLimits(loaded.GetBoard(), model, facts);
        bestMs = std::min(
            bestMs,
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        EXPECT_EQ(limits.netTrackLayers, facts.netTrackLayers);
    }
    EXPECT_LE(bestMs, 20.0);
    RecordProperty("limits_ms", std::format("{:.2f}", bestMs));
}

} // namespace
