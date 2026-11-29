// ViewJson: what every AI view writes the same way (docs/design/ai-views.md): millimetres to 1 µm, degrees to
// 0.1°, whole numbers without ".0", lists capped with "more_<key>", bad UTF-8 replaced. Internal to
// perfboard_api (it exposes nlohmann/json): AiViews.cpp and DecouplingView.cpp use it.

#pragma once

#include "perfboard/core/Units.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

namespace perfboard::api {

using Json = nlohmann::ordered_json; // keys in the order written (ref first), not sorted

// A number as the views write it: a whole number without ".0" (fewer bytes, same value), else a double
// (JSON's shortest form, so at most the decimals given).
[[nodiscard]] Json Number(std::int64_t value, std::int64_t perUnit);
// Millimetres rounded to the nearest µm (halves away from zero): at most 3 decimals.
[[nodiscard]] Json ToMm(core::Nm nm);
[[nodiscard]] Json ToDegrees(core::Ddeg angle);
// QueryRequest.max_items, with 0 meaning k_defaultMaxItems.
[[nodiscard]] std::size_t CapOf(std::int32_t maxItems);
// The view's bytes (bad UTF-8 in a KiCad text is replaced, not thrown: a read-only view must not break the
// session).
[[nodiscard]] std::string Dump(const Json& view);
// "1 group", "3 groups".
[[nodiscard]] std::string Plural(std::size_t count, std::string_view word);

// A list capped at `cap`, with "more_<key>" for what was left out.
template <typename TItems, typename TToJson>
void AddCapped(Json& view, const std::string& key, const TItems& items, const std::size_t cap,
               const TToJson& toJson)
{
    Json& list = view[key] = Json::array();
    const std::size_t shown = std::min(cap, items.size());
    for (std::size_t k = 0; k < shown; ++k) {
        list.push_back(toJson(items[k]));
    }
    if (shown < items.size()) {
        view["more_" + key] = items.size() - shown;
    }
}

} // namespace perfboard::api
