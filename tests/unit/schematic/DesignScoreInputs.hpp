// The KiCad-free runner's inputs (M8b2-T3, T2.6 rule 10; moved out of DesignScoreTest.cpp for its length,
// M8b2-T6a-2, BACKLOG B871): the engineers' own counts (T2.2's two tables), the design folders' transactions
// planned and drawn as the worker's session does with no KiCad, and Q98's list of signal nets. Used by
// DesignScoreTest.cpp only.
#pragma once

#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicPlanner.hpp"
#include "perfboard/schematic/TransactionJson.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::schematic::test_support {

// An engineer's sheet's counts from the spike (results.json, S1's script, the group rule's third form), in
// the order labels, signal nets, crossings, piece wire and half-perimeter (100 nm), small parts with a group,
// in their group, with no group, signal pins, wired signal pins. T2.2's two tables print these rounded.
inline ReadabilityCounts Engineer(const std::array<std::int64_t, 10>& n)
{
    ReadabilityCounts counts;
    counts.labels = n[0];
    counts.signalNets = n[1];
    counts.crossings = n[2];
    counts.pieceWire = n[3];
    counts.halfPerimeter = n[4];
    counts.smallWithGroup = n[5];
    counts.smallInGroup = n[6];
    counts.smallNoGroup = n[7];
    counts.signalPins = n[8];
    counts.wiredSignalPins = n[9];
    counts.hasGroups = true;
    counts.hasNetToWire = true;
    return counts;
}

inline const std::map<std::string, ReadabilityCounts>& EngineersOwn()
{
    static const std::map<std::string, ReadabilityCounts> own = [] {
        std::map<std::string, ReadabilityCounts> sheets{
            {"nRF54L15", Engineer({65, 35, 0, 3'136'900, 2'984'500, 16, 12, 1, 58, 25})},
            {"nPM1300", Engineer({19, 12, 0, 2'832'100, 2'832'100, 12, 10, 0, 17, 10})},
            {"Debugger", Engineer({31, 23, 4, 6'070'600, 5'473'700, 24, 21, 0, 53, 34})},
            {"recovery_usb", Engineer({50, 46, 42, 23'609'300, 21'209'000, 43, 20, 0, 117, 106})},
            {"sfp", Engineer({22, 24, 11, 7'340'600, 5'689'600, 32, 8, 0, 57, 48})},
            // No page of its project: out of exit check 1's second half by the lead's call (the plan's
            // "M8b2-T3: the lead's calls"); kept here so the runner still shows its verdicts.
            {"level_shifter_x8", Engineer({16, 16, 0, 889'000, 812'800, 4, 4, 0, 16, 0})},
            {"rp2040", Engineer({68, 44, 6, 4'381'500, 2'667'000, 21, 13, 0, 66, 20})},
            {"ecc83-pp", Engineer({0, 8, 1, 2'844'800, 2'679'700, 6, 5, 0, 22, 22})},
            {"channel_strip", Engineer({1, 20, 4, 5'778'500, 4'406'900, 23, 13, 1, 56, 53})},
            {"multichannel_mixer", Engineer({0, 5, 2, 2'984'500, 1'498'600, 7, 7, 0, 15, 14})},
            {"complex_hierarchy", Engineer({1, 4, 0, 1'358'900, 1'066'800, 6, 6, 1, 8, 8})},
            {"ampli_ht", Engineer({4, 22, 1, 6'261'100, 5'499'100, 16, 10, 10, 58, 55})},
            {"CM5_MINIMA_3", Engineer({7, 6, 1, 2'590'800, 1'447'800, 6, 1, 12, 10, 6})}};
        // The beacon-like design is cut from two sheets: its engineer's own is both counted together (T2.2).
        sheets.emplace("beacon-like", AddCounts(sheets.at("nRF54L15"), sheets.at("nPM1300")));
        return sheets;
    }();
    return own;
}

// Exit check 1's second half: the 10 other designs (the lead's call leaves `level_shifter_x8` out).
inline constexpr std::array<std::string_view, 10> k_secondHalfDesigns{
    "CM5_MINIMA_3", "Debugger",           "ampli_ht", "channel_strip", "complex_hierarchy",
    "ecc83-pp",     "multichannel_mixer", "nPM1300",  "nRF54L15",      "sfp"};

struct Drawn
{
    Design design;
    SchematicLayout layout;
    SymbolTexts texts;
    int accepted = 0;
    int refused = 0;   // transactions the planner refused
    int unchanged = 0; // transactions accepted with nothing to change (no refusal)
    // M8b2-T7: transactions the step-by-step drawing refused SHEET_FULL: the design goes on with them, not in
    // the step's layout, so the tidy layout of the whole design is still judged; the step-by-step score is
    // then shown with this count beside it.
    int stepRefused = 0;
    std::vector<std::string> stepRefusals; // their codes and messages
    std::vector<double> stepMs;            // each transaction's step-by-step drawing (shown, B879)
};

