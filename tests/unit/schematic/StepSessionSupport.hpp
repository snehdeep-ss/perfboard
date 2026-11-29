// A KiCad-free session of the step-by-step drawing (M8b2-T7): transactions as the worker reads them (JSON
// lines), planned and drawn one after another as kicad_sch's TransactionRunner does, with the symbol texts it
// keeps (and, since M8b2-T8, the re-layout op); and the checks of T7's promises on each step: no old part
// moves, every item of an unchanged net stays byte for byte, the drawing is legal (CheckLayout, H1, the
// KiCad-like joins).
#pragma once

#include "LayoutJoins.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicPlanner.hpp"
#include "perfboard/schematic/SchematicRelayout.hpp"
#include "perfboard/schematic/TidyLayout.hpp"
#include "perfboard/schematic/TidyParts.hpp"
#include "perfboard/schematic/TransactionJson.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::schematic::test_support {

class StepSession
{
public:
    // Plans and draws one transaction line; keeps it when the planner and the drawing accept a change. The
    // plan's refusal (an invalid change) or the drawing's.
    struct Outcome
    {
        SchematicPlan plan;
        DrawResult drawn;
        bool isKept = false;
    };
    Outcome Apply(const std::string& line)
    {
        Outcome outcome;
        auto read = ReadTransactionJson(line);
        if (auto* reason = std::get_if<std::string>(&read)) {
            ADD_FAILURE() << "the line does not read: " << *reason << "\n" << line;
            return outcome;
        }
        const SymbolSource source = [this](const std::string& libId) -> std::optional<std::string> {
            const auto found = m_texts.find(libId);
            return found == m_texts.end() ? std::nullopt : std::optional<std::string>(found->second);
        };
        outcome.plan =
            PlanSchematicTransaction(std::get<SchematicTransaction>(read), m_design, m_revision, source);
        if (outcome.plan.transactionError || !outcome.plan.HasChanges()) {
            return outcome;
        }
        outcome.drawn = DrawTransaction(m_layout, outcome.plan, m_texts);
        if (outcome.drawn.refusal) {
            return outcome;
        }
        for (const SchChange& change : outcome.plan.changes) {
            if (const auto* add = std::get_if<AddSymbol>(&change.op)) {
                m_texts[add->symbolLibId] = add->symbolText;
            }
        }
        m_design = outcome.plan.designAfter;
        m_layout = outcome.drawn.layoutAfter;
        ++m_revision;
        outcome.isKept = true;
        return outcome;
    }

    // M8b2-T8: the re-layout op on the session (RelayoutSheets), kept when it is not refused, as one revision
    // (the worker's session journals it as a `layout` entry).
    Relayout Tidy(const std::vector<std::string>& sheets)
    {
        Relayout relayout = RelayoutSheets(m_layout, m_design, m_texts, sheets);
        if (!relayout.drawn.refusal) {
            m_layout = relayout.drawn.layoutAfter;
            ++m_revision;
        }
        return relayout;
    }

    // M8b2-T8c's fair run (B914): `plan`'s change with its touched `pages` laid out at once on the design
    // after (RelayoutSheets), worked out on the session as it is; nothing is kept (TakeAtOnce keeps it).
    [[nodiscard]] Relayout LayOutAtOnce(const SchematicPlan& plan,
                                        const std::vector<std::string>& pages) const
    {
        return RelayoutSheets(m_layout, plan.designAfter, TextsWith(plan), pages);
    }
    // LayOutAtOnce's drawing kept as one revision (it is not refused).
    void TakeAtOnce(const SchematicPlan& plan, const Relayout& atOnce)
    {
        m_texts = TextsWith(plan);
        m_design = plan.designAfter;
        m_layout = atOnce.drawn.layoutAfter;
        ++m_revision;
    }

    // The symbol texts the session would keep after `plan` (its new symbols' texts added), for a refused one.
    [[nodiscard]] SymbolTexts TextsWith(const SchematicPlan& plan) const
    {
        SymbolTexts texts = m_texts;
        for (const SchChange& change : plan.changes) {
            if (const auto* add = std::get_if<AddSymbol>(&change.op)) {
                texts[add->symbolLibId] = add->symbolText;
            }
        }
        return texts;
    }

