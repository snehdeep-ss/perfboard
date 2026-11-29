#include "TidyDrawingSupport.hpp"

#include "DrawingSupport.hpp"
#include "perfboard/schematic/DrawnGeometry.hpp"
#include "perfboard/schematic/SchematicPlanner.hpp"
#include "perfboard/schematic/TidyLayout.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <optional>
#include <tuple>
#include <utility>
#include <variant>

namespace perfboard::test_schematics {

namespace {

using schematic::DrawEdit;
using schematic::DrawnItem;
using schematic::DrawnKind;
using schematic::PointNm;

std::map<schematic::PinRef, std::string> NetOfPin(const schematic::Design& design)
{
    std::map<schematic::PinRef, std::string> netOf;
    for (const schematic::Net& net : design.nets) {
        for (const schematic::PinRef& pin : net.pins) {
            netOf.emplace(pin, net.name);
        }
    }
    return netOf;
}

// A named net of the design other than `net`.
std::string OtherNet(const schematic::Design& design, const std::string& net)
{
    const auto other = std::ranges::find_if(design.nets, [&net](const schematic::Net& one) {
        return !one.name.empty() && one.name != net && !schematic::IsEngineNetName(one.name);
    });
    return other == design.nets.end() ? std::string("PLANTED") : other->name;
}

bool IsTaken(const schematic::SchematicLayout& layout, const std::string& sheet, const PointNm point)
{
    return std::ranges::any_of(layout.items, [&](const DrawnItem& item) {
        return item.sheet == sheet &&
               ((item.kind == DrawnKind::k_Wire && schematic::IsOnWire({item.aNm, item.bNm}, point)) ||
                item.aNm == point);
    });
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the page, then the net, as a DrawnItem holds them
DrawnItem Wire(const std::string& sheet, const std::string& net, const PointNm a, const PointNm b)
{
    DrawnItem wire;
    wire.kind = DrawnKind::k_Wire;
    wire.sheet = sheet;
    wire.text = net;
    wire.aNm = std::min(a, b, [](const PointNm x, const PointNm y) {
        return std::tie(x.yNm, x.xNm) < std::tie(y.yNm, y.xNm);
    });
    wire.bNm = wire.aNm == a ? b : a;
    return wire;
}

} // namespace

std::filesystem::path BeaconFolder()
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) / "tests/schematics/beacon-like";
}

std::vector<std::string> TransactionLines(const std::filesystem::path& folder)
{
    std::ifstream in(folder / "transactions.jsonl", std::ios::binary);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.front() != '#') {
            lines.push_back(line);
        }
    }
    return lines;
}

const std::map<std::string, RunCount>& KnownTransactions()
{
    static const std::map<std::string, RunCount> known{{"beacon-like", {11, 0}},
                                                       {"ampli_ht", {4, 0}},
                                                       {"Battery-Holder", {4, 1}},
                                                       {"channel_strip", {3, 0}},
                                                       {"CM5_MINIMA_3", {3, 0}},
                                                       {"complex_hierarchy", {4, 0}},
                                                       {"Debugger", {5, 0}},
                                                       {"ecc83-pp", {9, 0}},
                                                       {"interf_u", {8, 2}},
                                                       {"IO", {4, 2}},
                                                       {"level_shifter_x8", {2, 0}},
                                                       {"multichannel_mixer", {3, 0}},
                                                       {"nPM1300", {1, 0}},
                                                       {"nRF54L15", {4, 0}},
                                                       {"PCIe-M2", {2, 1}},
                                                       {"recovery_usb", {6, 0}},
                                                       {"rp2040", {4, 0}},
                                                       {"sfp", {3, 0}},
                                                       {"Solar-Module", {0, 2}},
                                                       {"sonde xilinx", {3, 2}},
                                                       {"xilinx", {3, 1}}};
    return known;
}

RunCount RunLines(kicad_sch::TransactionRunner& runner, const std::vector<std::string>& lines)
{
    RunCount count;
    for (const std::string& line : lines) {
        const schematic::TransactionReport report = runner.Run(Transaction(line));
        ++(report.isAccepted ? count.accepted : count.refused);
        if (report.refusal.has_value()) { // M8b2-T7: every refusal shown (the drawing's: SHEET_FULL only)
            const schematic::SchErrorInfo refusal = report.refusal.value_or(schematic::SchErrorInfo{});
            std::cout << "refused: " << refusal.code << ": " << refusal.message << "\n";
        }
    }
    count.isLikeKicadFree = schematic::ToLayoutText(runner.GetLayoutConst()) ==
                            schematic::ToLayoutText(StepLayoutWithoutKicad(lines));
    return count;
}

schematic::SchematicLayout StepLayoutWithoutKicad(const std::vector<std::string>& lines)
{
    schematic::Design design;
    schematic::SchematicLayout layout;
    schematic::SymbolTexts texts;
    std::uint64_t revision = 0;
    for (const std::string& line : lines) {
        const schematic::SymbolSource source =
            [&texts](const std::string& libId) -> std::optional<std::string> {
            const auto found = texts.find(libId);
            return found == texts.end() ? std::nullopt : std::optional<std::string>(found->second);
        };
        schematic::SchematicPlan plan =
            schematic::PlanSchematicTransaction(Transaction(line), design, revision, source);
        if (plan.transactionError || !plan.HasChanges()) {
            continue;
        }
        schematic::DrawResult drawn = schematic::DrawTransaction(layout, plan, texts);
        if (drawn.refusal) {
            continue;
        }
        for (const schematic::SchChange& change : plan.changes) {
            if (const auto* add = std::get_if<schematic::AddSymbol>(&change.op)) {
                texts[add->symbolLibId] = add->symbolText;
            }
        }
        design = std::move(plan.designAfter);
        layout = std::move(drawn.layoutAfter);
        ++revision;
    }
    return layout;
}

