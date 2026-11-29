// The re-layout op's pure half (see the header).

#include "perfboard/schematic/SchematicRelayout.hpp"

#include "perfboard/schematic/TidyLayout.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

namespace {

// A page as a sentence names it: "the root page", "sheet power".
std::string PageWords(const std::string& page)
{
    return page.empty() ? std::string("the root page") : "sheet " + page;
}

// The names the op knows, for a hint: "/" (the root page), then each sheet's.
std::string KnownNames(const Design& design)
{
    std::string names = std::format(R"("{}" (the root page))", k_rootPageName);
    for (const Sheet& sheet : design.sheets) {
        names += std::format(R"(, "{}")", sheet.name);
    }
    return names;
}

// The first requested name the design does not have, found before any other work (a set of the names it
// has, so a long request costs no more than its length).
std::optional<std::string> FirstUnknown(const Design& design, const std::vector<std::string>& requested)
{
    std::set<std::string_view> known{k_rootPageName};
    for (const Sheet& sheet : design.sheets) {
        known.insert(sheet.name);
    }
    const auto unknown =
        std::ranges::find_if(requested, [&known](const std::string& name) { return !known.contains(name); });
    return unknown == requested.end() ? std::nullopt : std::optional<std::string>(*unknown);
}

// The requested names, each once, in the order first seen (T2.11 T8 rule 1).
std::vector<std::string> EachOnce(const std::vector<std::string>& requested)
{
    std::vector<std::string> names;
    std::set<std::string_view> seen;
    for (const std::string& name : requested) {
        if (seen.insert(name).second) {
            names.push_back(name);
        }
    }
    return names;
}

// The pages `names` (each known, each once) give, by the drawing's names in the design's order (the root page
// first); every page for no names.
std::vector<std::string> PagesOf(const Design& design, const std::vector<std::string>& names)
{
    std::vector<std::string> all{""};
    for (const Sheet& sheet : design.sheets) {
        all.push_back(sheet.name);
    }
    if (names.empty()) {
        return all;
    }
    const std::set<std::string_view> named(names.begin(), names.end());
    std::vector<std::string> pages;
    for (const std::string& page : all) {
        if (named.contains(page.empty() ? k_rootPageName : std::string_view(page))) {
            pages.push_back(page);
        }
    }
    return pages;
}

// T2.11 T8 rule 5's note: the pages laid out anew, how many parts they hold, and that every one may have
// moved.
std::string NoteOf(const Design& design, const std::vector<std::string>& pages)
{
    std::string named;
    for (std::size_t index = 0; index < pages.size(); ++index) {
        if (index > 0) {
            named += index + 1 == pages.size() ? " and " : ", ";
        }
        named += PageWords(pages[index]);
    }
    const auto parts = std::ranges::count_if(design.parts, [&pages](const Part& part) {
        return std::ranges::find(pages, part.sheet) != pages.end();
    });
    return std::format(
        "laid out anew at once by the tidy rules: {}; {} part(s) placed anew, so every part on "
        "{} may have moved; an undo brings the drawing before back",
        named, parts, pages.size() == 1 ? "it" : "them");
}

// B873 item 2: a note for each laid-out page whose paper changed, its kind beside its sentence (B904).
std::vector<PageNote> PageChanges(const SchematicLayout& before, const SchematicLayout& after,
                                  const std::vector<std::string>& pages)
{
    std::vector<PageNote> notes;
    for (const std::string& page : pages) {
        const PageSize was = PageOfSheet(before, page);
        const PageSize now = PageOfSheet(after, page);
        if (was == now) {
            continue;
        }
        const bool isSmaller =
            std::ranges::find(k_pagesInOrder, now) < std::ranges::find(k_pagesInOrder, was);
        notes.push_back(
            isSmaller ? PageNote{PageNoteKind::k_Shrunk,
                                 std::format("{} shrank from {} to {}: laid out again, it fits {}",
                                             PageWords(page), ToString(was), ToString(now), ToString(now))}
                      : PageNote{PageNoteKind::k_Grown,
                                 std::format("{} grew from {} to {}: laid out again, it did not fit {}",
                                             PageWords(page), ToString(was), ToString(now), ToString(was))});
    }
    return notes;
}

} // namespace

std::string RelayoutNote(const std::string& sheet)
{
    return std::format(R"(A re-layout of the sheet (LayoutSchematic, sheets ["{}"]; the MCP tool )"
                       "layout_schematic) moves every part of it and rarely makes room for this change",
                       sheet.empty() ? std::string(k_rootPageName) : sheet);
}

Relayout RelayoutSheets(const SchematicLayout& before, const Design& design, const SymbolTexts& symbolTexts,
                        const std::vector<std::string>& requested)
{
    Relayout relayout;
    if (const std::optional<std::string> unknown = FirstUnknown(design, requested)) {
        relayout.drawn.layoutAfter = before;
        relayout.drawn.refusal =
            SchErrorInfo{std::string(draw_error_code::k_unknownSheet),
                         std::format(R"(the design has no sheet "{}")", *unknown),
                         std::format("name a sheet the design has: {}; or name none to lay out every page",
                                     KnownNames(design))};
        return relayout;
    }
    relayout.requested = EachOnce(requested);
    relayout.pages = PagesOf(design, relayout.requested);
    relayout.drawn = LayoutSheets(before, design, symbolTexts, relayout.pages);
    if (relayout.drawn.refusal) {
        return relayout;
    }
    relayout.note = NoteOf(design, relayout.pages);
    relayout.pageNotes = PageChanges(before, relayout.drawn.layoutAfter, relayout.pages);
    return relayout;
}

} // namespace perfboard::schematic