    [[nodiscard]] const Design& GetDesignConst() const { return m_design; }
    [[nodiscard]] const SchematicLayout& GetLayoutConst() const { return m_layout; }
    [[nodiscard]] const SymbolTexts& GetTextsConst() const { return m_texts; }
    [[nodiscard]] std::uint64_t GetRevision() const { return m_revision; }

private:
    Design m_design;
    SchematicLayout m_layout;
    SymbolTexts m_texts;
    std::uint64_t m_revision = 0;
};

// The transaction lines of a design folder's transactions.jsonl (blank and # lines left out).
inline std::vector<std::string> TransactionLines(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.front() != '#') {
            lines.push_back(line);
        }
    }
    return lines;
}

// Every page of the design: the root page and each sheet.
inline std::vector<std::string> PagesOf(const Design& design)
{
    std::vector<std::string> pages{""};
    for (const Sheet& sheet : design.sheets) {
        pages.push_back(sheet.name);
    }
    return pages;
}

// T7's promise 2 on every page: 0 findings of CheckLayout, 0 H1 overlaps by the layout's boxes, 0 problems of
// the KiCad-like joins. The problems, each named with `where`.
inline std::vector<std::string> LegalityProblems(const SchematicLayout& layout, const Design& design,
                                                 const SymbolTexts& texts, const std::string& where)
{
    std::vector<std::string> problems;
    const std::vector<std::string> pages = PagesOf(design);
    for (const DrawingProblem& problem : CheckLayout(layout, design, texts, pages)) {
        problems.push_back(std::format("{}: {}: {}", where, problem.kind, problem.text));
    }
    for (const std::string& page : pages) {
        if (const std::int32_t overlaps = CountOverlaps(layout, design, texts, page); overlaps != 0) {
            problems.push_back(std::format(R"({}: {} H1 overlaps on page "{}")", where, overlaps, page));
        }
        for (const std::string& join : CheckLayoutJoins(layout, design, texts, page)) {
            problems.push_back(std::format("{}: {}", where, join));
        }
    }
    return problems;
}

// The nets of `after` that are not changed by T2.11 rule 5 (the same name and pins before, no pin of a part
// gone): their items must stay byte for byte.
inline std::set<std::string> UnchangedNets(const Design& before, const Design& after,
                                           const std::set<std::string>& gone)
{
    std::set<std::pair<std::string, std::vector<PinRef>>> old;
    for (const Net& net : before.nets) {
        old.emplace(net.name, net.pins);
    }
    std::set<std::string> nets;
    for (const Net& net : after.nets) {
        const bool hasGonePin =
            std::ranges::any_of(net.pins, [&gone](const PinRef& pin) { return gone.contains(pin.refdes); });
        if (old.contains({net.name, net.pins}) && !hasGonePin) {
            nets.insert(net.name);
        }
    }
    return nets;
}

// The parts a transaction takes off the page: removed, or their reference given again to a new part.
inline std::set<std::string> GoneParts(const SchematicLayout& before, const SchematicPlan& plan)
{
    std::set<std::string> gone;
    for (const SchChange& change : plan.changes) {
        if (std::holds_alternative<AddSymbol>(change.op)) {
            gone.insert(change.reference);
        }
    }
    for (const PartPlacement& part : before.parts) {
        if (std::ranges::find(plan.designAfter.parts, part.refdes, &Part::refdes) ==
            plan.designAfter.parts.end()) {
            gone.insert(part.refdes);
        }
    }
    return gone;
}

// What of the page before must stay byte for byte (T2.11 rules 1 and 5, and the lead's decision of
// 2026-11-27 on a power net that stays one): the nets whose items stay, the pins whose own items stay (power
// symbol, PWR_FLAG, no-connect mark, their Value fields), and the PWR_FLAGs the design after no longer asks
// for (a new part feeds their net: the one item of an old pin that may go, with its net's junction).
struct KeptOfStep
{
    std::set<std::string> gone;
    std::set<std::string> nets;
    std::set<PinRef> pins;
    std::set<PinRef> flagsNoLongerNeeded;
    std::set<std::string> flagNets;  // their nets: their wires may be put in KiCad's form again
    std::set<std::string> fieldsSet; // parts a SetFields names: their fields may be placed again
    // M8b2-T8c (T2.11 rule 5c): the pins whose lone label the step drew again at a part's side, by (sheet,
    // pin), and each such label's (sheet, net, point) before (its stub ends there): the label and its stub
    // may stand elsewhere (B918 item 2: keyed by the page too).
    std::set<std::pair<std::string, PinRef>> redrawnLabelPins;
    std::set<std::tuple<std::string, std::string, PointNm>> redrawnLabelEnds;
};

