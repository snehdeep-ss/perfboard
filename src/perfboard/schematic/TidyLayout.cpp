// The readable drawing's entry, LayoutSheets, and its diff, DiffLayouts (M8b2-T6a-1). See TidyLayout.hpp.

#include "perfboard/schematic/TidyLayout.hpp"

#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/SchematicPage.hpp"
#include "perfboard/schematic/TidyPage.hpp"
#include "perfboard/schematic/TidyStep.hpp"
#include "perfboard/schematic/TidyWiring.hpp"
#include "perfboard/schematic/WiringChecks.hpp"

#include <algorithm>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <variant>

namespace perfboard::schematic {

namespace {

// How many of the checks' findings an INTERNAL refusal names.
constexpr std::size_t k_problemsNamed = 5;

struct PageAndSize
{
    tidy_detail::PageDrawing drawing;
    PageSize size = k_firstPage;
};

// Q103 a (T2.9 A1, A17): the page laid out on A3, and only when A3 refuses it SHEET_FULL on A2, then on A1;
// the first page that holds it is taken. Any other refusal is given at once, on any page. A1 full is still
// SHEET_FULL, its message saying that A1 is the biggest page tried, its hint A1's own cure (B873 item 1: add
// a sheet, use fewer sheets under the root, or move a block's parts, as the case is).
std::variant<PageAndSize, SchErrorInfo>
LayOutOnFirstPageThatHoldsIt(const tidy_detail::SheetInputs& inputs,
                             const std::vector<std::string>& sheetNames)
{
    SchErrorInfo full;
    for (const PageSize size : k_pagesInOrder) {
        auto page = tidy_detail::LayOutPage(inputs, sheetNames, AreaOf(size));
        if (auto* drawn = std::get_if<tidy_detail::PageDrawing>(&page)) {
            return PageAndSize{std::move(*drawn), size};
        }
        auto& refusal = std::get<SchErrorInfo>(page);
        if (refusal.code != draw_error_code::k_sheetFull) {
            return std::move(refusal);
        }
        full = std::move(refusal);
    }
    full.message += " (on A1, the biggest page tried; A3 and A2 were full too)";
    return full;
}

// One page laid out anew into `after` (whose items and placements of that page are gone already), its note
// into `notes`; or its refusal.
// T2.9b: the page's labelled form wired (W1 to W5, W7), and W6 with the page's own checks.
tidy_detail::WiredPage WireOnePage(const Design& design, const SymbolTexts& symbolTexts,
                                   const tidy_detail::SheetInputs& inputs,
                                   const tidy_detail::PageDrawing& drawn, const PageSize size,
                                   const tidy_detail::PagePieces& pieces,
                                   const std::vector<DrawnItem>& labelled)
{
    tidy_detail::WiredPage wired = tidy_detail::WirePage(inputs, drawn, size, pieces, labelled, {});
    tidy_detail::PutBackFaultyNets(wired, [&](const std::vector<DrawnItem>& items) {
        SchematicLayout wiredPage;
        wiredPage.items = items;
        SetPageOfSheet(wiredPage, inputs.sheet, size);
        return CheckLayoutPage(wiredPage, design, symbolTexts, inputs.sheet);
    });
    return wired;
}

std::optional<SchErrorInfo> LayOutOnePage(const Design& design, const SymbolTexts& symbolTexts,
                                          const tidy_detail::NetFacts& facts, const std::string& name,
                                          const LayoutOptions& options, SchematicLayout& after,
                                          std::vector<SheetLayoutNote>& notes)
{
    const SheetRoles roles = FindSheetRoles(design, name);
    auto inputs = tidy_detail::MakeSheetInputs(design, symbolTexts, facts, roles, name);
    if (auto* refusal = std::get_if<SchErrorInfo>(&inputs)) {
        return std::move(*refusal);
    }
    std::vector<std::string> sheetNames;
    if (name.empty()) {
        for (const Sheet& sheet : design.sheets) {
            sheetNames.push_back(sheet.name);
        }
    }
    const auto& sheetInputs = std::get<tidy_detail::SheetInputs>(inputs);
    auto page = LayOutOnFirstPageThatHoldsIt(sheetInputs, sheetNames);
    if (auto* refusal = std::get_if<SchErrorInfo>(&page)) {
        return std::move(*refusal);
    }
    const auto& [drawn, size] = std::get<PageAndSize>(page);
    SetPageOfSheet(after, name, size);
    for (const tidy_detail::PartDrawing& part : drawn.parts) {
        after.parts.push_back(PartPlacement{part.refdes, name, part.unitOrigins.begin()->second, part.turn});
    }
    after.sheets.insert(after.sheets.end(), drawn.sheetSymbols.begin(), drawn.sheetSymbols.end());
    auto pieces = tidy_detail::PiecesOfPage(sheetInputs, drawn);
    if (auto* refusal = std::get_if<SchErrorInfo>(&pieces)) {
        return std::move(*refusal);
    }
    const auto& pagePieces = std::get<tidy_detail::PagePieces>(pieces);
    std::vector<DrawnItem> labelled = tidy_detail::FinishItems(sheetInputs, drawn, pagePieces);
    for (DrawnItem& item : labelled) {
        item.sheet = name;
    }
    SheetWiringNote wiring;
    if (options.isWired) {
        tidy_detail::WiredPage wired =
            WireOnePage(design, symbolTexts, sheetInputs, drawn, size, pagePieces, labelled);
        labelled = std::move(wired.items);
        wiring = std::move(wired.note);
    }
    after.items.insert(after.items.end(), std::make_move_iterator(labelled.begin()),
                       std::make_move_iterator(labelled.end()));
    notes.push_back(SheetLayoutNote{name,
                                    drawn.blocks,
                                    drawn.staggeredPairs,
                                    drawn.partsOffLane,
                                    drawn.looseParts,
                                    drawn.usedNm.minNm,
                                    drawn.usedNm.maxNm,
                                    size,
                                    std::move(wiring),
                                    std::nullopt,
                                    {},
                                    {}});
    return std::nullopt;
}

// A18: a finding of the checks on a drawing the layout made is our own bug: INTERNAL, naming the first few.
std::optional<SchErrorInfo> RefusalOf(const std::vector<DrawingProblem>& problems)
{
    if (problems.empty()) {
        return std::nullopt;
    }
    std::string named;
    for (std::size_t index = 0; index < std::min(problems.size(), k_problemsNamed); ++index) {
        named += std::format("{}{}: {}", index == 0 ? "" : "; ", problems[index].kind, problems[index].text);
    }
    return SchErrorInfo{
        std::string(draw_error_code::k_internal),
        std::format("the readable drawing broke its own rules ({} findings): {}", problems.size(), named),
        "this is the engine's fault: report it with the design"};
}

std::string SymbolTextOf(const DrawnItem& item, const Design& design, const SymbolTexts& texts)
{
    switch (item.kind) {
    case DrawnKind::k_Symbol: {
        const auto part = std::ranges::find(design.parts, item.owner, &Part::refdes);
        const auto text = part == design.parts.end() ? texts.end() : texts.find(part->libId);
        return text == texts.end() ? std::string() : text->second;
    }
    case DrawnKind::k_PowerSymbol:
        return MakePowerSymbolText(item.text);
    case DrawnKind::k_PwrFlag:
        return MakePwrFlagSymbolText();
    case DrawnKind::k_SheetSymbol:
    case DrawnKind::k_Wire:
    case DrawnKind::k_GlobalLabel:
    case DrawnKind::k_NoConnect:
    case DrawnKind::k_LocalLabel:
    case DrawnKind::k_Junction:
    case DrawnKind::k_Field:
    case DrawnKind::k_Title:
        return {};
    }
    return {};
}

bool IsLabel(const DrawnKind kind) noexcept
{
    return kind == DrawnKind::k_GlobalLabel || kind == DrawnKind::k_LocalLabel;
}

} // namespace

namespace tidy_detail {

std::variant<SheetInputs, SchErrorInfo> MakeSheetInputs(const Design& design, const SymbolTexts& texts,
                                                        const NetFacts& facts, const SheetRoles& roles,
                                                        const std::string& sheet)
{
    SheetInputs inputs;
    inputs.sheet = sheet;
    inputs.design = &design;
    inputs.facts = &facts;
    inputs.roles = &roles;
    for (const Part& part : design.parts) {
        if (part.sheet != sheet) {
            continue;
        }
        inputs.parts.emplace(part.refdes, &part);
        const auto text = texts.find(part.libId);
        if (text == texts.end()) {
            return SchErrorInfo{std::string(draw_error_code::k_noSymbolText),
                                std::format(R"(no symbol text for {} ("{}"))", part.refdes, part.libId),
                                "pass the text of every symbol a part of the design uses"};
        }
        auto read = ReadGeometry(part, text->second);
        if (auto* refusal = std::get_if<SchErrorInfo>(&read)) {
            return std::move(*refusal);
        }
        inputs.geometries.emplace(part.refdes, std::get<SymbolGeometry>(std::move(read)));
    }
    return inputs;
}

void NumberReferences(SchematicLayout& layout, const std::set<std::string>& sheets)
{
    for (DrawnItem& item : layout.items) {
        if (!sheets.contains(item.sheet) || !item.reference.empty()) {
            continue;
        }
        if (item.kind == DrawnKind::k_PowerSymbol) {
            item.reference = std::format("{}{:02}", k_powerReferencePrefix, layout.nextPowerNumber++);
        } else if (item.kind == DrawnKind::k_PwrFlag) {
            item.reference = std::format("{}{:02}", k_flagReferencePrefix, layout.nextFlagNumber++);
        }
    }
}

} // namespace tidy_detail

DrawResult LayoutSheets(const SchematicLayout& before, const Design& design, const SymbolTexts& symbolTexts,
                        const std::vector<std::string>& sheets, const LayoutOptions& options)
{
    DrawResult result;
    result.layoutAfter = before;
    const std::set<std::string> names(sheets.begin(), sheets.end());
    for (const std::string& name : names) {
        if (!name.empty() && std::ranges::find(design.sheets, name, &Sheet::name) == design.sheets.end()) {
            result.refusal = SchErrorInfo{std::string(draw_error_code::k_unknownSheet),
                                          std::format(R"(the design has no sheet "{}")", name),
                                          "name a sheet the design has, or \"\" for the root page"};
            return result;
        }
    }
    SchematicLayout after = before;
    std::erase_if(after.parts, [&names](const PartPlacement& part) { return names.contains(part.sheet); });
    std::erase_if(after.items, [&names](const DrawnItem& item) { return names.contains(item.sheet); });
    if (names.contains("")) {
        after.sheets.clear();
    }
    const tidy_detail::NetFacts facts = tidy_detail::FactsOfDesign(design);
    for (const std::string& name : names) {
        if (auto refusal =
                LayOutOnePage(design, symbolTexts, facts, name, options, after, result.sheetNotes)) {
            result.refusal = std::move(refusal);
            result.sheetNotes.clear();
            return result;
        }
    }
    SortLayout(after);
    tidy_detail::NumberReferences(after, names);
    if (auto refusal = RefusalOf(CheckLayout(after, design, symbolTexts, sheets))) {
        result.refusal = std::move(refusal);
        result.sheetNotes.clear();
        return result;
    }
    result.edits = DiffLayouts(before, after, design, symbolTexts);
    result.layoutAfter = std::move(after);
    return result;
}

std::vector<std::string> SheetPageNotes(const std::vector<SheetLayoutNote>& notes)
{
    std::vector<std::string> sentences;
    for (const SheetLayoutNote& note : notes) {
        const std::string what = note.sheet.empty() ? std::string("the root page") : "sheet " + note.sheet;
        if (note.grownFrom) {
            sentences.push_back(std::format("{} grew from {} to {}: the new parts did not fit {}", what,
                                            ToString(*note.grownFrom), ToString(note.page),
                                            ToString(*note.grownFrom)));
            continue;
        }
        if (note.page == k_firstPage) {
            continue;
        }
        std::string tried;
        for (const PageSize smaller : k_pagesInOrder) {
            if (smaller == note.page) {
                break;
            }
            tried += std::format("{}{}", tried.empty() ? "" : " or ", ToString(smaller));
        }
        sentences.push_back(
            std::format("{} is drawn on {}: it did not fit {}", what, ToString(note.page), tried));
    }
    return sentences;
}

std::vector<DrawEdit> DiffLayouts(const SchematicLayout& before, const SchematicLayout& after,
                                  const Design& design, const SymbolTexts& symbolTexts)
{
    using Key = decltype(std::declval<const DrawnItem&>().Key());
    std::map<Key, const DrawnItem*> old;
    for (const DrawnItem& item : before.items) {
        old.emplace(item.Key(), &item);
    }
    std::set<Key> present;
    std::set<Key> replaced;
    std::vector<DrawEdit> setTexts;
    std::vector<DrawEdit> adds;
    for (const DrawnItem& item : after.items) {
        present.insert(item.Key());
        const auto found = old.find(item.Key());
        const DrawnItem* was = found == old.end() ? nullptr : found->second;
        if (was != nullptr && *was == item) {
            continue;
        }
        if (was != nullptr && IsLabel(item.kind)) {
            DrawnItem textOnly = item;
            textOnly.text = was->text;
            if (textOnly == *was) {
                setTexts.push_back(DrawEdit{DrawEdit::Action::k_SetText, item, was->text, {}});
                continue;
            }
        }
        if (was != nullptr) {
            replaced.insert(item.Key());
        }
        adds.push_back(DrawEdit{DrawEdit::Action::k_Add, item, {}, SymbolTextOf(item, design, symbolTexts)});
    }
    std::vector<DrawEdit> edits;
    for (const DrawnItem& item : before.items) {
        if (replaced.contains(item.Key()) || !present.contains(item.Key())) {
            edits.push_back(DrawEdit{DrawEdit::Action::k_Remove, item, {}, {}});
        }
    }
    edits.insert(edits.end(), setTexts.begin(), setTexts.end());
    edits.insert(edits.end(), adds.begin(), adds.end());
    return edits;
}

} // namespace perfboard::schematic
