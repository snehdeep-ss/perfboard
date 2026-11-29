#include "perfboard/solvers/PlaceMemory.hpp"

#include "perfboard/core/Contracts.hpp"

#include <algorithm>

namespace perfboard::solvers {

namespace {

// A layer takes the key's low 6 bits; a cell's row and column 29 bits each (as offsets, so a place left of
// or above the board's zero point has a key too): cells of 1 mm reach far past any board.
constexpr std::size_t k_maxLayers = 64;
constexpr std::int64_t k_cellOffset = std::int64_t{1} << 28;
constexpr std::uint64_t k_cellMask = (std::uint64_t{1} << 29) - 1;

// The index of the cell that holds `valueNm` along one axis: rounded down, also below zero.
std::int64_t CellOf(const std::int64_t valueNm) noexcept
{
    const std::int64_t cell = valueNm / k_memoryCellNm;
    return valueNm % k_memoryCellNm < 0 ? cell - 1 : cell;
}

} // namespace

PlaceMemory::PlaceMemory(const std::size_t layerCount) : m_layerCount(layerCount)
{
    PB_PRECONDITION(layerCount >= 1 && layerCount <= k_maxLayers, "PlaceMemory: 1 to 64 copper layers");
}

std::uint64_t PlaceMemory::KeyOf(const model::Point& at, const std::size_t layer) noexcept
{
    const auto column = static_cast<std::uint64_t>(CellOf(at.x.GetValue()) + k_cellOffset) & k_cellMask;
    const auto row = static_cast<std::uint64_t>(CellOf(at.y.GetValue()) + k_cellOffset) & k_cellMask;
    return (row << 35U) | (column << 6U) | static_cast<std::uint64_t>(layer);
}

bool PlaceMemory::IsSameCell(const model::Point& one, const model::Point& other) noexcept
{
    return KeyOf(one, 0) == KeyOf(other, 0);
}

void PlaceMemory::Raise(const model::Point& at, const std::size_t layer)
{
    PB_PRECONDITION(layer < m_layerCount, "PlaceMemory::Raise: a layer the map doesn't have");
    ++m_counts[KeyOf(at, layer)];
    ++m_total;
}

void PlaceMemory::RaiseOnEveryLayer(const model::Point& at)
{
    for (std::size_t layer = 0; layer < m_layerCount; ++layer) {
        Raise(at, layer);
    }
}

std::uint32_t PlaceMemory::CountAt(const model::Point& at, const std::size_t layer) const noexcept
{
    if (m_counts.empty() || layer >= m_layerCount) {
        return 0;
    }
    const auto found = m_counts.find(KeyOf(at, layer));
    return found != m_counts.end() ? found->second : 0;
}

std::uint32_t PlaceMemory::HighestAt(const model::Point& at) const noexcept
{
    std::uint32_t highest = 0;
    for (std::size_t layer = 0; layer < m_layerCount; ++layer) {
        highest = std::max(highest, CountAt(at, layer));
    }
    return highest;
}

} // namespace perfboard::solvers