// M8b2-T8c: the labels and stubs of `before` that a step's answer says it drew again (T2.11 rule 5c).
inline void AddRedrawnLabels(const SchematicLayout& before, const std::vector<LabelsRedrawn>& redrawn,
                             KeptOfStep& kept)
{
    for (const LabelsRedrawn& side : redrawn) {
        for (const std::string& pin : side.pins) {
            kept.redrawnLabelPins.emplace(side.sheet, PinRef{side.refdes, pin});
        }
    }
    for (const DrawnItem& item : before.items) {
        const bool isLabel = item.kind == DrawnKind::k_LocalLabel || item.kind == DrawnKind::k_GlobalLabel;
        if (isLabel && kept.redrawnLabelPins.contains({item.sheet, PinRef{item.owner, item.pin}})) {
            kept.redrawnLabelEnds.emplace(item.sheet, item.text, item.aNm);
        }
    }
}

inline KeptOfStep KeptOf(const SchematicLayout& before, const SchematicPlan& plan,
                         const std::vector<LabelsRedrawn>& redrawn)
{
    KeptOfStep kept;
    AddRedrawnLabels(before, redrawn, kept);
    kept.gone = GoneParts(before, plan);
    kept.nets = UnchangedNets(plan.designBefore, plan.designAfter, kept.gone);
    const tidy_detail::NetFacts factsBefore = tidy_detail::FactsOfDesign(plan.designBefore);
    const tidy_detail::NetFacts factsAfter = tidy_detail::FactsOfDesign(plan.designAfter);
    // A power net under the same name whose pins changed without a removed part ("pruned" with nothing taken
    // away) keeps its items too.
    for (const Net& net : plan.designBefore.nets) {
        const bool hadGonePin = std::ranges::any_of(
            net.pins, [&kept](const PinRef& pin) { return kept.gone.contains(pin.refdes); });
        const bool isStill =
            std::ranges::find(plan.designAfter.nets, net.name, &Net::name) != plan.designAfter.nets.end();
        if (isStill && !hadGonePin && factsBefore.powerNets.contains(net.name) &&
            factsAfter.powerNets.contains(net.name)) {
            kept.nets.insert(net.name);
        }
    }
    for (const auto& [pin, net] : factsBefore.netOf) {
        const auto after = factsAfter.netOf.find(pin);
        const bool isSameMark = factsBefore.noConnects.contains(pin) == factsAfter.noConnects.contains(pin);
        if (!kept.gone.contains(pin.refdes) && after != factsAfter.netOf.end() && after->second == net &&
            isSameMark && kept.nets.contains(net)) {
            kept.pins.insert(pin);
        }
    }
    for (const PinRef& pin : factsBefore.noConnects) {
        if (!kept.gone.contains(pin.refdes) && factsAfter.noConnects.contains(pin)) {
            kept.pins.insert(pin);
        }
    }
    for (const PinRef& pin : factsBefore.flagPins) {
        if (!factsAfter.flagPins.contains(pin)) {
            kept.flagsNoLongerNeeded.insert(pin);
        }
    }
    for (const DrawnItem& item : before.items) {
        if (item.kind == DrawnKind::k_PwrFlag && kept.flagsNoLongerNeeded.contains({item.owner, item.pin})) {
            kept.flagNets.insert(item.text);
        }
    }
    for (const SchChange& change : plan.changes) {
        if (const auto* fields = std::get_if<SetFields>(&change.op)) {
            kept.fieldsSet.insert(fields->symbol);
        }
    }
    return kept;
}

