#include "perfboard/schematic/SchematicGeometry.hpp"

#include <array>
#include <cstddef>

namespace perfboard::schematic {

namespace {

constexpr std::array<std::string_view, 4> k_directionNames = {"right", "up", "left", "down"};
constexpr std::int64_t k_nmPerMm = 1'000'000;
constexpr std::size_t k_maxFractionDigits = 6; // 1 nm = 0.000001 mm
constexpr std::size_t k_maxWholeDigits = 9;    // up to 999,999,999 mm: far beyond any page, and no overflow

bool IsDigit(const char c) noexcept
{
    return c >= '0' && c <= '9';
}

// Digits only, at most `maxDigits` of them, as a number; nullopt otherwise. Empty is 0.
std::optional<std::int64_t> DigitsValue(const std::string_view digits, const std::size_t maxDigits) noexcept
{
    if (digits.size() > maxDigits) {
        return std::nullopt;
    }
    std::int64_t value = 0;
    for (const char c : digits) {
        if (!IsDigit(c)) {
            return std::nullopt;
        }
        value = (value * 10) + (c - '0');
    }
    return value;
}

} // namespace

std::string_view ToString(const Direction direction) noexcept
{
    return k_directionNames.at(static_cast<std::size_t>(direction));
}

std::optional<Direction> ParseDirection(const std::string_view text) noexcept
{
    for (std::size_t index = 0; index < k_directionNames.size(); ++index) {
        if (k_directionNames.at(index) == text) {
            return static_cast<Direction>(index);
        }
    }
    return std::nullopt;
}

PointNm Step(const PointNm from, const Direction direction, const std::int64_t distanceNm) noexcept
{
    switch (direction) {
    case Direction::k_Right:
        return PointNm{from.xNm + distanceNm, from.yNm};
    case Direction::k_Up:
        return PointNm{from.xNm, from.yNm - distanceNm};
    case Direction::k_Left:
        return PointNm{from.xNm - distanceNm, from.yNm};
    case Direction::k_Down:
        return PointNm{from.xNm, from.yNm + distanceNm};
    }
    return from;
}

std::int32_t QuarterTurns(const Direction from, const Direction to) noexcept
{
    return (static_cast<std::int32_t>(to) - static_cast<std::int32_t>(from) + 4) % 4;
}

PointNm TurnPoint(const PointNm point, const SymbolTurn turn) noexcept
{
    PointNm turned{turn.isMirrored ? -point.xNm : point.xNm, point.yNm};
    for (std::int32_t quarter = 0; quarter < turn.quarterTurns % 4; ++quarter) {
        turned = PointNm{turned.yNm, -turned.xNm};
    }
    return turned;
}

Direction TurnDirection(const Direction direction, const SymbolTurn turn) noexcept
{
    constexpr std::int32_t k_ways = 4;
    auto way = static_cast<std::int32_t>(direction);
    if (turn.isMirrored && (direction == Direction::k_Left || direction == Direction::k_Right)) {
        way = static_cast<std::int32_t>(direction == Direction::k_Left ? Direction::k_Right
                                                                       : Direction::k_Left);
    }
    return static_cast<Direction>((way + turn.quarterTurns) % k_ways);
}

bool IsOnGrid(const PointNm point) noexcept
{
    return point.xNm % k_gridNm == 0 && point.yNm % k_gridNm == 0;
}

std::int64_t RoundDownToGrid(const std::int64_t valueNm) noexcept
{
    const std::int64_t rest = valueNm % k_gridNm;
    return rest < 0 ? valueNm - rest - k_gridNm : valueNm - rest;
}

std::int64_t RoundUpToGrid(const std::int64_t valueNm) noexcept
{
    return -RoundDownToGrid(-valueNm);
}

std::optional<std::int64_t> ParseMmAsNm(std::string_view text) noexcept
{
    bool isNegative = false;
    if (!text.empty() && (text.front() == '-' || text.front() == '+')) {
        isNegative = text.front() == '-';
        text.remove_prefix(1);
    }
    const std::size_t point = text.find('.');
    const std::string_view whole = text.substr(0, point);
    std::string_view fraction = point == std::string_view::npos ? std::string_view() : text.substr(point + 1);
    // Zeros past the sixth decimal change nothing ("2.54000000"); any other digit there is below a nanometre.
    while (fraction.size() > k_maxFractionDigits && fraction.back() == '0') {
        fraction.remove_suffix(1);
    }
    if (whole.empty() && fraction.empty()) {
        return std::nullopt; // no digit at all: "", "-", "."
    }
    const std::optional<std::int64_t> wholeValue = DigitsValue(whole, k_maxWholeDigits);
    const std::optional<std::int64_t> fractionValue = DigitsValue(fraction, k_maxFractionDigits);
    if (!wholeValue.has_value() || !fractionValue.has_value()) {
        return std::nullopt;
    }
    const std::int64_t wholeMm = wholeValue.value_or(0);
    std::int64_t fractionNm = fractionValue.value_or(0);
    for (std::size_t digits = fraction.size(); digits < k_maxFractionDigits; ++digits) {
        fractionNm *= 10;
    }
    const std::int64_t valueNm = (wholeMm * k_nmPerMm) + fractionNm;
    return isNegative ? -valueNm : valueNm;
}

} // namespace perfboard::schematic
