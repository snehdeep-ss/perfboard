// A sheet's short view (see the header). nlohmann/json stays in this file.

#include "perfboard/schematic/SheetView.hpp"

#include "perfboard/core/NaturalOrder.hpp"

#include <algorithm>
#include <format>
#include <nlohmann/json.hpp>
#include <set>
#include <utility>

namespace perfboard::schematic {

namespace {

using Json = nlohmann::ordered_json; // keys in the order written

template <typename TItem, typename TWrite>
void AddCapped(Json& view, const std::string& key, const std::vector<TItem>& items, const std::size_t cap,
               const TWrite& write)
{
    Json list = Json::array();
    const std::size_t shown = std::min(items.size(), cap);
    for (std::size_t i = 0; i < shown; ++i) {
        list.push_back(write(items[i]));
    }
    view[key] = std::move(list);
    if (shown < items.size()) {
        view["more_" + key] = items.size() - shown;
    }
}

std::string Plural(const std::size_t count, const char* one, const char* many)
{
    return std::format("{} {}", count, count == 1 ? one : many);
}

// KiCad's own name for a net with no label, or an engine name after the sheet path ("/radio/N$3").
bool IsUnnamedNetName(const std::string& name)
{
    const std::size_t slash = name.rfind('/');
    return name.starts_with("Net-(") ||
           IsEngineNetName(slash == std::string::npos ? std::string_view(name)
                                                      : std::string_view(name).substr(slash + 1));
}

} // namespace

SheetView MakeSheetView(const Design& design, std::string sheetPath, std::vector<std::string> sheets,
                        std::vector<SheetLabel> labels)
{
    SheetView view;
    view.sheetPath = std::move(sheetPath);
    view.sheets = std::move(sheets);
    std::ranges::sort(view.sheets);
    std::set<std::string> here; // the references of the parts on this sheet
    for (const Part& part : design.parts) {
        if (part.sheet == view.sheetPath) {
            here.insert(part.refdes);
            view.parts.push_back(
                SheetPart{part.refdes, part.value, part.libId, part.footprint, part.pins.size()});
        }
    }
    std::ranges::sort(view.parts,
                      [](const SheetPart& a, const SheetPart& b) { return core::NaturalLess(a.ref, b.ref); });
    for (const Net& net : design.nets) {
        SheetNet onSheet{net.name, {}, 0, IsUnnamedNetName(net.name)};
        for (const PinRef& pin : net.pins) {
            if (here.contains(pin.refdes)) {
                onSheet.pins.push_back(pin.ToText());
            } else {
                ++onSheet.pinsElsewhere;
            }
        }
        if (!onSheet.pins.empty()) {
            std::ranges::sort(onSheet.pins);
            view.nets.push_back(std::move(onSheet));
        }
    }
    std::ranges::sort(view.nets, [](const SheetNet& a, const SheetNet& b) { return a.name < b.name; });
    for (const PinRef& pin : design.noConnectPins) {
        if (here.contains(pin.refdes)) {
            view.noConnectPins.push_back(pin.ToText());
        }
    }
    std::ranges::sort(view.noConnectPins);
    view.labels = std::move(labels);
    std::ranges::sort(view.labels);
    return view;
}

std::string ToSheetJson(const SheetView& view, const std::size_t maxItems)
{
    Json out;
    out["sheet"] = view.sheetPath;
    AddCapped(out, "sheets", view.sheets, maxItems, [](const std::string& sheet) { return Json(sheet); });
    AddCapped(out, "parts", view.parts, maxItems, [](const SheetPart& part) {
        return Json{{"ref", part.ref},
                    {"value", part.value},
                    {"lib_id", part.libId},
                    {"footprint", part.footprint},
                    {"pins", part.pins}};
    });
    AddCapped(out, "nets", view.nets, maxItems, [](const SheetNet& net) {
        Json one{{"name", net.name}, {"pins", net.pins}, {"pins_elsewhere", net.pinsElsewhere}};
        if (net.isUnnamed) {
            one["unnamed"] = true;
        }
        return one;
    });
    AddCapped(out, "labels", view.labels, maxItems, [](const SheetLabel& label) {
        return Json{{"kind", label.kind}, {"text", label.text}, {"x_nm", label.xNm}, {"y_nm", label.yNm}};
    });
    AddCapped(out, "no_connect", view.noConnectPins, maxItems,
              [](const std::string& pin) { return Json(pin); });
    // KiCad's texts are UTF-8; `replace` keeps a bad byte from throwing.
    return out.dump(-1, ' ', false, Json::error_handler_t::replace);
}

std::string SheetSummary(const SheetView& view, const std::size_t maxItems)
{
    std::string summary = std::format(
        "sheet {}: {}, {}, {}, {} (of {})", view.sheetPath, Plural(view.parts.size(), "part", "parts"),
        Plural(view.nets.size(), "net", "nets"), Plural(view.labels.size(), "label", "labels"),
        Plural(view.noConnectPins.size(), "no-connect pin", "no-connect pins"),
        Plural(view.sheets.size(), "sheet", "sheets"));
    const std::size_t longest = std::max({view.sheets.size(), view.parts.size(), view.nets.size(),
                                          view.labels.size(), view.noConnectPins.size()});
    if (longest > maxItems) {
        summary += std::format("; lists capped at {}", maxItems);
    }
    return summary;
}

std::string ToSheetResultJson(const SheetView& view, const std::size_t maxItems)
{
    std::string line =
        Json{{"summary", SheetSummary(view, maxItems)}}.dump(-1, ' ', false, Json::error_handler_t::replace);
    line.pop_back(); // the closing brace: the view goes in as it is
    return line + R"(,"view":)" + ToSheetJson(view, maxItems) + "}";
}

} // namespace perfboard::schematic