// The pin an old item belongs to as its own (a power symbol, PWR_FLAG or no-connect mark at a part's pin, or
// their Value fields, "power 3" / "flag 3"); nullopt for every other item.
inline std::optional<PinRef> OwnPinOf(const DrawnItem& item)
{
    switch (item.kind) {
    case DrawnKind::k_PowerSymbol:
    case DrawnKind::k_PwrFlag:
    case DrawnKind::k_NoConnect:
        return PinRef{item.owner, item.pin};
    case DrawnKind::k_Field:
        for (const std::string_view prefix : {"power ", "flag "}) {
            if (item.pin.starts_with(prefix)) {
                return PinRef{item.owner, item.pin.substr(prefix.size())};
            }
        }
        return std::nullopt;
    default:
        return std::nullopt;
    }
}

// Whether an old item must be in the layout after, byte for byte (MovedOldItems' rules).
inline bool MustStay(const DrawnItem& item, const KeptOfStep& kept, const Design& after)
{
    if (const std::optional<PinRef> ownPin = OwnPinOf(item)) {
        const bool isFlag = item.kind == DrawnKind::k_PwrFlag || item.pin.starts_with("flag ");
        return kept.pins.contains(*ownPin) && !(isFlag && kept.flagsNoLongerNeeded.contains(*ownPin));
    }
    switch (item.kind) {
    case DrawnKind::k_Symbol:
    case DrawnKind::k_Title:
        return !kept.gone.contains(item.owner);
    case DrawnKind::k_Field:
        return !kept.gone.contains(item.owner) && !kept.fieldsSet.contains(item.owner);
    case DrawnKind::k_SheetSymbol:
        return std::ranges::find(after.sheets, item.owner, &Sheet::name) != after.sheets.end();
    case DrawnKind::k_Wire:
    case DrawnKind::k_Junction:
        return kept.nets.contains(item.text) && !kept.flagNets.contains(item.text) &&
               !kept.gone.contains(item.owner) &&
               !kept.redrawnLabelEnds.contains({item.sheet, item.text, item.aNm}) &&
               (item.kind != DrawnKind::k_Wire ||
                !kept.redrawnLabelEnds.contains({item.sheet, item.text, item.bNm}));
    case DrawnKind::k_LocalLabel:
    case DrawnKind::k_GlobalLabel:
        return kept.nets.contains(item.text) && !kept.gone.contains(item.owner) &&
               !kept.redrawnLabelPins.contains({item.sheet, PinRef{item.owner, item.pin}});
    default:
        return false;
    }
}

// T7's promise 1 (exit check 4): every part drawn before that is still in the design (and was not given its
// reference again) has the same place and turn, the same symbols, fields and title; every sheet symbol stays;
// every wire, junction and label of a net that keeps its items (KeptOf) is there with the same bytes; every
// power symbol, PWR_FLAG, no-connect mark and their Value fields of a pin that is not drawn again stays (a
// part a SetFields names may show other fields; a PWR_FLAG no longer needed may go, and with it its net's
// wires may be put in KiCad's form again; M8b2-T8c: the lone labels and stubs of a part's side the answer
// says were drawn again, `redrawn`, T2.11 rule 5c). The differences, named with `where`.
inline std::vector<std::string> MovedOldItems(const SchematicLayout& before, const SchematicLayout& after,
                                              const SchematicPlan& plan, const std::string& where,
                                              const std::vector<LabelsRedrawn>& redrawn = {})
{
    const KeptOfStep kept = KeptOf(before, plan, redrawn);
    std::vector<std::string> moved;
    for (const PartPlacement& part : before.parts) {
        if (!kept.gone.contains(part.refdes) && std::ranges::find(after.parts, part) == after.parts.end()) {
            moved.push_back(std::format("{}: part {} moved or turned", where, part.refdes));
        }
    }
    for (const SheetPlacement& sheet : before.sheets) {
        const bool isStill = std::ranges::find(plan.designAfter.sheets, sheet.name, &Sheet::name) !=
                             plan.designAfter.sheets.end();
        if (isStill && std::ranges::find(after.sheets, sheet) == after.sheets.end()) {
            moved.push_back(std::format("{}: sheet symbol {} moved", where, sheet.name));
        }
    }
    for (const DrawnItem& item : before.items) {
        if (MustStay(item, kept, plan.designAfter) &&
            std::ranges::find(after.items, item) == after.items.end()) {
            moved.push_back(std::format("{}: {} of {} {}.{} on \"{}\" changed or gone", where,
                                        ToString(item.kind), item.text, item.owner, item.pin, item.sheet));
        }
    }
    return moved;
}

} // namespace perfboard::schematic::test_support
