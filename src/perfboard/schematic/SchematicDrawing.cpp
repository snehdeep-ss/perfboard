// DrawTransaction: every transaction drawn by the readable drawing, step by step (M8b2-T7; T2.11 T7 rules 1
// to 6). See SchematicDrawing.hpp; the step's parts are TidyStep.hpp's.

#include "perfboard/schematic/SchematicDrawing.hpp"

#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/TidyLayout.hpp"
#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/TidyStep.hpp"
#include "perfboard/schematic/WiringChecks.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::schematic {

namespace {

using tidy_detail::NetChanges;

// How many of the checks' findings an INTERNAL refusal names.
constexpr std::size_t k_problemsNamed = 5;

// The text of each symbol of the design after: a new part's own (its AddSymbol change's), else the caller's
// for its library name. One library name has one text in a design: a part whose text differs from another's
// of the same name is refused (SYMBOL_TEXT_DIFFERS), as part 1 did.
std::variant<SymbolTexts, SchErrorInfo> TextsAfter(const SchematicPlan& plan, const SymbolTexts& held)
{
    std::map<std::string, std::string> ofPart;
    for (const SchChange& change : plan.changes) {
        if (const auto* add = std::get_if<AddSymbol>(&change.op)) {
            ofPart[change.reference] = add->symbolText;
        }
    }
    SymbolTexts texts;
    std::map<std::string, std::string> firstUser; // libId -> the first part (by refdes) that uses it
    for (const Part& part : plan.designAfter.parts) {
        auto text = ofPart.find(part.refdes);
        if (text == ofPart.end()) {
            const auto found = held.find(part.libId);
            if (found == held.end()) {
                return SchErrorInfo{std::string(draw_error_code::k_noSymbolText),
                                    std::format(R"(no symbol text for {} ("{}"))", part.refdes, part.libId),
                                    "pass the text of every symbol a part of the design uses"};
            }
            text = ofPart.emplace(part.refdes, found->second).first;
        }
        const auto [first, isFirst] = firstUser.emplace(part.libId, part.refdes);
        if (!isFirst && ofPart.at(first->second) != text->second) {
            return SchErrorInfo{
                std::string(draw_error_code::k_symbolTextDiffers),
                std::format(R"({} and {} are both "{}", but their symbol texts differ)", first->second,
                            part.refdes, part.libId),
                "KiCad keeps one symbol per library name in a schematic: send the same text, or give the "
                "changed symbol a name of its own"};
        }
        texts.insert_or_assign(part.libId, text->second);
    }
    return texts;
}

// The new sheets of the transaction, by name.
std::vector<std::string> NewSheets(const SchematicPlan& plan)
{
    std::vector<std::string> names;
    for (const SchChange& change : plan.changes) {
        if (const auto* sheet = std::get_if<AddSheet>(&change.op)) {
            names.push_back(sheet->name);
        }
    }
    std::ranges::sort(names);
    return names;
}

// What one page gave.
struct SteppedPage
{
    std::vector<DrawnItem> items;
    std::vector<PartPlacement> parts;
    std::vector<SheetPlacement> sheets;
    SheetLayoutNote note;
};

// One page laid out step by step on the smallest page from its own up that holds its new parts (Q103 a: a
// page only grows during step-by-step edits; B873 item 2).
std::variant<SteppedPage, SchErrorInfo> StepOnePage(const tidy_detail::SheetInputs& inputs,
                                                    const tidy_detail::StepInputs& step,
                                                    const std::vector<DrawnItem>& kept, const PageSize from,
                                                    const std::vector<std::string>& newSheets)
{
    SchErrorInfo full;
    for (const PageSize size : k_pagesInOrder) {
        if (size < from) {
            continue;
        }
        auto live = tidy_detail::MakeLivePage(inputs, step, kept, size);
        if (auto* refusal = std::get_if<SchErrorInfo>(&live)) {
            return std::move(*refusal);
        }
        const auto& page = std::get<tidy_detail::LivePage>(live);
        auto placed = tidy_detail::PlaceNewParts(inputs, step, page, AreaOf(size), newSheets);
        if (auto* refusal = std::get_if<SchErrorInfo>(&placed)) {
            if (refusal->code != draw_error_code::k_sheetFull) {
                return std::move(*refusal);
            }
            full = std::move(*refusal);
            continue;
        }
        const auto& newParts = std::get<tidy_detail::NewParts>(placed);
        SteppedPage stepped;
        stepped.note.sheet = inputs.sheet;
        stepped.note.page = size;
        if (size != from) {
            stepped.note.grownFrom = from;
        }
        auto drawn = tidy_detail::DrawStepPage(inputs, step, page, newParts, stepped.note);
        if (auto* refusal = std::get_if<SchErrorInfo>(&drawn)) {
            return std::move(*refusal);
        }
        stepped.items = std::get<std::vector<DrawnItem>>(std::move(drawn));
        for (const tidy_detail::PartDrawing& part : newParts.parts) {
            stepped.parts.push_back(
                PartPlacement{part.refdes, inputs.sheet, part.unitOrigins.begin()->second, part.turn});
        }
        stepped.sheets = newParts.sheetSymbols;
        return stepped;
    }
    full.message += " (on A1 too, the biggest page tried)";
    return full;
}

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
        std::format("the step-by-step drawing broke its own rules ({} findings): {}", problems.size(), named),
        "this is the engine's fault: report it with the transaction"};
}