// M8b2-T8e (B922): the transactions of a design folder the step-by-step drawing refuses, as measured (every
// other design: none). The worker's tidy check counts the same refusals (KnownTransactions, with the
// planner's) and checks its drawing equals this runner's byte for byte; a design that refuses more or fewer
// fails here. IO: C1.1's power symbol, whose stub's end lies under the Value text of J1.4's power symbol, a
// pin with a PWR_FLAG that rule 5d does not move (B920).
inline std::int32_t KnownStepRefusals(const std::string_view design)
{
    return design == "IO" ? 1 : 0;
}

// The symbol texts the plan's new parts bring, kept by library name.
inline void KeepTexts(const SchematicPlan& plan, SymbolTexts& texts)
{
    for (const SchChange& change : plan.changes) {
        if (const auto* add = std::get_if<AddSymbol>(&change.op)) {
            texts[add->symbolLibId] = add->symbolText;
        }
    }
}

// Plans and draws every transaction of the file, as the worker's session does with no KiCad.
inline Drawn DrawDesign(const std::filesystem::path& transactions)
{
    Drawn drawn;
    std::ifstream in(transactions);
    std::uint64_t revision = 0;
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line.front() == '#') {
            continue;
        }
        auto request = ReadRequestJson(line);
        if (std::holds_alternative<std::string>(request)) {
            ADD_FAILURE() << transactions << ": " << std::get<std::string>(request);
            continue;
        }
        const auto* transaction = std::get_if<SchematicTransaction>(&std::get<SchematicRequest>(request));
        if (transaction == nullptr) {
            continue;
        }
        const SymbolSource source = [&drawn](const std::string& libId) -> std::optional<std::string> {
            const auto found = drawn.texts.find(libId);
            return found == drawn.texts.end() ? std::nullopt : std::optional<std::string>(found->second);
        };
        SchematicPlan plan = PlanSchematicTransaction(*transaction, drawn.design, revision, source);
        if (plan.transactionError) {
            ++drawn.refused;
            continue;
        }
        if (!plan.HasChanges()) {
            const bool isRefused = std::ranges::any_of(plan.results, [](const SchOpResult& result) {
                return result.status != SchOpResult::Status::k_Ok;
            });
            ++(isRefused ? drawn.refused : drawn.unchanged);
            continue;
        }
        const auto start = std::chrono::steady_clock::now();
        DrawResult result = DrawTransaction(drawn.layout, plan, drawn.texts);
        drawn.stepMs.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        const SchErrorInfo refusal = result.refusal.value_or(SchErrorInfo{});
        if (result.refusal.has_value() && refusal.code != draw_error_code::k_sheetFull) {
            ++drawn.refused; // a part the drawing can't draw at all (DRAWING_OVERLAP, ...): not in the design
            continue;
        }
        if (result.refusal) {
            ++drawn.stepRefused;
            drawn.stepRefusals.push_back(
                std::format("{}: {}", result.refusal->code, result.refusal->message));
        }
        KeepTexts(plan, drawn.texts);
        drawn.design = std::move(plan.designAfter);
        if (!result.refusal.has_value()) {
            drawn.layout = std::move(result.layoutAfter);
        }
        ++revision;
        ++drawn.accepted;
    }
    return drawn;
}

// Q98's list from nets.tsv (demo_net, our_net, demo_pins, kept_pins): the kept pins of every net with 2 or
// more pins in the engineer's project. The same rule writes signal-nets.txt for the worker
// (scripts/sch-readability.py, signal_net_pins); the runner reads nets.tsv because the beacon-like design's
// folder in the repo has no list file, and both come from the one column.
inline std::set<PinRef> SignalNetPins(const std::filesystem::path& netsTsv)
{
    std::set<PinRef> pins;
    std::ifstream in(netsTsv);
    if (!in) {
        ADD_FAILURE() << "no nets.tsv: " << netsTsv;
        return pins;
    }
    std::string line;
    std::getline(in, line); // the header
    while (std::getline(in, line)) {
        std::vector<std::string> columns;
        std::istringstream row(line);
        for (std::string column; std::getline(row, column, '\t');) {
            columns.push_back(column);
        }
        if (columns.size() < 4 || std::stoi(columns[2]) < 2) {
            continue;
        }
        std::istringstream kept(columns[3]);
        for (std::string pin; kept >> pin;) {
            const std::size_t dot = pin.rfind('.');
            pins.insert(PinRef{pin.substr(0, dot), pin.substr(dot + 1)});
        }
    }
    return pins;
}

} // namespace perfboard::schematic::test_support