std::vector<std::string> PagesOf(const schematic::Design& design)
{
    std::vector<std::string> pages{""};
    for (const schematic::Sheet& sheet : design.sheets) {
        pages.push_back(sheet.name);
    }
    return pages;
}

schematic::DrawResult LayOutEveryPage(const kicad_sch::TransactionRunner& runner)
{
    return schematic::LayoutSheets(runner.GetLayoutConst(), runner.GetDesignConst(),
                                   runner.GetSymbolTextsConst(), PagesOf(runner.GetDesignConst()));
}

void PlantWireOverPinEnd(std::vector<DrawEdit>& edits, const schematic::SchematicLayout& laidOut,
                         const schematic::Design& design, const schematic::SymbolTexts& texts,
                         std::vector<std::string>& nets)
{
    const std::map<schematic::PinRef, std::string> netOf = NetOfPin(design);
    for (const DrawnItem& symbol : laidOut.items) {
        if (symbol.kind != DrawnKind::k_Symbol) {
            continue;
        }
        for (const schematic::DrawnPinEnd& end : schematic::LayoutPinEnds(symbol, design, texts)) {
            const auto net = netOf.find({symbol.owner, end.number});
            const auto own = std::ranges::find_if(laidOut.items, [&](const DrawnItem& item) {
                return item.kind == DrawnKind::k_Wire && item.sheet == symbol.sheet &&
                       (item.aNm == end.endNm || item.bNm == end.endNm);
            });
            if (net == netOf.end() || net->second.empty() || own == laidOut.items.end()) {
                continue;
            }
            const bool isOwnAlongX = own->aNm.yNm == own->bNm.yNm;
            const PointNm step =
                isOwnAlongX ? PointNm{0, schematic::k_gridNm} : PointNm{schematic::k_gridNm, 0};
            const PointNm before{end.endNm.xNm - step.xNm, end.endNm.yNm - step.yNm};
            const PointNm after{end.endNm.xNm + step.xNm, end.endNm.yNm + step.yNm};
            if (IsTaken(laidOut, symbol.sheet, before) || IsTaken(laidOut, symbol.sheet, after)) {
                continue;
            }
            const std::string other = OtherNet(design, net->second);
            edits.push_back(
                DrawEdit{DrawEdit::Action::k_Add, Wire(symbol.sheet, other, before, after), {}, {}});
            nets = {net->second, other};
            std::ranges::sort(nets);
            return;
        }
    }
    ADD_FAILURE() << "no pin end to plant a wire over";
}

void PlantWiresAlongEachOther(std::vector<DrawEdit>& edits, const schematic::Design& design,
                              std::vector<std::string>& nets)
{
    for (const DrawEdit& edit : edits) {
        const DrawnItem& wire = edit.item;
        const std::int64_t length =
            std::abs(wire.bNm.xNm - wire.aNm.xNm) + std::abs(wire.bNm.yNm - wire.aNm.yNm);
        if (edit.action != DrawEdit::Action::k_Add || wire.kind != DrawnKind::k_Wire ||
            length < 2 * schematic::k_gridNm) {
            continue;
        }
        const PointNm step =
            wire.aNm.yNm == wire.bNm.yNm ? PointNm{schematic::k_gridNm, 0} : PointNm{0, schematic::k_gridNm};
        const std::string other = OtherNet(design, wire.text);
        const DrawnItem along = Wire(wire.sheet, other, {wire.aNm.xNm + step.xNm, wire.aNm.yNm + step.yNm},
                                     {wire.bNm.xNm + step.xNm, wire.bNm.yNm + step.yNm});
        nets = {wire.text, other};
        std::ranges::sort(nets);
        edits.push_back(DrawEdit{DrawEdit::Action::k_Add, along, {}, {}});
        return;
    }
    ADD_FAILURE() << "no wire two steps long to plant another along";
}

void PlantWrongLocalName(std::vector<DrawEdit>& edits, const schematic::Design& design, std::string& net)
{
    for (const DrawEdit& edit : edits) {
        const DrawnItem& label = edit.item;
        const bool isNamed = std::ranges::any_of(design.nets, [&label](const schematic::Net& one) {
            return one.name == label.text && !schematic::IsEngineNetName(one.name);
        });
        if (edit.action == DrawEdit::Action::k_Add && label.kind == DrawnKind::k_LocalLabel && isNamed) {
            net = label.text;
            break;
        }
    }
    ASSERT_FALSE(net.empty()) << "no local label of a named net";
    for (DrawEdit& edit : edits) {
        if (edit.action == DrawEdit::Action::k_Add && edit.item.kind == DrawnKind::k_LocalLabel &&
            edit.item.text == net) {
            edit.item.text = net + "_WRONG";
        }
    }
}

} // namespace perfboard::test_schematics