// Each touched page laid out step by step into `after` (its items, new parts and sheets, a grown page's
// record), the grown pages' notes and each part side whose labels were drawn again (T2.11 rule 5c) into
// `result`; or the first refusal.
std::optional<SchErrorInfo> StepEveryPage(const SchematicPlan& plan, const tidy_detail::StepInputs& step,
                                          const tidy_detail::NetFacts& factsAfter,
                                          const std::set<std::string>& sheets, SchematicLayout& after,
                                          DrawResult& result)
{
    const std::vector<std::string> newSheets = NewSheets(plan);
    for (const std::string& sheet : sheets) {
        const SheetRoles roles = FindSheetRoles(plan.designAfter, sheet);
        auto inputs = tidy_detail::MakeSheetInputs(plan.designAfter, *step.texts, factsAfter, roles, sheet);
        if (auto* refusal = std::get_if<SchErrorInfo>(&inputs)) {
            return std::move(*refusal);
        }
        std::vector<DrawnItem> kept;
        std::ranges::copy_if(after.items, std::back_inserter(kept),
                             [&sheet](const DrawnItem& item) { return item.sheet == sheet; });
        auto stepped = StepOnePage(std::get<tidy_detail::SheetInputs>(inputs), step, kept,
                                   PageOfSheet(*step.before, sheet),
                                   sheet.empty() ? newSheets : std::vector<std::string>{});
        if (auto* refusal = std::get_if<SchErrorInfo>(&stepped)) {
            return std::move(*refusal);
        }
        auto& page = std::get<SteppedPage>(stepped);
        std::erase_if(after.items, [&sheet](const DrawnItem& item) { return item.sheet == sheet; });
        std::ranges::move(page.items, std::back_inserter(after.items));
        std::ranges::move(page.parts, std::back_inserter(after.parts));
        std::ranges::move(page.sheets, std::back_inserter(after.sheets));
        std::ranges::move(page.note.labelsRedrawn, std::back_inserter(result.labelsRedrawn));
        page.note.labelsRedrawn.clear();
        std::ranges::move(page.note.labelsTeed, std::back_inserter(result.labelsTeed));
        page.note.labelsTeed.clear();
        if (page.note.grownFrom) {
            SetPageOfSheet(after, sheet, page.note.page);
            result.sheetNotes.push_back(std::move(page.note));
        }
    }
    return std::nullopt;
}

} // namespace

DrawResult DrawTransaction(const SchematicLayout& before, const SchematicPlan& plan,
                           const SymbolTexts& symbolTexts)
{
    DrawResult result;
    result.layoutAfter = before;
    if (plan.transactionError || !plan.HasChanges()) {
        return result;
    }
    auto texts = TextsAfter(plan, symbolTexts);
    if (auto* refusal = std::get_if<SchErrorInfo>(&texts)) {
        result.refusal = std::move(*refusal);
        return result;
    }
    const SymbolTexts& textsAfter = std::get<SymbolTexts>(texts);
    const tidy_detail::NetFacts factsBefore = tidy_detail::FactsOfDesign(plan.designBefore);
    const tidy_detail::NetFacts factsAfter = tidy_detail::FactsOfDesign(plan.designAfter);
    const tidy_detail::PartChanges parts = tidy_detail::PartChangesOf(before, plan);
    const NetChanges changes =
        tidy_detail::FindNetChanges(plan.designBefore, plan.designAfter, factsBefore, factsAfter, parts.gone,
                                    tidy_detail::RenamesOf(plan));
    tidy_detail::StepInputs step;
    step.before = &before;
    step.designBefore = &plan.designBefore;
    step.factsBefore = &factsBefore;
    step.textsBefore = &symbolTexts;
    step.texts = &textsAfter;
    step.changes = &changes;
    step.newParts = parts.added;
    const std::set<std::string> sheets =
        tidy_detail::TouchedSheets(before, plan, changes, parts.gone, factsBefore, factsAfter);
    SchematicLayout after = before;
    tidy_detail::TakeAway(after, parts.gone, changes);
    tidy_detail::Retext(after, changes);
    DrawResult drawn;
    std::optional<SchErrorInfo> refusal = StepEveryPage(plan, step, factsAfter, sheets, after, drawn);
    if (!refusal) {
        SortLayout(after);
        tidy_detail::NumberReferences(after, sheets);
        refusal = RefusalOf(CheckLayout(after, plan.designAfter, textsAfter, {sheets.begin(), sheets.end()}));
    }
    if (refusal) {
        result.refusal = std::move(refusal);
        return result;
    }
    result.edits = DiffLayouts(before, after, plan.designAfter, textsAfter);
    result.layoutAfter = std::move(after);
    result.sheetNotes = std::move(drawn.sheetNotes);
    result.labelsRedrawn = std::move(drawn.labelsRedrawn);
    result.labelsTeed = std::move(drawn.labelsTeed);
    return result;
}

} // namespace perfboard::schematic
