#include "perfboard/schematic/SchematicLayout.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace perfboard::schematic {

namespace {

constexpr std::array<std::string_view, 11> k_kindNames = {
    "symbol",     "sheet_symbol", "wire",     "global_label", "power_symbol", "pwr_flag",
    "no_connect", "local_label",  "junction", "field",        "title"};
} // namespace

std::string_view ToString(const DrawnKind kind) noexcept
{
    return k_kindNames.at(static_cast<std::size_t>(kind));
}

void SortLayout(SchematicLayout& layout)
{
    std::ranges::sort(layout.parts, {}, &PartPlacement::refdes);
    std::ranges::sort(layout.sheets, {}, &SheetPlacement::name);
    std::ranges::sort(layout.items, [](const DrawnItem& a, const DrawnItem& b) { return a.Key() < b.Key(); });
    std::ranges::sort(layout.pages, {}, &SheetPage::sheet);
}

PageSize PageOfSheet(const SchematicLayout& layout, const std::string_view sheet)
{
    const auto found = std::ranges::find(layout.pages, sheet, &SheetPage::sheet);
    return found == layout.pages.end() ? k_firstPage : found->page;
}

void SetPageOfSheet(SchematicLayout& layout, const std::string& sheet, const PageSize page)
{
    std::erase_if(layout.pages, [&sheet](const SheetPage& one) { return one.sheet == sheet; });
    if (page != k_firstPage) {
        const auto at = std::ranges::lower_bound(layout.pages, sheet, {}, &SheetPage::sheet);
        layout.pages.insert(at, SheetPage{sheet, page});
    }
}

} // namespace perfboard::schematic
