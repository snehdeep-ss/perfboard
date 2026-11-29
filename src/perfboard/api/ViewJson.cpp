#include "perfboard/api/ViewJson.hpp"

#include "perfboard/api/AiViews.hpp"

#include <format>

namespace perfboard::api {

namespace {

constexpr std::int64_t k_nmPerUm = 1000;
constexpr std::int64_t k_umPerMm = 1000;

} // namespace

Json Number(const std::int64_t value, const std::int64_t perUnit)
{
    if (value % perUnit == 0) {
        return value / perUnit;
    }
    return static_cast<double>(value) / static_cast<double>(perUnit);
}

Json ToMm(const core::Nm nm)
{
    const std::int64_t value = nm.GetValue();
    const std::int64_t um =
        value >= 0 ? (value + k_nmPerUm / 2) / k_nmPerUm : -((-value + k_nmPerUm / 2) / k_nmPerUm);
    return Number(um, k_umPerMm);
}

Json ToDegrees(const core::Ddeg angle)
{
    return Number(angle.GetValue(), core::k_ddegPerDegree);
}

std::size_t CapOf(const std::int32_t maxItems)
{
    return static_cast<std::size_t>(maxItems > 0 ? maxItems : k_defaultMaxItems);
}

std::string Dump(const Json& view)
{
    return view.dump(-1, ' ', false, Json::error_handler_t::replace);
}

std::string Plural(const std::size_t count, const std::string_view word)
{
    return std::format("{} {}{}", count, word, count == 1 ? "" : "s");
}

} // namespace perfboard::api
