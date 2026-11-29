#include "perfboard/solvers/CopperPlaces.hpp"

#include "perfboard/solvers/CopperTouch.hpp"

#include <algorithm>
#include <cmath>

namespace perfboard::solvers {

namespace {

// The place index's cell: 1 mm.
constexpr std::int64_t k_bucketNm = 1'000'000;

// x / k_bucketNm, rounded down (also below zero).
std::int64_t BucketOf(const core::Nm at) noexcept
{
    const std::int64_t value = at.GetValue();
    return value >= 0 ? value / k_bucketNm : -((-value + k_bucketNm - 1) / k_bucketNm);
}

std::uint64_t BucketKey(const std::int64_t x, const std::int64_t y) noexcept
{
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32U) | static_cast<std::uint32_t>(y);
}

} // namespace

std::vector<std::uint64_t> BucketsOf(const model::Box& box)
{
    std::vector<std::uint64_t> keys;
    for (std::int64_t x = BucketOf(box.min.x); x <= BucketOf(box.max.x); ++x) {
        for (std::int64_t y = BucketOf(box.min.y); y <= BucketOf(box.max.y); ++y) {
            keys.push_back(BucketKey(x, y));
        }
    }
    return keys;
}

std::vector<std::uint64_t> BucketsOf(const SearchCopper& piece)
{
    const model::Box box = CopperBox(piece);
    const std::int64_t reach = (piece.widthNm.GetValue() + 1) / 2;
    const auto ax = static_cast<double>(piece.a.x.GetValue());
    const auto ay = static_cast<double>(piece.a.y.GetValue());
    const auto bx = static_cast<double>(piece.b.x.GetValue());
    const auto by = static_cast<double>(piece.b.y.GetValue());
    std::vector<std::uint64_t> keys;
    for (std::int64_t x = BucketOf(box.min.x); x <= BucketOf(box.max.x); ++x) {
        double yFirst = ay;
        double yLast = by;
        if (ax != bx) {
            const auto low = static_cast<double>((x * k_bucketNm) - reach);
            const auto high = static_cast<double>(((x + 1) * k_bucketNm) + reach);
            yFirst = ay + (std::clamp((low - ax) / (bx - ax), 0.0, 1.0) * (by - ay));
            yLast = ay + (std::clamp((high - ax) / (bx - ax), 0.0, 1.0) * (by - ay));
        }
        const std::int64_t yLow = std::llround(std::floor(std::min(yFirst, yLast))) - reach;
        const std::int64_t yHigh = std::llround(std::ceil(std::max(yFirst, yLast))) + reach;
        for (std::int64_t y = BucketOf(core::Nm(yLow)); y <= BucketOf(core::Nm(yHigh)); ++y) {
            keys.push_back(BucketKey(x, y));
        }
    }
    return keys;
}

} // namespace perfboard::solvers
